#include "wu/client.h"

#include <QCoreApplication>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

#include "wu/key_source.h"

namespace {

const char *const api_host = "https://api.weather.com";

/*
 * Metric and English, requested explicitly.
 *
 * The units parameter is a REQUEST and not a guarantee, so whatever
 * reads these responses converts explicitly anyway rather than trusting
 * the flag -- a silent unit error is a graph that is wrong and looks
 * fine, which is the failure this project keeps naming.
 */
const char *const common_query = "units=m&language=en-US&format=json";

/*
 * The same, WITHOUT units, for the discovery endpoints (sec 14.1).
 *
 * /v3/location/near and /v3/location/search answer 400 when `units` is
 * present, and the error they return names the wrong parameter:
 *
 *     {"code":"LOCATION-SERVICES:400",
 *      "message":"'format' must be specified"}
 *
 * with format=json plainly in the query. Measured by bisecting the
 * common query one parameter at a time -- format alone is 200,
 * format+language is 200, format+units is 400. A message that names a
 * parameter which is present is worse than none: it sends the reader to
 * check the thing that is right.
 */
const char *const discovery_query = "language=en-US&format=json";

/*
 * For the stations' endpoints alone: tenths. Without it every temperature
 * and wind comes as a whole number, which was long taken for the stations'
 * own resolution (sec 2.6.5.2). The forecasts' endpoints answer 400 to it.
 */
const char *const station_query =
        "units=m&language=en-US&format=json&numericPrecision=decimal";

bool is_discovery(bbq_wu_product product) {
	const bool near = product == bbq_wu_product::nearby;
	return near || product == bbq_wu_product::place_search;
}

/* For a forecast's second asking (sec 2.6.5.4). */
const char *const fahrenheit_query = "units=e&language=en-US&format=json";

/* What goes with every request for `path`. */
QString fixed_query(bbq_wu_product product, const QString &path) {
	if (is_discovery(product)) {
		return QString::fromLatin1(discovery_query);
	}
	return QString::fromLatin1(path.startsWith(QLatin1String("/v2/pws/")) ? station_query
	                                                                     : common_query);
}

} // namespace

QString bbq_wu_query_parameter(const QString &query, const QString &name) {
	const QString wanted = name + QStringLiteral("=");

	for (const QString &piece : query.split(QLatin1Char('&'))) {
		if (piece.startsWith(wanted)) {
			return piece.mid(wanted.size());
		}
	}

	return QString();
}

const char *bbq_wu_product_name(bbq_wu_product product) {
	switch (product) {
	case bbq_wu_product::observed:
		return "observed";
	case bbq_wu_product::current_station:
		return "current";
	case bbq_wu_product::current_point:
		return "current";
	case bbq_wu_product::nowcast:
		return "nowcast";
	case bbq_wu_product::hourly:
		return "hourly";
	case bbq_wu_product::nearby:
		return "nearby";
	case bbq_wu_product::place_search:
		return "places";
	case bbq_wu_product::observed_pinned:
		return "observed";
	}

	return "unknown";
}

bbq_wu_client::bbq_wu_client(QNetworkAccessManager *net,
                             bbq_wu_key_source *keys, QObject *parent)
        : QObject(parent), m_net(net), m_keys(keys) {
	/*
	 * Connected ONCE, here, and each handler drains the whole queue.
	 *
	 * The previous shape made a pair of connections per queued request
	 * and let each lambda tear down only its own, so whichever fired
	 * left the other alive -- and the survivor either re-sent a request
	 * that had already failed or failed one that had already succeeded.
	 * Sec 2.3.1 has the full account; the point of this shape is that
	 * there is no per-request bookkeeping left to get wrong.
	 */
	connect(m_keys, &bbq_wu_key_source::acquired, this, [this]() {
		/*
		 * Taken before the loop, so a resend that somehow queued again
		 * would wait for the next signal instead of being drained by
		 * the iteration that queued it.
		 */
		const QList<pending> ready_to_go = m_waiting;
		m_waiting.clear();

		for (const pending &request : ready_to_go) {
			send(request.product, request.path, request.query,
			     request.may_retry);
		}
	});

	connect(m_keys, &bbq_wu_key_source::failed, this,
	        [this](const QString &reason) {
		const QList<pending> abandoned = m_waiting;
		m_waiting.clear();

		for (const pending &request : abandoned) {
			emit failed(request.product, tr("no API key: %1").arg(reason));
		}
	});
}

void bbq_wu_client::fetch_hourly(double latitude, double longitude) {
	send(bbq_wu_product::hourly, QStringLiteral("/v3/wx/forecast/hourly/15day"),
	     QStringLiteral("geocode=%1,%2").arg(latitude).arg(longitude), true);
}

void bbq_wu_client::fetch_nowcast(double latitude, double longitude) {
	send(bbq_wu_product::nowcast,
	     QStringLiteral("/v3/wx/forecast/fifteenminute"),
	     QStringLiteral("geocode=%1,%2").arg(latitude).arg(longitude), true);
}

void bbq_wu_client::fetch_observed_today(const QString &station_id) {
	/*
	 * Not history/all with today's date, which has the same rows: that
	 * answer may be kept a day by the caches on the way, so the first one
	 * asked for after midnight, with a row or two in it, was everybody's
	 * until the next midnight (sec 2.6.5.2). This one is kept a quarter
	 * of an hour.
	 */
	send(bbq_wu_product::observed, QStringLiteral("/v2/pws/observations/all/1day"),
	     QStringLiteral("stationId=%1").arg(station_id), true);
}

void bbq_wu_client::fetch_observed(const QString &station_id,
                                   const QString &date) {
	/*
	 * history/all rather than history/hourly: 288 rows a day against
	 * 24, which makes the observed band the finest of the three at five
	 * minutes (sec 2.6). The coarser one exists and is not used here.
	 */
	send(bbq_wu_product::observed, QStringLiteral("/v2/pws/history/all"),
	     QStringLiteral("stationId=%1&date=%2").arg(station_id, date), true);
}

void bbq_wu_client::fetch_observed_pinned(const QString &station_id,
                                          const QString &date) {
	send(bbq_wu_product::observed_pinned, QStringLiteral("/v2/pws/history/all"),
	     QStringLiteral("stationId=%1&date=%2").arg(station_id, date), true);
}

void bbq_wu_client::fetch_current_station(const QString &station_id) {
	const QString query = QStringLiteral("stationId=%1").arg(station_id);
	send(bbq_wu_product::current_station,
	     QStringLiteral("/v2/pws/observations/current"), query, true);
}

void bbq_wu_client::fetch_current_point(double latitude, double longitude) {
	QString query = QStringLiteral("geocode=");
	query += QString::number(latitude);
	query += QStringLiteral(",");
	query += QString::number(longitude);
	send(bbq_wu_product::current_point,
	     QStringLiteral("/v3/wx/observations/current"), query, true);
}

void bbq_wu_client::fetch_nearby(double latitude, double longitude) {
	/*
	 * product=pws asks for personal weather stations rather than the
	 * airports and official sites, which is what this program archives
	 * and verifies against.
	 */
	QString query = QStringLiteral("geocode=");
	query += QString::number(latitude);
	query += QStringLiteral(",");
	query += QString::number(longitude);
	query += QStringLiteral("&product=pws");

	send(bbq_wu_product::nearby, QStringLiteral("/v3/location/near"), query,
	     true);
}

void bbq_wu_client::fetch_places(const QString &query) {
	QString search = QStringLiteral("query=");
	search += QString::fromLatin1(QUrl::toPercentEncoding(query));
	search += QStringLiteral("&locationType=city");

	send(bbq_wu_product::place_search, QStringLiteral("/v3/location/search"),
	     search, true);
}

void bbq_wu_client::send(bbq_wu_product product, const QString &path,
                         const QString &query, bool may_retry) {
	if (!m_keys->has_key()) {
		/*
		 * Queued, not connected. The handlers in the constructor drain
		 * this list, so a request waits exactly once however many other
		 * requests are waiting beside it.
		 */
		pending request;
		request.product = product;
		request.path = path;
		request.query = query;
		request.may_retry = may_retry;
		m_waiting.append(request);

		m_keys->acquire();
		return;
	}

	const QUrl url(QStringLiteral("%1%2?apiKey=%3&%4&%5")
	                       .arg(QString::fromLatin1(api_host), path,
	                            m_keys->key(), query, fixed_query(product, path)));

	QNetworkRequest request(url);

	/*
	 * IDENTITY ENCODING, because the gzip variant is stale (sec 2.6.5).
	 *
	 * Measured against one URL, one key, one minute apart, differing
	 * only in this header:
	 *
	 *     identity   288 observations
	 *     gzip        78 observations, ending 17 hours earlier
	 *
	 * A CDN varies its cache on Accept-Encoding, and the compressed
	 * entry for these history URLs is served long after it has gone
	 * stale -- `Cache-Control: no-cache` does not dislodge it either.
	 * Qt asks for gzip by default, so the archive was quietly given a
	 * fraction of each day and nothing failed: every band answered,
	 * every status was 200, and the rows simply were not there.
	 *
	 * Any answer may be such a kept one, compressed or not (sec 2.6.5.2);
	 * what cured today's is fetch_observed_today().
	 *
	 * The cost is bandwidth on a 200 kB document. The alternative is an
	 * archive with holes in it, which is the one thing sec 12 cannot
	 * have.
	 */
	request.setRawHeader("Accept-Encoding", "identity");

	QNetworkReply *reply = m_net->get(request);
	++m_sent;

	connect(reply, &QNetworkReply::finished, this,
	        [this, reply, product, path, query, may_retry]() {
		reply->deleteLater();

		const int status = reply->attribute(
		                            QNetworkRequest::HttpStatusCodeAttribute)
		                           .toInt();

		/*
		 * A rotation, seen from out here. Throw the key away and try
		 * once -- once, because a retry loop against somebody else's
		 * quota is how a scraped key gets a pattern noticed and closed
		 * (sec 2.5).
		 */
		if ((status == 401 || status == 403) && may_retry) {
			m_keys->invalidate();
			send(product, path, query, false);
			return;
		}

		if (reply->error() != QNetworkReply::NoError) {
			emit failed(product, reply->errorString());
			return;
		}

		const QByteArray body = reply->readAll();

		/*
		 * An empty body is not a malformed one, and saying so matters.
		 *
		 * This is what an unknown or silent station looks like: HTTP
		 * 204 with nothing in it. Reported as a parse error it reads
		 * as "the service is broken" when it means "there is no data
		 * for what you asked", and those want completely different
		 * reactions from whoever sees the message -- one is a bug to
		 * chase and the other is a station to re-pick (sec 2.6.6).
		 */
		if (body.isEmpty() && product == bbq_wu_product::observed_pinned) {
			/* A day nothing was reported on, which is the answer to whoever
			 * is filling a history and not a failure to ask again for. */
			emit ready(product, QJsonDocument());
			return;
		}
		if (body.isEmpty()) {
			emit failed(product,
			            bbq_wu_no_data_message(
			                    product, status,
			                    bbq_wu_query_parameter(query, QStringLiteral("date"))));
			return;
		}

		QJsonParseError parse_error;
		const QJsonDocument document = QJsonDocument::fromJson(body,
		                                                       &parse_error);

		if (document.isNull()) {
			emit failed(product, tr("malformed response: %1")
			                             .arg(parse_error.errorString()));
			return;
		}

		/*
		 * Discovery answers leave by another door (sec 13). They are
		 * lists of places, not series, and everything downstream of
		 * `ready` assumes a band.
		 */
		if (product == bbq_wu_product::nearby) {
			emit stations_ready(document);
			return;
		}

		if (product == bbq_wu_product::place_search) {
			emit places_ready(document);
			return;
		}

		if (product == bbq_wu_product::hourly || product == bbq_wu_product::nowcast) {
			refine(product, path, query, document);
			return;
		}

		emit ready(product, document);
	});
}

void bbq_wu_client::refine(bbq_wu_product product, const QString &path,
                           const QString &query, const QJsonDocument &metric) {
	QNetworkRequest request(QUrl(QStringLiteral("%1%2?apiKey=%3&%4&%5")
	                                     .arg(QString::fromLatin1(api_host), path,
	                                          m_keys->key(), query,
	                                          QString::fromLatin1(fahrenheit_query))));
	request.setRawHeader("Accept-Encoding", "identity");
	QNetworkReply *reply = m_net->get(request);
	++m_sent;

	connect(reply, &QNetworkReply::finished, this, [this, reply, product, metric]() {
		reply->deleteLater();
		emit ready(product, reply->error() == QNetworkReply::NoError
		                            ? bbq_wu_narrow_temperature(
		                                      metric, QJsonDocument::fromJson(reply->readAll()))
		                            : metric);
	});
}

QJsonDocument bbq_wu_narrow_temperature(const QJsonDocument &metric,
                                        const QJsonDocument &fahrenheit) {
	const QString key = QStringLiteral("temperature");
	QJsonObject narrowed = metric.object();
	const QJsonObject other = fahrenheit.object();
	const QJsonArray celsius = narrowed.value(key).toArray();
	const QJsonArray degrees = other.value(key).toArray();

	/* By the hour and not by the place in the list: kept apart by the caches
	 * on the way, one of the two often begins a step later. */
	const QString utc = QStringLiteral("validTimeUtc");
	/* The nowcast says its times as text alone. */
	const QString when = narrowed.contains(utc) ? utc : QStringLiteral("validTimeLocal");
	const QJsonArray hours = narrowed.value(when).toArray();
	const QJsonArray other_hours = other.value(when).toArray();
	if (celsius.isEmpty() || celsius.size() != hours.size() ||
	    degrees.size() != other_hours.size()) {
		return metric;
	}
	QHash<QString, double> at;
	for (qsizetype i = 0; i < degrees.size(); ++i) {
		if (degrees.at(i).isDouble()) {
			at.insert(other_hours.at(i).toVariant().toString(), degrees.at(i).toDouble());
		}
	}

	QJsonArray temperatures;
	int apart = 0;
	for (qsizetype i = 0; i < celsius.size(); ++i) {
		const QJsonValue c = celsius.at(i);
		const auto found = at.constFind(hours.at(i).toVariant().toString());
		if (!c.isDouble() || found == at.constEnd()) {
			temperatures.append(c);
			continue;
		}
		const double low = qMax(c.toDouble() - 0.5, (*found - 0.5 - 32.0) / 1.8);
		const double high = qMin(c.toDouble() + 0.5, (*found + 0.5 - 32.0) / 1.8);
		/* Issued a moment apart, one hour may differ by itself. */
		if (low > high) {
			++apart;
			temperatures.append(c);
			continue;
		}
		temperatures.append((low + high) / 2.0);
	}
	if (apart * 4 > celsius.size()) {
		return metric;
	}

	narrowed.insert(key, temperatures);
	return QJsonDocument(narrowed);
}

QString bbq_wu_no_data_message(bbq_wu_product product, int status, const QString &date) {
	/*
	 * Named by date where the request had one, because two observed
	 * requests go out per round and a silent station fails both. Printed
	 * without it they are two identical lines about different days.
	 */
	QString text = QCoreApplication::translate("bbq_wu_client", "no data (HTTP %1)").arg(status);
	if (!date.isEmpty()) {
		text += QStringLiteral(" for %1").arg(date);
	}

	const bool by_station = product == bbq_wu_product::observed ||
	                        product == bbq_wu_product::observed_pinned ||
	                        product == bbq_wu_product::current_station;
	if (by_station) {
		text += QCoreApplication::translate(
		        "bbq_wu_client",
		        " -- this usually means the station is unknown or has reported nothing");
	}
	return text;
}

