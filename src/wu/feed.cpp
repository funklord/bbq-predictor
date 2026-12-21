#include "wu/feed.h"

#include "model/units.h"

#include <QDataStream>
#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTimer>

#include <cmath>

#include "wu/client.h"
#include "wu/key_source.h"
#include "met/nowcast.h"
#include "openmeteo/forecast.h"
#include "wu/reader.h"
#include "model/correction.h"
#include "wire/read.h"

namespace {

/*
 * How long each product stays fresh, in seconds (project.md sec 2.5).
 *
 * Matched to how fast the data behind it actually moves, measured in
 * sec 2.6 rather than guessed: the station reports about every five
 * minutes, the nowcast steps in quarter hours, and the hourly forecast
 * is hourly. Asking faster than the source changes buys nothing and
 * spends somebody else's quota.
 *
 * The observed band is deliberately slower than the station's own
 * cadence. It lags by up to twenty-odd minutes anyway (sec 3.9.1), so
 * a tighter interval would mostly re-download the same rows; the
 * current band is what keeps the present sharp.
 */
int freshness_s(bbq_wu_product product) {
	switch (product) {
	case bbq_wu_product::current_station:
	case bbq_wu_product::current_point:
		return 5 * 60;
	case bbq_wu_product::observed:
		return 10 * 60;
	case bbq_wu_product::nowcast:
		return 15 * 60;
	case bbq_wu_product::hourly:
		return 60 * 60;

	/*
	 * Discovery is not on this table (sec 13). It is asked for when the
	 * coordinate moves or when somebody searches, not on a heartbeat,
	 * and due() is never consulted for it. A long interval here is a
	 * backstop rather than a schedule.
	 */
	case bbq_wu_product::nearby:
	case bbq_wu_product::place_search:
		return 24 * 3600;

	/*
	 * Pinned history keeps its own schedule, per station, tracked in
	 * m_pinned_attempted rather than by product (sec 14.4). due() is
	 * never consulted for it -- one interval shared by every pinned
	 * station would let the first one fetched suppress the rest.
	 */
	case bbq_wu_product::observed_pinned:
		return 6 * 3600;
	}

	return 15 * 60;
}

/*
 * The two bands that are not Weather Underground's, and their own
 * intervals. MET republishes its radar nowcast about every five minutes
 * and Open-Meteo's extended band is hourly, so these match the same rule
 * the table above follows: ask no faster than the source changes.
 */
const int radar_freshness_s = 10 * 60;
const int extended_freshness_s = 60 * 60;

/*
 * How far a station's reported position may sit from a derived coordinate
 * before the coordinate is replaced (sec 2.6.7.6). About 100 m: the
 * config caches four decimals, about 10 m, so a cache read back from disk
 * never counts as a move and refetches nothing, while a neighbouring
 * station, kilometres off, always does.
 */
const double derived_drift_deg = 0.001;

/*
 * vibes.se publishes after every five-minute fetch (sec 15.12), so a
 * client asking more often than that is told "unchanged" for nothing.
 */
const int server_freshness_s = 5 * 60;

/*
 * Yesterday's observations, asked for on their own schedule (sec 12.13).
 *
 * Weather Underground's PWS history is an ARCHIVE, and today is not in
 * it yet: asking for today returns the first couple of rows of the
 * local day and nothing since, whatever the hour. Measured against the
 * same station on the same afternoon --
 *
 *     date=today       2 samples, 00:04..00:15 local
 *     date=yesterday   288 samples, a full day at five minutes
 *
 * -- which is the 288 rows a day the client's own comment promises.
 *
 * Six hours because yesterday cannot change. Four requests a day is
 * enough to catch up after a restart and to notice a midnight, and the
 * rule this project follows is to ask no faster than the source moves.
 */
const int backfill_freshness_s = 6 * 3600;

/*
 * How far short of a finished day's end its last observation may fall
 * before the day is called incomplete (sec 12.13.1). Three hours is
 * wider than any ordinary reporting cadence and far narrower than the
 * 17-hour hole that made the check necessary.
 */
const int backfill_short_s = 3 * 3600;

/*
 * How often a missing day is asked for, and how far back one is looked for
 * (sec 12.13.4). The interval is the observed band's own.
 */
const int fill_freshness_s = 10 * 60;
const int fill_days = 366;

/*
 * The days somebody drags the graph to (sec 12.13.5): once it has been still
 * for this long, and only where it shows days and not a season, which would
 * be a request for each day of it. Failed, they are left for ten minutes.
 */
const int view_rest_ms = 500;
const qint64 view_fill_span_s = 15 * 24 * 3600;
const int view_fill_retry_s = 10 * 60;

/*
 * How far a fix must land from the last discovery before the station
 * list can have changed (sec 15.7.4).
 *
 * One kilometre, and the number comes from the fix rather than from the
 * stations: the locator asks for NonSatellitePositioningMethods on
 * purpose, so a cell-tower fix carries error of this order itself. A
 * tighter threshold would be tripped by the noise in two readings taken
 * without moving at all, which is the failure this exists to stop.
 */
const double discovery_move_km = 1.0;

/*
 * How far a station may be from a place somebody named and still be that
 * place's (sec 14.2.2). Past it the station is in another town, and one
 * known from an earlier search always is.
 */
const double station_reach_km = 20.0;

/*
 * And discovery runs on the calendar as well, however still the reader
 * has been (sec 16.20).
 *
 * The movement gate answers "can the list have changed because I
 * moved", and that is not the only way it changes: a neighbour puts up
 * a station, and somebody who never leaves their garden would never
 * hear of it. A week is chosen so the cost is one request in seven days
 * against a scraped key -- unmeasurable beside the ordinary cadence --
 * while the list cannot go stale for ever.
 */
const qint64 discovery_stale_s = 7 * 24 * 3600;

/*
 * Great-circle distance. Written here because nothing else in the tree
 * computes one -- `distance_km` on a station is Weather Underground's
 * own number, measured from the point THEY were asked about, which is
 * the question this is not asking.
 */
double km_between(double from_latitude, double from_longitude,
                  double to_latitude, double to_longitude) {
	const double radius_km = 6371.0;
	const double to_radians = M_PI / 180.0;

	const double lat1 = from_latitude * to_radians;
	const double lat2 = to_latitude * to_radians;
	const double dlat = (to_latitude - from_latitude) * to_radians;
	const double dlon = (to_longitude - from_longitude) * to_radians;

	const double a = std::sin(dlat / 2) * std::sin(dlat / 2) +
	                 std::cos(lat1) * std::cos(lat2) * std::sin(dlon / 2) *
	                         std::sin(dlon / 2);

	return radius_km * 2 * std::atan2(std::sqrt(a), std::sqrt(1 - a));
}

/*
 * How far short of the day's end its newest observation falls.
 *
 * Shared by the skip that DECLINES a fetch (sec 15.7.1) and the
 * complaint that a reply left a hole, so the two cannot drift into
 * disagreeing about what whole means -- a skip that declined a day the
 * complaint would then call short would be a hole nobody could fill.
 */
qint64 day_short_by(qint64 newest_utc, const QDate &day, const QTimeZone &zone) {
	return day.addDays(1).startOfDay(zone).toSecsSinceEpoch() - newest_utc;
}

/*
 * How far behind the clock a still-running day's newest observation may
 * fall before the station is called quiet (sec 12.13.3). Measured with
 * the encoding fix in place, a healthy station is about three minutes
 * behind; forty-five is well clear of that and well inside the
 * seventy-eight minutes that went unremarked.
 */
const int station_quiet_s = 45 * 60;

/*
 * Never attempted counts as overdue. Shared by every band so that the
 * one thing they all have to agree about is written once.
 */
bool overdue(qint64 last_utc, int interval_s, qint64 now_utc) {
	/*
	 * A CLOCK THAT MOVED BACKWARDS IS NOT A RECENT FETCH (sec 16.81).
	 *
	 * The subtraction alone stalls: a stamp in the future makes
	 * `now - last` negative, so the band is never due until the clock
	 * catches up past it, which can be hours. That is not a contrived
	 * case on the platform this program runs on -- Android restores
	 * the RTC at boot and the network corrects it afterwards, so a
	 * stamp written in between is ahead of the clock that follows.
	 *
	 * A stamp we cannot have written yet says the clock moved, not that
	 * the band is fresh, and the honest answer to "is it due" is yes.
	 */
	return last_utc == 0 || now_utc < last_utc ||
	       now_utc - last_utc >= interval_s;
}

bbq_series read_for(bbq_wu_product product, const QJsonDocument &document) {
	switch (product) {
	case bbq_wu_product::observed:
		return bbq_wu_read_observed(document);
	case bbq_wu_product::current_station:
		return bbq_wu_read_current_station(document);
	case bbq_wu_product::current_point:
		return bbq_wu_read_current_point(document);
	case bbq_wu_product::nowcast:
		return bbq_wu_read_nowcast(document);
	case bbq_wu_product::hourly:
		return bbq_wu_read_hourly(document);

	/*
	 * Never reached: the client diverts discovery answers to their own
	 * signals precisely so they cannot arrive here as a band. Listed so
	 * that adding a product still fails the switch rather than falling
	 * through to an empty series, which would be a band that silently
	 * never draws.
	 */
	case bbq_wu_product::observed_pinned:
		return bbq_wu_read_observed(document);

	case bbq_wu_product::nearby:
	case bbq_wu_product::place_search:
		break;
	}

	return bbq_series();
}

} // namespace

bbq_wu_feed::bbq_wu_feed(QObject *parent) : QObject(parent) {
	m_net = new QNetworkAccessManager(this);

	/*
	 * Every request gets a deadline, and without one there was no way
	 * back from a stalled connection.
	 *
	 * A reply that never finishes never calls finish_one, so
	 * m_outstanding never returns to zero -- and tick() refuses to start
	 * a round while anything is outstanding, by design, so that one
	 * stalled socket killed auto-refresh for the life of the process.
	 * The graph froze, the tray went red at two hours and stayed red,
	 * and nothing recovered short of a restart. Measured against a
	 * server that accepts and never answers: forty-five seconds, six
	 * requests, not one completion.
	 *
	 * Thirty seconds is long enough for a slow mobile link -- which
	 * sec 11 makes a real case rather than a hypothetical one -- and a
	 * timeout arrives as an ordinary reply error, so every band's
	 * existing failure path already handles it.
	 *
	 * Set on the manager rather than per request: all four providers
	 * share this one, so this is the only place it can be said once.
	 */
	m_net->setTransferTimeout(30 * 1000);
	m_keys = new bbq_wu_key_source(m_net, this);
	m_client = new bbq_wu_client(m_net, m_keys, this);

	/*
	 * THE KEY OUTLIVES THE PROCESS (sec 2.6.1.3).
	 *
	 * It was held in memory alone, which cost the window nothing -- one
	 * process, one scrape -- and cost the publisher a scrape every five
	 * minutes, since every round is a new process. On 2026-10-22 the page
	 * carried a working key about one fetch in ten, so nearly every round
	 * on the server fetched nothing at all. Kept in the store, the key is
	 * scraped when it is refused rather than when a process starts.
	 *
	 * Forgotten on a refusal rather than left for the next process, so a
	 * dead key costs one refused request and not one per round. Empty
	 * rather than deleted, because the table has no delete and an empty
	 * value is what remember() refuses.
	 */
	connect(m_keys, &bbq_wu_key_source::acquired, this, [this](const QString &key) {
		m_history.set_state_value(QStringLiteral("wu_key"), key.toLatin1());
	});
	connect(m_keys, &bbq_wu_key_source::invalidated, this, [this]() {
		m_history.set_state_value(QStringLiteral("wu_key"), QByteArray(""));
	});
	m_met = new bbq_met_client(m_net, this);
	m_open = new bbq_openmeteo_client(m_net, this);

	/*
	 * Open-Meteo covers the ground neither other provider reaches at a
	 * useful resolution -- quarter-hourly out to a week, where the
	 * choice was previously hourly or nothing (sec 2.10). Silent on
	 * failure for the same reason the radar band is: it sharpens bands
	 * that already have a source.
	 */
	connect(m_open, &bbq_openmeteo_client::ready, this,
	        [this](const QJsonDocument &document) {
		bbq_series series = bbq_openmeteo_read(document);

		if (!series.is_empty()) {
			note_success("extended");
			m_history.record_forecast(m_station_id, series,
			                          QDateTime::currentSecsSinceEpoch());
			series.set_fetched_utc(QDateTime::currentSecsSinceEpoch());
			m_composite.set_series(std::move(series));
			emit updated();
		} else {
			emit band_quiet(QStringLiteral("extended"), tr("the reply held no rows"));
		}

		finish_one();
	});

	connect(m_open, &bbq_openmeteo_client::failed, this, [this](const QString &reason) {
		emit band_quiet(QStringLiteral("extended"), reason);
		finish_one();
	});

	/*
	 * The regional band (sec 2.10.5). Silent when no model reaches the
	 * point, which is an answer rather than a fault, and quiet like the
	 * extended band when a request fails: it sharpens hours the hourly
	 * band already covers.
	 */
	connect(m_open, &bbq_openmeteo_client::regional_ready, this,
	        [this](const QString &model, const QJsonDocument &document) {
		bbq_series series = bbq_openmeteo_read_regional(document, model);

		if (!series.is_empty()) {
			m_regional.answered(model);
			m_history.record_forecast(m_station_id, series,
			                          QDateTime::currentSecsSinceEpoch());
			series.set_fetched_utc(QDateTime::currentSecsSinceEpoch());
			m_composite.set_series(std::move(series));
			emit updated();
		} else {
			emit band_quiet(QStringLiteral("regional"), tr("the reply held no rows"));
		}

		finish_one();
	});

	connect(m_open, &bbq_openmeteo_client::regional_failed, this,
	        [this](const QString &model, bool outside, const QString &reason) {
		if (!outside) {
			emit band_quiet(QStringLiteral("regional"), reason);
			finish_one();
			return;
		}

		/* The next model, in the same round and under the same count. */
		if (m_regional.outside(model)) {
			m_open->fetch_regional(m_latitude, m_longitude, m_regional.to_ask());
			return;
		}

		finish_one();
	});

	/*
	 * MET Norway serves the nowcast band where it can (sec 2.9). Five
	 * minute steps against WU's fifteen, a rate already in mm/h, no key
	 * and no terms broken to read it -- and it replaces the one band
	 * whose WU endpoint is exercised by none of WU's own pages, which
	 * sec 2.6.4 flags as the least safe thing in the project.
	 *
	 * A failure here is not fatal and not even reported as a band
	 * failure: the WU nowcast is requested instead, so the graph
	 * degrades to what it drew before rather than losing the band.
	 */
	connect(m_met, &bbq_met_client::ready, this,
	        [this](const QJsonDocument &document) {
		bbq_series series = bbq_met_read_nowcast(document);

		if (!series.is_empty()) {
			note_success("radar");
			m_history.record_forecast(m_station_id, series,
			                          QDateTime::currentSecsSinceEpoch());
			series.set_fetched_utc(QDateTime::currentSecsSinceEpoch());
			m_composite.set_series(std::move(series));
			emit updated();
		} else {
			emit band_quiet(QStringLiteral("radar"), tr("the reply held no rows"));
		}

		finish_one();
	});

	/*
	 * A radar failure is silent. The band is a bonus where MET reaches
	 * and absent elsewhere, so announcing it as a failed band would put
	 * a permanent error on the display of everybody outside its
	 * coverage. The ordinary nowcast is fetched independently and is
	 * unaffected. band_quiet, which nothing on screen hears, is for the
	 * diagnostic.
	 */
	connect(m_met, &bbq_met_client::failed, this, [this](const QString &reason) {
		emit band_quiet(QStringLiteral("radar"), reason);
		finish_one();
	});

	/*
	 * Discovery lands in the STORE, not in the composite (sec 13). A
	 * station list is not weather: nothing on the graph changes, and
	 * what the user gains is a list to choose from that outlives this
	 * run.
	 */
	connect(m_client, &bbq_wu_client::stations_ready, this,
	        [this](const QJsonDocument &document) {
		const qint64 now = QDateTime::currentSecsSinceEpoch();
		const std::vector<bbq_wu_nearby> found = bbq_wu_read_nearby(document);

		int kept = 0;
		for (const bbq_wu_nearby &one : found) {
			bbq_station station;
			station.id = one.id;
			station.name = one.name;
			station.latitude = one.latitude;
			station.longitude = one.longitude;
			station.distance_km = one.distance_km;
			station.first_seen_utc = now;
			station.last_seen_utc = now;

			if (m_history.remember_station(station)) {
				++kept;
			}
		}

		/*
		 * The origin moves only now, on an answer -- see the members'
		 * comment. `kept` is not required to be non-zero: a coordinate
		 * with genuinely no stations near it is a real answer, and
		 * re-asking it on every fix is the waste this exists to stop.
		 */
		if (m_discovery_outstanding) {
			m_history.set_discovery_origin(m_discovery_latitude,
			                               m_discovery_longitude, now);
			m_discovery_outstanding = false;
		}

		emit stations_discovered(kept);
		finish_one();
	});

	connect(m_client, &bbq_wu_client::places_ready, this,
	        [this](const QJsonDocument &document) {
		emit places_found(bbq_wu_read_places(document));
		finish_one();
	});

	connect(m_client, &bbq_wu_client::ready, this,
	        [this](bbq_wu_product product, const QJsonDocument &document) {
		/*
		 * A pinned station's history goes to the STORE and nowhere
		 * else (sec 14.4). It is not this location's weather: putting
		 * it in the composite would draw another town's measurements
		 * on the graph.
		 */
		if (product == bbq_wu_product::observed_pinned) {
			const QString whose = m_pinned_in_flight;
			m_pinned_in_flight.clear();

			if (!whose.isEmpty()) {
				bbq_series measured = read_for(product, document);
				keep_station_zone(whose, measured);
				if (!measured.is_empty()) {
					note_partial_store(
					        int(measured.size()),
					        m_history.record_observations(whose, measured));
				}
				note_day_filled(whose, m_pinned_day);

				/* On the graph now, where it is what is looked at. */
				if (whose == m_station_id && !measured.is_empty()) {
					load_observations();
					emit updated();
				}
			}

			finish_one();
			dispatch_pinned();
			if (m_view_rest != nullptr) {
				m_view_rest->start(0);
			}
			return;
		}

		bbq_series series = read_for(product, document);
		series.set_fetched_utc(QDateTime::currentSecsSinceEpoch());
		if (!series.is_empty()) {
			note_success(bbq_wu_product_name(product));
		}

		const bool was_observed = product == bbq_wu_product::observed;
		const bool need_geocode = !m_have_geocode;

		/*
		 * Into the store on the way past (sec 12).
		 *
		 * Only the observed band is archived as measurement, and the
		 * `current` band deliberately is NOT -- which is a correctness
		 * matter rather than an omission. A current reading carries the
		 * declared validity of sec 3.9, and storing it with that span
		 * would put a band of priority 300 across minutes that were
		 * never measured, overruling the forecasts that sec 3.3 ranks
		 * above it precisely so its extension stays harmless. Nothing
		 * is lost: the station's own history reports the same reading
		 * on the next observed fetch, with an honest duration.
		 */
		if (was_observed) {
			keep_station_zone(m_station_id, series);
			check_day_is_whole(series);
			note_partial_store(
			        int(series.size()),
			        m_history.record_observations(m_station_id, series));
			m_observed_fetched_utc = QDateTime::currentSecsSinceEpoch();
		} else if (product != bbq_wu_product::current_station &&
		           product != bbq_wu_product::current_point) {
			m_history.record_forecast(m_station_id, series,
			                          QDateTime::currentSecsSinceEpoch());
		}

		m_composite.set_series(std::move(series));

		if (was_observed) {
			/* Replaces what was just set, from the store's fuller answer. */
			load_observations();
		}

		/*
		 * The station supplies the coordinate the forecast bands need
		 * (sec 2.6.7.1), so they wait for it rather than for a lookup.
		 */
		if (was_observed && (need_geocode || !m_geocode_pinned)) {
			const QJsonArray rows = document.object()
			                                .value(QStringLiteral("observations"))
			                                .toArray();
			if (!rows.isEmpty()) {
				const QJsonObject first = rows.first().toObject();
				if (first.contains(QStringLiteral("lat"))) {
					const double latitude = first.value(QStringLiteral("lat")).toDouble();
					const double longitude = first.value(QStringLiteral("lon")).toDouble();
					if (need_geocode) {
						m_latitude = latitude;
						m_longitude = longitude;
						m_have_geocode = true;
						emit geocode_derived(m_latitude, m_longitude);
						save_schedule();
						start_forecast_bands();
					} else if (std::abs(latitude - m_latitude) > derived_drift_deg ||
					           std::abs(longitude - m_longitude) > derived_drift_deg) {
						/*
						 * A derived coordinate the station itself now
						 * contradicts (sec 2.6.7.6). The cache in the
						 * config was written for some station, and
						 * nothing but this reply says it was this
						 * one: a hand-edited station line kept
						 * ISTOCK822's coordinate beside ISTOCK877 for
						 * ten weeks, because the coordinate was only
						 * ever learned when none was held. A pinned
						 * one is the configuration's and stays.
						 */
						set_geocode(latitude, longitude, false);
						emit geocode_derived(m_latitude, m_longitude);
						save_schedule();
						start_forecast_bands();
					}
				}
			}
		}

		emit updated();
		finish_one();
	});

	connect(m_client, &bbq_wu_client::failed, this,
	        [this](bbq_wu_product product, const QString &reason) {
		/*
		 * A pinned station that fails releases the queue (sec 14.4).
		 *
		 * Without this the slot stays occupied for the life of the
		 * process and every other pinned station waits behind a request
		 * that already ended -- the same shape as the stalled socket
		 * that killed auto-refresh, in a smaller room. It is also not a
		 * band failure: nothing on the display depends on it, and
		 * announcing it would put another station's trouble on the
		 * watched station's status line.
		 */
		if (product == bbq_wu_product::observed_pinned) {
			m_pinned_in_flight.clear();
			m_view_fill_failed = QDateTime::currentSecsSinceEpoch();
			finish_one();
			dispatch_pinned();
			return;
		}

		const QString name = QString::fromLatin1(bbq_wu_product_name(product));
		emit band_failed(name, reason);
		finish_one();
	});
}

void bbq_wu_feed::start_auto_refresh() {
	if (m_timer == nullptr) {
		m_timer = new QTimer(this);
		connect(m_timer, &QTimer::timeout, this, &bbq_wu_feed::tick);
	}

	/*
	 * Restartable. The earlier shape returned early whenever the timer
	 * existed, so a stop could never be undone -- latent rather than
	 * live, since nothing calls stop today, but a one-way switch is not
	 * what the pair of names promises.
	 */
	if (m_timer->isActive()) {
		return;
	}

	/*
	 * A one-minute heartbeat that decides nothing on its own -- every
	 * band's own interval is checked against the clock, so the tick
	 * rate only bounds how late a refresh can be, never how often one
	 * happens.
	 */
	m_timer->start(60 * 1000);
}

void bbq_wu_feed::stop_auto_refresh() {
	if (m_timer != nullptr) {
		m_timer->stop();
	}
}

bool bbq_wu_feed::due(bbq_wu_product product, qint64 now_utc) const {
	const qint64 last = m_attempted.value(static_cast<int>(product), 0);
	return overdue(last, freshness_s(product), now_utc);
}

void bbq_wu_feed::attempt(bbq_wu_product product, qint64 now_utc) {
	m_attempted.insert(static_cast<int>(product), now_utc);
	++m_outstanding;

	switch (product) {
	case bbq_wu_product::observed:
		m_client->fetch_observed_today(m_station_id);
		break;
	case bbq_wu_product::current_station:
		m_client->fetch_current_station(m_station_id);
		break;
	case bbq_wu_product::current_point:
		m_client->fetch_current_point(m_latitude, m_longitude);
		break;
	case bbq_wu_product::nowcast:
		m_client->fetch_nowcast(m_latitude, m_longitude);
		break;
	case bbq_wu_product::hourly:
		m_client->fetch_hourly(m_latitude, m_longitude);
		break;

	/*
	 * Discovery is requested directly rather than through attempt(),
	 * because it is driven by the coordinate moving or by somebody
	 * typing, not by a schedule. Reaching here would have incremented
	 * m_outstanding above and then sent nothing, which is the leak that
	 * stops the heartbeat for the life of the process.
	 */
	/*
	 * Neither is scheduled through attempt(): discovery is driven by a
	 * move or by typing, and pinned history is dispatched one station
	 * at a time by its own queue (sec 14.4). Reaching here would have
	 * incremented m_outstanding and sent nothing.
	 */
	case bbq_wu_product::nearby:
	case bbq_wu_product::place_search:
	case bbq_wu_product::observed_pinned:
		--m_outstanding;
		break;
	}
}

void bbq_wu_feed::tick() {
	/*
	 * Never overlap. A slow round must not have a second one stacked on
	 * top of it, and skipping costs at most one minute.
	 */
	if (m_outstanding > 0) {
		return;
	}

	const qint64 now = QDateTime::currentSecsSinceEpoch();

	/*
	 * The server first, every five minutes and no sooner than its own
	 * retry delay allows (sec 15.12.1). The providers below are asked
	 * only while the policy says the server is gone.
	 */
	if (server_active()) {
		if (overdue(m_server_attempted, server_freshness_s, now) &&
		    bbq_server_may_attempt(m_server_state, now)) {
			start_server_round(now);
		}

		/*
		 * A station the server did not publish an hour ago keeps its
		 * providers while the server is asked again: if the answer is
		 * still no, or the server is down, nothing was lost waiting.
		 */
		if (!m_scraping && m_station_not_served_utc == 0) {
			return;
		}
	}

	if (!m_station_id.isEmpty()) {
		if (due(bbq_wu_product::observed, now)) {
			attempt(bbq_wu_product::observed, now);
		}
		if (due(bbq_wu_product::current_station, now)) {
			attempt(bbq_wu_product::current_station, now);
		}
	}

	if (m_have_geocode) {
		if (due(bbq_wu_product::nowcast, now)) {
			attempt(bbq_wu_product::nowcast, now);
		}
		if (due(bbq_wu_product::hourly, now)) {
			attempt(bbq_wu_product::hourly, now);
		}
		if (m_station_id.isEmpty() && due(bbq_wu_product::current_point, now)) {
			attempt(bbq_wu_product::current_point, now);
		}
		if (overdue(m_backfill_attempted, backfill_freshness_s, now)) {
			attempt_backfill(now);
		}

		/*
		 * Pinned stations, asked for on the heartbeat rather than at
		 * startup: a launch already has everything else outstanding,
		 * and these are the least urgent thing the program fetches.
		 */
		queue_pinned(now);
		attempt_fill(now);

		if (overdue(m_radar_attempted, radar_freshness_s, now)) {
			attempt_radar(now);
		}
		if (overdue(m_extended_attempted, extended_freshness_s, now)) {
			attempt_extended(now);
		}
	}
}

void bbq_wu_feed::show_saved(const bbq_composite &saved) {
	m_composite = saved;
	emit updated();
	emit settled();
}

void bbq_wu_feed::set_station(const QString &station_id) {
	if (station_id == m_station_id) {
		return;
	}

	m_station_id = station_id;

	/*
	 * A coordinate derived from the OLD station does not describe this
	 * one, so it goes (sec 2.6.7.4).
	 *
	 * Keeping it was worse than stale. refresh() would fire the forecast
	 * bands at the previous station's garden while the observed band
	 * read the new one -- the two-places-on-one-axis failure sec 2.6.7
	 * exists to prevent -- and because a geocode was still held, the
	 * observed handler's "derive one" branch never ran, so the new
	 * station's coordinate was never learned and never re-cached. The
	 * settings layer already dropped its copy on the same edit; this is
	 * the in-memory half of that.
	 *
	 * A pinned coordinate survives, because it was never the station's
	 * to begin with.
	 */
	if (!m_geocode_pinned) {
		m_have_geocode = false;
	}

	/*
	 * The backfill is due again, whatever the clock says (sec 12.13).
	 *
	 * Its six-hour interval is a statement about the DATA -- yesterday
	 * cannot change -- and that reasoning does not survive the station
	 * changing, because it is a different station's yesterday. Left
	 * alone, a station edit inside the window would fetch today's two
	 * rows for the new station and none of the day behind it, so
	 * verification for it would start a day late and look like the
	 * starvation of sec 12.13 all over again.
	 *
	 * Changing the station is exactly when somebody most wants the new
	 * one to have a history: it is what you do after discovering the
	 * old one was reporting rubbish.
	 */
	m_backfill_attempted = 0;

	/*
	 * AND ITS MEASUREMENTS GO WITH IT (sec 14.8).
	 *
	 * The argument above is about a coordinate and applies unchanged to
	 * data: observations belonging to the old station do not describe
	 * this one. Nothing dropped them, so the observed band sat in the
	 * composite until a fetch for the new station happened to replace
	 * it -- and where that fetch fails, which is the ordinary case on a
	 * train, the window never closes. The graph then draws the previous
	 * station's thermometer under the new station's name.
	 *
	 * Worse than stale, for the same reason as the geocode: the band
	 * still carries the OLD fetch time, so sec 2.4's staleness check
	 * reports it healthy. A wrong number that looks fresh outranks
	 * every honest one on the same axis.
	 *
	 * Replaced with an empty series rather than left out, because
	 * present-but-empty is what sec 2.6.6 counts as missing -- so the
	 * display says the observed band is absent, which is true, instead
	 * of saying nothing.
	 *
	 * Only where one is actually held. Setting an empty band on a feed
	 * that never had one would invent an absence to report, and the
	 * first station set at startup is exactly that case.
	 *
	 * EVERY band, not just the observed one (sec 14.8.1). The first
	 * version of this dropped observations alone and left the identical
	 * fault in five others -- including the worst of them, since
	 * `current` is fetched by station id and outranks everything at the
	 * present instant, so a stale one answers "what is it doing now"
	 * with another station's thermometer.
	 *
	 * The forecast bands are fetched by COORDINATE rather than by
	 * station, and they go for a consequential reason rather than the
	 * same one: this function has just dropped the geocode they were
	 * fetched for, so they describe a place the feed no longer claims.
	 * Where the geocode was PINNED it is not dropped, it was never the
	 * station's, and neither are they.
	 */
	std::vector<bbq_band> stale = {bbq_band::observed, bbq_band::current};

	if (!m_geocode_pinned) {
		stale.push_back(bbq_band::nowcast_fine);
		stale.push_back(bbq_band::nowcast);
		stale.push_back(bbq_band::extended);
		stale.push_back(bbq_band::hourly);
		stale.push_back(bbq_band::regional);
	}

	for (bbq_band band : stale) {
		if (m_composite.has_band(band)) {
			m_composite.set_series(bbq_series(band, QString()));
		}
	}

	m_observed_fetched_utc = 0;
	m_loaded_from = 0;
	m_loaded_to = 0;

	/*
	 * AND THIS STATION HAS NEVER BEEN ASKED (sec 14.9).
	 *
	 * The freshness record is kept per PRODUCT, and the question it
	 * answers -- may this be fetched again yet -- is per STATION for
	 * these two. refresh() papers over the difference by asking for
	 * both unconditionally, which is why the gap went unnoticed; but
	 * refresh() declines while a round is outstanding, and changing
	 * station is exactly what somebody does while watching a slow one.
	 * The next heartbeat then finds the OLD station was asked a minute
	 * ago and declines too, so the new station's measurements arrive an
	 * interval late, ruled fresh on the strength of a question about
	 * somewhere else.
	 *
	 * Only the two that are asked for by station id. The coordinate
	 * bands are the geocode's business and are handled where it is
	 * dropped.
	 */
	m_attempted.remove(static_cast<int>(bbq_wu_product::observed));
	m_attempted.remove(static_cast<int>(bbq_wu_product::current_station));

	/* What the server said about the old station says nothing about this one. */
	m_station_not_served_utc = 0;
	m_server_head.clear();
	m_server_head_generated = 0;
	m_server_attempted = 0;
	load_server_state();
	load_schedule();
}

void bbq_wu_feed::forget_location_freshness() {
	/*
	 * Only the bands that are asked for BY COORDINATE. The observed and
	 * current-station products are asked for by station id, so a moved
	 * coordinate says nothing about them -- they are reset where the
	 * STATION changes instead, and the backfill has its own reset there
	 * for its own reason.
	 *
	 * This comment used to say they needed no reset at all, on the
	 * grounds that refresh() asks for them unconditionally. That is
	 * true and was not enough: refresh() declines while a round is
	 * outstanding, and sec 14.9 is what that cost.
	 */
	m_attempted.remove(static_cast<int>(bbq_wu_product::nowcast));
	m_attempted.remove(static_cast<int>(bbq_wu_product::hourly));
	m_attempted.remove(static_cast<int>(bbq_wu_product::current_point));

	m_radar_attempted = 0;
	m_extended_attempted = 0;
}

void bbq_wu_feed::set_geocode(double latitude, double longitude, bool pinned) {
	/*
	 * A MOVE invalidates the forecast bands (sec 2.6.7.5).
	 *
	 * Their freshness intervals say how long the weather at a place
	 * stays worth re-reading; they say nothing about a different place.
	 * Without this, changing the station left the graph showing the old
	 * town's forecast until each band's timer ran out on its own -- up
	 * to fifteen minutes for the nowcast and a full HOUR for the hourly
	 * band, while the observed band beside it already described
	 * somewhere else. That is the two-places-on-one-axis failure sec
	 * 2.6.7 exists to prevent, arriving by the clock rather than by the
	 * coordinate.
	 *
	 * Compared before it is stored, and only a real move counts: this is
	 * also called every time a coordinate is DERIVED from an observed
	 * response, which is most fetches, and resetting there would refetch
	 * every band every time.
	 */
	const bool moved = m_have_geocode &&
	                   (m_latitude != latitude || m_longitude != longitude);

	m_latitude = latitude;
	m_longitude = longitude;
	m_have_geocode = true;
	m_geocode_pinned = pinned;

	if (moved) {
		forget_location_freshness();
	}
}

int bbq_wu_feed::record_corrected(qint64 now_utc) {
	if (!m_history.is_open() || m_station_id.isEmpty()) {
		return 0;
	}

	/*
	 * Over the composite's own coverage rather than the view's.
	 *
	 * corrected_forecast() is normally asked for whatever is on screen,
	 * which is right for drawing and wrong for archiving: what gets
	 * stored would then depend on where somebody had dragged the graph.
	 * The forecast horizon is what the bands cover, so that is what is
	 * queued.
	 */
	const qint64 from = qMax(now_utc, m_composite.begin_utc());
	const qint64 to = m_composite.end_utc();

	if (to <= from) {
		return 0;
	}

	const bbq_series corrected = bbq_corrected_forecast(
	        m_composite, m_history, m_station_id, from, to, now_utc);

	if (corrected.is_empty()) {
		return 0;
	}

	return m_history.record_forecast(m_station_id, corrected, now_utc);
}

int bbq_wu_feed::verify_all() {
	if (!m_history.is_open()) {
		return 0;
	}

	/*
	 * DRIVEN BY THE QUEUE, not by what is being watched (sec 14.5).
	 *
	 * Asking the queue who has rows reaches three cases with one rule:
	 * the watched station, a pinned one whose observations are arriving
	 * precisely so that it can be scored, and one that is neither -- a
	 * queue somebody moved away from, which under the old rule was never
	 * scored AND never expired, so it leaked for ever.
	 *
	 * The clock is read once. Reading it per station would let a sweep
	 * that crosses a second expire two stations against two different
	 * cutoffs, which is a difference nobody could ever reproduce.
	 */
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	int checked = 0;

	for (const QString &station : m_history.stations_with_pending()) {
		checked += m_history.verify(station);
		m_history.expire(station, now);
	}

	return checked;
}

/*
 * Say the observed band is behind, and name what is behind (sec 16.101).
 *
 * Called once a round has settled, so every band this round fetched is
 * in the composite and the two cases can be told apart. Both sentences
 * carry the SAME measured staleness, because that is the right number
 * for "is the archive advancing" either way -- what differs is who it
 * accuses.
 */
void bbq_wu_feed::report_observed_staleness(qint64 now_utc) {
	const qint64 behind = m_observed_behind_s;
	const QString short_day = m_observed_short_day;
	m_observed_behind_s = 0;
	m_observed_short_day.clear();

	if (behind <= 0 && short_day.isEmpty()) {
		return;
	}

	const bbq_series *live = m_composite.band(bbq_band::current);

	/*
	 * The same moment the staleness was measured against, when a caller
	 * names one (sec 16.105). Reading the clock again here would let a
	 * test anchor one half of the comparison and not the other, which
	 * is how the first version of this passed at midnight for a reason
	 * that would have failed in the afternoon.
	 */
	const qint64 now =
	        now_utc > 0 ? now_utc : QDateTime::currentSecsSinceEpoch();

	const bool station_is_answering =
	        live != nullptr && !live->is_empty() &&
	        now - live->samples().back().start_utc < 3600;

	if (!short_day.isEmpty()) {
		/*
		 * The same complaint either way, with the cause appended where
		 * it is known. A hole somebody can expect to close is a
		 * different thing to read than one nobody has explained.
		 */
		emit band_failed(
		        QStringLiteral("observed"),
		        station_is_answering
		                ? tr("%1; the station is answering, so this is the "
		                     "provider's history endpoint lagging and should "
		                     "fill in").arg(short_day)
		                : short_day);
	}

	if (behind <= 0) {
		return;
	}

	if (live != nullptr && !live->is_empty()) {
		const qint64 reported = live->samples().back().start_utc;

		/*
		 * The station answering more recently than its own history is
		 * Weather Underground's history endpoint running behind its
		 * current one, which sec 16.79 measured across three stations
		 * at once and so is the provider rather than the station.
		 */
		if (bbq_history_is_behind(behind, reported, now)) {
			/*
			 * bbq_describe_duration answers "0 min" under a minute,
			 * which is right for a duration and reads as a mistake in
			 * a sentence about when something last spoke. Said in
			 * words here rather than by changing a helper five other
			 * messages share.
			 */
			const qint64 fresh = now - reported;
			const QString when =
			        fresh < 60
			                ? tr("just now")
			                : tr("%1 ago").arg(bbq_describe_duration(fresh));

			emit band_failed(
			        QStringLiteral("observed"),
			        tr("the history endpoint is %1 behind; %2 itself "
			           "reported %3")
			                .arg(bbq_describe_duration(behind))
			                .arg(m_station_id)
			                .arg(when));
			return;
		}
	}

	if (behind > 0) {
		emit band_failed(QStringLiteral("observed"),
		                 tr("%1 has not reported for %2")
		                         .arg(m_station_id)
		                         .arg(bbq_describe_duration(behind)));
	}
}

void bbq_wu_feed::finish_one() {
	--m_outstanding;
	if (m_outstanding <= 0) {
		m_outstanding = 0;

		/*
		 * Checked when a round settles rather than on a timer of its
		 * own: a round is exactly when new observations have arrived,
		 * so it is the only moment anything new can be verifiable.
		 */
		report_observed_staleness();

		const int checked = verify_all();

		/*
		 * The correction is queued AFTER the scoring, so it is built
		 * from the statistics this round produced rather than the
		 * previous one's (sec 12.20.4).
		 *
		 * This ran first, on the stated reasoning that the raw bands
		 * and the correction should wait on the same observations. They
		 * do either way -- the raw bands were recorded when their
		 * responses arrived, earlier in the round, and nothing about
		 * this order changes what any of them is scored against. The
		 * reason was wrong and the order it justified cost a round: a
		 * bucket crossing the twenty-pairing minimum during verify_all
		 * produced no correction until the round after.
		 */
		record_corrected(QDateTime::currentSecsSinceEpoch());
		if (checked > 0) {
			emit verified(checked);
		}

		emit settled();
	}
}

void bbq_wu_feed::discover_stations() {
	if (!m_have_geocode) {
		return;
	}

	m_discovery_latitude = m_latitude;
	m_discovery_longitude = m_longitude;
	m_discovery_outstanding = true;

	++m_outstanding;
	m_client->fetch_nearby(m_latitude, m_longitude);
}

void bbq_wu_feed::discover_stations_at(double latitude, double longitude) {
	m_discovery_latitude = latitude;
	m_discovery_longitude = longitude;
	m_discovery_outstanding = true;

	++m_outstanding;
	m_client->fetch_nearby(latitude, longitude);
}

double bbq_wu_feed::moved_since_discovery(double latitude,
                                          double longitude) const {
	double was_latitude = 0.0;
	double was_longitude = 0.0;

	/*
	 * Never discovered, or a store that cannot say. Both read as "must
	 * discover": declining on the strength of not knowing would leave a
	 * fresh install with an empty station list for ever.
	 */
	if (!m_history.discovery_origin(&was_latitude, &was_longitude)) {
		return -1.0;
	}

	return km_between(was_latitude, was_longitude, latitude, longitude);
}

bool bbq_wu_feed::discover_stations_if_moved(double latitude,
                                            double longitude) {
	const double moved = moved_since_discovery(latitude, longitude);

	if (moved >= 0.0 && moved < discovery_move_km) {
		/*
		 * Still here, so ask whether it has simply been long enough.
		 * A zero stamp is an origin written before this was recorded
		 * and reads as "long ago" rather than "just now", which is the
		 * safe direction: one extra discovery, once.
		 */
		const qint64 ran = m_history.discovery_ran_utc();
		const qint64 now = QDateTime::currentSecsSinceEpoch();

		/*
		 * ASKED THROUGH `overdue`, which is where this rule lives
		 * (sec 16.81.2). This was `ran != 0 && now - ran < stale`,
		 * which is the same sentence with the future case missing: a
		 * stamp ahead of the clock made the difference negative, so
		 * discovery was skipped until the clock caught up to it.
		 *
		 * The helper's own comment says it exists so the one thing
		 * every band has to agree about is written once. This is what
		 * not using it costs.
		 */
		if (!overdue(ran, discovery_stale_s, now)) {
			return false;
		}
	}

	discover_stations_at(latitude, longitude);
	return true;
}

std::vector<bbq_station> bbq_wu_feed::stations_near(double latitude,
                                                     double longitude) const {
	std::vector<std::pair<double, bbq_station>> near;

	for (const bbq_station &one : stations()) {
		/* Remembered from a setting, never discovered. */
		if (one.latitude == 0.0 && one.longitude == 0.0) {
			continue;
		}

		const double km = km_between(latitude, longitude, one.latitude, one.longitude);
		if (km <= station_reach_km) {
			near.emplace_back(km, one);
		}
	}

	std::stable_sort(near.begin(), near.end(),
	                 [](const auto &left, const auto &right) {
		return left.first < right.first;
	});

	std::vector<bbq_station> sorted;
	for (const auto &one : near) {
		sorted.push_back(one.second);
	}
	return sorted;
}

void bbq_wu_feed::search_places(const QString &query) {
	if (query.trimmed().isEmpty()) {
		return;
	}

	++m_outstanding;
	m_client->fetch_places(query);
}

void bbq_wu_feed::queue_pinned(qint64 now_utc) {
	/*
	 * The decision lives in pinned_worth_fetching, which is public so a
	 * headless test can watch it (sec 15.7.2). This is the wiring: if
	 * the queue stopped being built from that list, the skip would be a
	 * correct function nothing called.
	 */
	for (const QString &id : pinned_worth_fetching()) {
		if (m_pinned_queue.contains(id) || m_pinned_in_flight == id) {
			continue;
		}

		const qint64 last = m_pinned_attempted.value(id, 0);
		if (overdue(last, backfill_freshness_s, now_utc)) {
			m_pinned_queue.append(id);
		}
	}

	dispatch_pinned();
}

void bbq_wu_feed::dispatch_pinned() {
	if (!m_pinned_in_flight.isEmpty() || m_pinned_queue.isEmpty()) {
		return;
	}

	m_pinned_in_flight = m_pinned_queue.takeFirst();
	m_pinned_attempted.insert(m_pinned_in_flight,
	                          QDateTime::currentSecsSinceEpoch());
	++m_outstanding;

	/*
	 * Yesterday: a pinned station is kept for its history, and a day that
	 * has ended is asked for once.
	 */
	m_pinned_day = station_yesterday(m_pinned_in_flight);
	m_client->fetch_observed_pinned(m_pinned_in_flight,
	                                m_pinned_day.toString(QStringLiteral("yyyyMMdd")));
}

/*
 * One missing day, of the watched station or else of a pinned one (sec
 * 12.13.4). By the pinned stations' way, which archives and says nothing on
 * the status line, and has one request out at a time.
 */
void bbq_wu_feed::attempt_fill(qint64 now_utc) {
	if (!m_pinned_in_flight.isEmpty() || !m_history.is_open() ||
	    !overdue(m_fill_attempted, fill_freshness_s, now_utc)) {
		return;
	}
	m_fill_attempted = now_utc;
	if (m_scheduled) {
		m_succeeded.insert(QStringLiteral("fill"), now_utc);
		save_schedule();
	}

	QStringList stations{m_station_id};
	for (const bbq_station &one : m_history.pinned_stations()) {
		stations.append(one.id);
	}
	for (const QString &station : stations) {
		const QDate day = station.isEmpty() ? QDate() : missing_day(station, now_utc);
		if (day.isValid()) {
			ask_for_day(station, day);
			return;
		}
	}
}

void bbq_wu_feed::ask_for_day(const QString &station, const QDate &day) {
	qInfo("bbq-predictor: asking for %s of %s, which the archive lacks",
	      qUtf8Printable(day.toString(Qt::ISODate)), qUtf8Printable(station));
	m_pinned_in_flight = station;
	m_pinned_day = day;
	++m_outstanding;
	m_client->fetch_observed_pinned(station, day.toString(QStringLiteral("yyyyMMdd")));
}

/*
 * One at a time, the next when this one is in, for as long as the view stays
 * where it wants them. From the provider for a station vibes.se serves as
 * well: the server's own history ends where it first heard of the station.
 */
void bbq_wu_feed::attempt_view_fill() {
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	if (m_timer == nullptr || !m_timer->isActive() ||
	    !overdue(m_view_fill_failed, view_fill_retry_s, now)) {
		return;
	}
	const QDate day = day_wanted_in_view(now);
	if (!day.isValid()) {
		return;
	}
	if (m_outstanding > 0 || !m_pinned_in_flight.isEmpty()) {
		m_view_rest->start(2000);
		return;
	}
	ask_for_day(m_station_id, day);
}

QDate bbq_wu_feed::day_wanted_in_view(qint64 now_utc) const {
	if (m_station_id.isEmpty() || !m_history.is_open() || m_view_to <= m_view_from ||
	    m_view_to - m_view_from > view_fill_span_s) {
		return QDate();
	}
	const QTimeZone zone = station_zone(m_station_id);
	const QDate yesterday = station_yesterday(m_station_id, now_utc);
	const QDate first = qMax(QDateTime::fromSecsSinceEpoch(m_view_from, zone).date(),
	                         yesterday.addDays(-fill_days));
	const QDate last = qMin(QDateTime::fromSecsSinceEpoch(m_view_to, zone).date(),
	                        yesterday.addDays(-1));
	const QList<QByteArray> asked =
	        m_history.state_value(QStringLiteral("filled/") + m_station_id).split(',');
	for (QDate day = last; day >= first; day = day.addDays(-1)) {
		if (day_wanted(m_station_id, day, zone, asked)) {
			return day;
		}
	}
	return QDate();
}

bool bbq_wu_feed::day_wanted(const QString &station, const QDate &day, const QTimeZone &zone,
                             const QList<QByteArray> &asked) const {
	const qint64 from = day.startOfDay(zone).toSecsSinceEpoch();
	const qint64 to = day.addDays(1).startOfDay(zone).toSecsSinceEpoch();
	const qint64 newest = m_history.newest_observation(station, from, to);
	const bool good = newest != 0 && day_short_by(newest, day, zone) <= backfill_short_s &&
	                  !m_history.is_in_whole_degrees(station, from, to);
	return !good && !asked.contains(day.toString(QStringLiteral("yyyyMMdd")).toLatin1());
}

QDate bbq_wu_feed::missing_day(const QString &station, qint64 now_utc) const {
	const qint64 earliest = m_history.earliest_observation(station);
	if (earliest <= 0) {
		return QDate();
	}

	const QTimeZone zone = station_zone(station);
	const QDate yesterday = station_yesterday(station, now_utc);
	const QDate first = qMax(QDateTime::fromSecsSinceEpoch(earliest, zone).date(),
	                         yesterday.addDays(-fill_days));
	const QList<QByteArray> asked =
	        m_history.state_value(QStringLiteral("filled/") + station).split(',');

	for (QDate day = yesterday.addDays(-1); day >= first; day = day.addDays(-1)) {
		if (day_wanted(station, day, zone, asked)) {
			return day;
		}
	}
	return QDate();
}

void bbq_wu_feed::note_day_filled(const QString &station, const QDate &day) {
	if (!day.isValid() || !m_history.is_open()) {
		return;
	}
	const QString name = QStringLiteral("filled/") + station;
	const QByteArray stamp = day.toString(QStringLiteral("yyyyMMdd")).toLatin1();
	const QByteArray oldest =
	        day.addDays(-fill_days).toString(QStringLiteral("yyyyMMdd")).toLatin1();
	QByteArrayList kept{stamp};
	for (const QByteArray &one : m_history.state_value(name).split(',')) {
		if (!one.isEmpty() && one != stamp && one > oldest) {
			kept.append(one);
		}
	}
	m_history.set_state_value(name, kept.join(','));
}

void bbq_wu_feed::note_partial_store(int given, int stored) {
	/*
	 * THE STORE'S OWN FAILURES WERE INVISIBLE (sec 12.13.2).
	 *
	 * `record_observations` returns how many rows it wrote and every
	 * caller discarded it, while a failed insert set `last_error` that
	 * nothing read after the store was opened. So a write that lost
	 * half a day looked exactly like one that lost nothing: the fetch
	 * succeeded, the band was drawn, and the rows were simply not
	 * there.
	 *
	 * Observations are the case where the two numbers MUST agree --
	 * every sample is an upsert keyed on its own timestamp, so nothing
	 * legitimately collapses. Forecasts are deliberately kept one per
	 * band and bucket, so fewer stored than given is ordinary there and
	 * this is not applied to them.
	 */
	if (!m_history.is_open() || stored == given) {
		return;
	}

	emit band_failed(QStringLiteral("observed"),
	                 tr("the store took %1 of %2 observations: %3")
	                         .arg(stored)
	                         .arg(given)
	                         .arg(m_history.last_error()));
}

bool bbq_observed_day_has_ended(qint64 newest_utc, qint64 today_began_utc) {
	return newest_utc < today_began_utc;
}

bool bbq_history_is_behind(qint64 behind_s, qint64 reported_utc,
                           qint64 now_utc) {
	/*
	 * No special case for "no current reading". A missing one arrives
	 * here as nought, and nought is further from now than any staleness
	 * this can be asked about, so the comparison below already answers
	 * false -- the station keeps the benefit of the doubt it had before
	 * this existed.
	 *
	 * The guard that used to say so is gone because it could not fail:
	 * sabotaging it away left every case answering the same, which is a
	 * branch that documents an intention the arithmetic already holds.
	 *
	 * A NEGATIVE reading, from a clock that has moved, is further still
	 * and answers the same way.
	 */

	/*
	 * Strictly newer, so a current endpoint serving the SAME cached
	 * reading as the history one does not read as evidence against it.
	 * That is the case this is most likely to meet -- both endpoints
	 * behind the same cache -- and it is a quiet station as far as
	 * anybody can tell from here.
	 */
	return now_utc - reported_utc < behind_s;
}

void bbq_wu_feed::check_day_is_whole(const bbq_series &measured,
                                     qint64 now_utc) {
	/*
	 * A SHORT ANSWER IS NOT AN ERROR, and that is the problem
	 * (sec 12.13.1).
	 *
	 * Sec 2.6.5.1 cost an archive and several hours: a stale cache
	 * variant returned 78 observations where the day held 288, and
	 * nothing could tell. Every band answered, every status was 200, and
	 * 78 rows parse exactly as well as 288 -- so the only evidence was a
	 * store that quietly stopped growing.
	 *
	 * The check is on TIME rather than on count, because stations report
	 * at whatever cadence they like: 96 rows a day is a normal station
	 * and 288 is another, and a threshold on rows would have to know
	 * which. A day that has ended is different -- whatever the cadence,
	 * its last observation should be near its end.
	 *
	 * Reported through band_failed, which is what puts it on the status
	 * line. That line is what finally diagnosed sec 2.6.5.1 after logcat
	 * had been read twice, and a truncated day is exactly the thing it
	 * exists to say out loud.
	 */
	if (measured.is_empty()) {
		return;
	}

	/*
	 * WHICH DAY THIS IS, ASKED OF THE DATA (sec 16.63).
	 *
	 * It used to be asked of `m_backfill_day`, a member set just before
	 * the backfill request went out. Two observed requests are in
	 * flight at once -- today's and the backfill's -- both arrive in
	 * this same handler, and one member cannot say which reply is
	 * which. Whichever landed first consumed it, so the two checks were
	 * SWAPPED: today's part-day was measured against yesterday's end,
	 * where it cannot be short and so always passed, and yesterday's
	 * complete day went to the staleness branch and was reported as a
	 * station that had stopped reporting.
	 *
	 * Measured on a station fetched for the first time, which is when
	 * the backfill runs: 288 rows, a whole day at a five-minute
	 * cadence, ending 53 seconds before its day did -- announced as
	 * "ILIDIN21 has not reported for 9 h 25 min".
	 *
	 * The reply knows which day it holds, and a series that ends before
	 * today began is a day that has ENDED. No member, so nothing to
	 * share and no ordering to get right.
	 */
	const qint64 now =
	        now_utc > 0 ? now_utc : QDateTime::currentSecsSinceEpoch();

	/*
	 * Midnight of the day `now` falls in where the station is, which says
	 * so in its reply. By the device's midnight a station seven hours west
	 * of it, read in the morning, was one that had stopped in the night
	 * (sec 2.6.5.3).
	 */
	const QTimeZone zone =
	        measured.zone().isValid() ? measured.zone() : QTimeZone::systemTimeZone();
	const qint64 today_began = QDateTime::fromSecsSinceEpoch(now, zone)
	                                   .date()
	                                   .startOfDay(zone)
	                                   .toSecsSinceEpoch();
	const qint64 newest_seen = measured.samples().back().start_utc;

	if (!bbq_observed_day_has_ended(newest_seen, today_began)) {
		/*
		 * TODAY'S fetch, where the question is different (sec 12.13.3).
		 *
		 * A day still in progress cannot be short -- it has not
		 * finished -- so what matters is whether the station is still
		 * reporting. Measured on the night this was written:
		 * ISTOCK877's newest observation sat at 02:04 while a
		 * neighbouring station was current to 03:19, and nothing said
		 * so. sec 2.4's staleness check answers "when did we last
		 * FETCH", which stays healthy while a quiet station is fetched
		 * faithfully and returns the same rows every time.
		 */
		const qint64 behind = now - newest_seen;

		if (behind > station_quiet_s) {
			/*
			 * WHICH OF THE TWO IT IS, SAID OUT LOUD (sec 16.101).
			 *
			 * This sentence is true of the endpoint that was asked and
			 * reads as an accusation against the station, which sec
			 * 16.79 recorded and left. It cost a reader an hour again
			 * on 2026-09-08: the fetch said ISTOCK877 had not reported
			 * for 12 h 20 min while the current endpoint answered with
			 * a reading fifteen minutes old, and finding that out meant
			 * going to the provider by hand.
			 *
			 * The program already knows. `current` is fetched in the
			 * same round and lands in the composite, so a reading much
			 * newer than the observed band's newest row is Weather
			 * Underground's history endpoint running behind its own
			 * current one -- across stations, per sec 16.79 -- and not
			 * a station gone quiet.
			 *
			 * Both sentences report the same measured staleness,
			 * because that is the right number for "is the archive
			 * advancing" either way. What differs is who it names.
			 */
			/*
			 * HELD UNTIL THE ROUND SETTLES, because the evidence has
			 * not arrived yet.
			 *
			 * The replies come back in whatever order the network
			 * gives them, and on the run that prompted this the
			 * observed reply was handled first: consulting the
			 * composite here found no current band at all and the
			 * message came out unchanged. The bands are only all
			 * present once the round is done, which is where this is
			 * now decided.
			 *
			 * A member, which this flow has been bitten by before --
			 * two observed replies once shared one slot and swapped
			 * their checks. Only the today-branch reaches this line,
			 * since a reply holding a day that has ENDED returns by
			 * the other path, so there is at most one writer per
			 * round. Taken as a maximum anyway: the cost is nothing
			 * and the alternative is trusting that argument to stay
			 * true.
			 */
			m_observed_behind_s = qMax(m_observed_behind_s, behind);
		}

		return;
	}

	/*
	 * The day this reply actually covers, taken from its own newest
	 * sample rather than from what was asked for -- so a reply is
	 * checked against the day it holds even if two are outstanding.
	 */
	const QDate asked = QDateTime::fromSecsSinceEpoch(newest_seen, zone).date();

	const qint64 short_by = day_short_by(newest_seen, asked, zone);

	if (short_by <= backfill_short_s) {
		return;
	}

	/*
	 * HELD, like the staleness above and for the same reason
	 * (sec 16.106).
	 *
	 * "the archive has a hole in it" is true and reads as a fault in
	 * this program's storage. On 2026-09-09 the window carried it while
	 * the cause was Weather Underground's history endpoint sitting
	 * fourteen hours behind its own current one -- which sec 16.79
	 * measured, and which fills in by itself once the endpoint catches
	 * up. A reader told the archive is holed and not told it is
	 * self-healing has been given the alarming half.
	 */
	m_observed_short_day = tr("%1 returned only %2 rows, ending %3 before "
	                          "the day did -- the archive has a hole in it")
	                               .arg(asked.toString(Qt::ISODate))
	                               .arg(measured.size())
	                               .arg(bbq_describe_duration(short_by));
}

QTimeZone bbq_wu_feed::station_zone(const QString &station) const {
	const QTimeZone kept(m_history.state_value(QStringLiteral("zone/") + station));
	return kept.isValid() ? kept : QTimeZone::systemTimeZone();
}

void bbq_wu_feed::keep_station_zone(const QString &station, const bbq_series &series) {
	const QString name = QStringLiteral("zone/") + station;
	if (!m_history.is_open() || station.isEmpty() || !series.zone().isValid() ||
	    m_history.state_value(name) == series.zone().id()) {
		return;
	}
	m_history.set_state_value(name, series.zone().id());
}

QDate bbq_wu_feed::station_yesterday(const QString &station, qint64 now_utc) const {
	const qint64 now = now_utc > 0 ? now_utc : QDateTime::currentSecsSinceEpoch();
	return QDateTime::fromSecsSinceEpoch(now, station_zone(station)).date().addDays(-1);
}

QDate bbq_wu_feed::backfill_day_wanted(const QString &station) const {
	const QDate day = station_yesterday(station);
	const QTimeZone zone = station_zone(station);

	/*
	 * Neither of these can be established, and declining on the
	 * strength of not knowing would turn an unopened store into a
	 * silent refusal to ever backfill. So they answer "ask".
	 */
	if (!m_history.is_open() || station.isEmpty()) {
		return day;
	}

	const qint64 begins = day.startOfDay(zone).toSecsSinceEpoch();
	const qint64 ends = day.addDays(1).startOfDay(zone).toSecsSinceEpoch();
	const qint64 newest = m_history.newest_observation(station, begins, ends);

	/*
	 * Nothing at all for that day is the case the backfill EXISTS for,
	 * so it is emphatically worth asking.
	 */
	if (newest == 0) {
		return day;
	}

	if (day_short_by(newest, day, zone) <= backfill_short_s) {
		return QDate();
	}

	return day;
}

QStringList bbq_wu_feed::pinned_worth_fetching() const {
	QStringList worth;

	if (!m_history.is_open()) {
		return worth;
	}

	for (const bbq_station &one : m_history.pinned_stations()) {
		/*
		 * The watched station is fetched properly and far more often;
		 * queueing it here as well would spend a request to learn what
		 * it already knows.
		 */
		if (one.id == m_station_id || one.id.isEmpty()) {
			continue;
		}

		/*
		 * The same skip as the watched station's, against the same day:
		 * a pinned station is fetched for yesterday only, so one
		 * already held whole has nothing to ask for (sec 15.7.1). This
		 * is where it costs most -- every pinned station was another
		 * request per launch.
		 */
		if (!backfill_day_wanted(one.id).isValid()) {
			continue;
		}

		worth.append(one.id);
	}

	return worth;
}

void bbq_wu_feed::attempt_backfill(qint64 now_utc) {
	if (m_station_id.isEmpty()) {
		return;
	}

	/*
	 * DECLINE A DAY THE STORE ALREADY HOLDS WHOLE (sec 15.7.1).
	 *
	 * The stamp is still set, so this is not re-asked on every beat.
	 * Without the skip a launch spent a request on yesterday whatever
	 * the archive held, and the archive upserts -- so the re-fetch
	 * changed no row and left no trace that it had happened. The cost
	 * lands on somebody else's quota (sec 2.5), which is the reason it
	 * is worth declining rather than merely tidy.
	 */
	/*
	 * In a scheduled round the stamp outlives the process (sec 15.16):
	 * held in memory alone, every publisher round asked for yesterday
	 * again, a request every five minutes where six hours was meant.
	 */
	const QDate wanted = backfill_day_wanted(m_station_id);
	m_backfill_attempted = now_utc;
	if (m_scheduled) {
		m_succeeded.insert(QStringLiteral("backfill"), now_utc);
		save_schedule();
	}
	if (!wanted.isValid()) {
		return;
	}

	++m_outstanding;

	/*
	 * The same product as today's request, deliberately. The response
	 * handler archives whatever arrives and then rebuilds the series
	 * from the STORE rather than from the reply, so two answers for two
	 * days accumulate instead of replacing one another -- which is the
	 * property that makes this a two-line change rather than a new band.
	 */
	const QString stamp = QStringLiteral("yyyyMMdd");
	const QDate day = wanted;

	/*
	 * Nothing is remembered about which day was asked for.
	 *
	 * It used to be, and one member could not hold the answer for two
	 * observed requests in flight at once (sec 16.63). The reply says
	 * which day it covers, so check_day_is_whole asks it rather than
	 * asking what was sent.
	 */
	m_client->fetch_observed(m_station_id, day.toString(stamp));
}

void bbq_wu_feed::attempt_radar(qint64 now_utc) {
	m_radar_attempted = now_utc;
	++m_outstanding;
	m_met->fetch_nowcast(m_latitude, m_longitude);
}

void bbq_wu_feed::attempt_extended(qint64 now_utc) {
	m_extended_attempted = now_utc;
	++m_outstanding;
	m_open->fetch(m_latitude, m_longitude);
	attempt_regional();
}

/*
 * On the extended band's schedule: the same provider, and a forecast that
 * moves no faster. One request a round once the model is known; up to
 * three, once, for a place nobody has asked about.
 */
void bbq_wu_feed::attempt_regional() {
	m_regional.at(m_latitude, m_longitude);
	const QString model = m_regional.to_ask();
	if (model.isEmpty()) {
		return;
	}

	++m_outstanding;
	m_open->fetch_regional(m_latitude, m_longitude, model);
}

/*
 * Every fetch goes through an attempt, and an attempt is what records
 * the time. Firing a request without recording it leaves the band
 * looking as though it had never been asked for, so the next heartbeat
 * asks again -- which is exactly what used to happen sixty seconds
 * after every launch.
 */
void bbq_wu_feed::start_forecast_bands() {
	const qint64 now = QDateTime::currentSecsSinceEpoch();

	if (!m_scheduled || scheduled_due("radar", radar_freshness_s, now)) {
		attempt_radar(now);
	}
	if (!m_scheduled || scheduled_due("extended", extended_freshness_s, now)) {
		attempt_extended(now);
	}
	if (!m_scheduled || scheduled_due("nowcast", freshness_s(bbq_wu_product::nowcast), now)) {
		attempt(bbq_wu_product::nowcast, now);
	}
	if (!m_scheduled || scheduled_due("hourly", freshness_s(bbq_wu_product::hourly), now)) {
		attempt(bbq_wu_product::hourly, now);
	}
}

/*
 * The station's own position, where the archive has it and nothing else
 * has said (project.md sec 2.6.7.7). A station that has gone quiet sends
 * no reply to derive one from, and without one no forecast is asked for.
 */
void bbq_wu_feed::place_from_archive() {
	if (m_have_geocode || m_station_id.isEmpty() || !m_history.is_open()) {
		return;
	}

	for (const bbq_station &one : m_history.stations()) {
		if (one.id != m_station_id) {
			continue;
		}
		if (one.latitude != 0.0 || one.longitude != 0.0) {
			set_geocode(one.latitude, one.longitude, false);
		}
		return;
	}
}

void bbq_wu_feed::refresh() {
	if (m_outstanding > 0) {
		return;
	}

	place_from_archive();

	if (m_station_id.isEmpty() && !m_have_geocode) {
		emit band_failed(QStringLiteral("all"),
		                 tr("no station pinned and no geocode set"));
		emit settled();
		return;
	}

	const qint64 now = QDateTime::currentSecsSinceEpoch();

	if (server_active()) {
		start_server_round(now);
		if (m_scraping || m_station_not_served_utc != 0) {
			start_provider_round(now);
		}
		return;
	}

	start_provider_round(now);
}

void bbq_wu_feed::start_provider_round(qint64 now) {
	if (!m_station_id.isEmpty()) {
		if (!m_scheduled ||
		    scheduled_due("observed", freshness_s(bbq_wu_product::observed), now)) {
			attempt(bbq_wu_product::observed, now);
		}
		if (!m_scheduled ||
		    scheduled_due("current", freshness_s(bbq_wu_product::current_station), now)) {
			attempt(bbq_wu_product::current_station, now);
		}

		/*
		 * Here as well as in tick(), because tick() refuses to run
		 * while anything is outstanding and a launch has everything
		 * outstanding. A phone app that is opened, looked at and
		 * backgrounded may never reach an idle heartbeat at all, so a
		 * backfill that only happened there would never happen on the
		 * device it matters most on. The interval still governs: a
		 * fresh process has never asked, which is overdue by
		 * definition.
		 */
		if (overdue(m_backfill_attempted, backfill_freshness_s, now)) {
			attempt_backfill(now);
		}

		/* The publisher has no heartbeat. A window has one, and the rest
		 * of a launch goes before a day weeks old. */
		if (m_scheduled) {
			attempt_fill(now);
		}
	}

	if (m_have_geocode) {
		start_forecast_bands();

		/*
		 * Only without a station: the station's current endpoint
		 * carries a real rain rate where this one carries none
		 * (sec 3.9.2).
		 */
		if (m_station_id.isEmpty()) {
			attempt(bbq_wu_product::current_point, now);
		}
	}
}

/* --- vibes.se (project.md sec 15.12) ----------------------------------- */

void bbq_wu_feed::set_server(const QByteArray &public_key,
                             std::vector<bbq_server_route> routes) {
	m_server_key = public_key.size() == 32 ? public_key : QByteArray();
	if (m_server_key.isEmpty()) {
		return;
	}

	if (m_server == nullptr) {
		m_server = new bbq_server_client(m_net, this);
		connect(m_server, &bbq_server_client::finished, this,
		        [this](const std::vector<bbq_server_result> &results) {
			if (m_fetching_months) {
				months_done(results);
			} else {
				server_round_done(results);
			}
		});
	}
	m_server->set_routes(std::move(routes));
	load_server_state();
}

bool bbq_wu_feed::server_active() const {
	/*
	 * Not for a coordinate somebody pinned: the server's bands are for
	 * the station's own place, and a pinned point is somewhere else.
	 */
	const bool unserved_lately =
	        m_station_not_served_utc != 0 &&
	        QDateTime::currentSecsSinceEpoch() - m_station_not_served_utc < bbq_unserved_recheck_s;

	return m_server != nullptr && !m_server_key.isEmpty() &&
	       bbq_wire_station_valid(m_station_id) && !unserved_lately && !m_geocode_pinned;
}

void bbq_wu_feed::start_server_round(qint64 now_utc) {
	if (m_server->is_busy()) {
		return;
	}
	m_server_attempted = now_utc;
	m_fetching_months = false;
	++m_outstanding;

	bbq_server_request manifest;
	manifest.kind = bbq_wire_kind::stations;
	bbq_server_request index;
	index.kind = bbq_wire_kind::index;
	index.station = m_station_id;
	bbq_server_request head;
	head.kind = bbq_wire_kind::head;
	head.station = m_station_id;
	head.have = m_server_head;
	m_server->fetch({manifest, index, head});
}

bool bbq_wu_feed::apply_head(const QByteArray &file, bool remember, QString *why) {
	bbq_wire_head head;
	if (!bbq_wire_read_head(file, m_server_key, m_station_id, &head, why)) {
		return false;
	}

	/* Never backwards: an older head than the one held is a replay or a stale cache. */
	if (head.generated_utc < m_server_head_generated) {
		return true;
	}
	m_server_head = file;
	m_server_head_generated = head.generated_utc;

	/*
	 * Each band replaces its own and no other, so a band this head omits
	 * keeps the copy already held, under its own older fetch time, for
	 * the staleness instrument to judge (sec 15.12.4).
	 */
	for (bbq_series &band : head.bands) {
		if (band.band() == bbq_band::observed) {
			note_partial_store(int(band.size()),
			                   m_history.record_observations(m_station_id, band));
			m_observed_fetched_utc = band.fetched_utc();
		} else if (band.band() != bbq_band::current) {
			m_history.record_forecast(m_station_id, band, band.fetched_utc());
		}
		const bool observed = band.band() == bbq_band::observed;
		m_composite.set_series(std::move(band));
		if (observed) {
			load_observations();
		}
	}

	if (remember) {
		m_history.set_state_value(QStringLiteral("head/") + m_station_id, file);
	}
	emit updated();
	return true;
}

void bbq_wu_feed::server_round_done(const std::vector<bbq_server_result> &results) {
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	QString why;

	if (results.size() != 3 || results[0].status != bbq_server_status::ok) {
		server_failed(now, tr("vibes.se did not answer"));
		finish_one();
		return;
	}

	/*
	 * A manifest that verifies is the server answering, whatever else
	 * happens; one that does not is no better than silence, since it is
	 * exactly what a captive portal or an impostor would send.
	 */
	QStringList stations;
	if (!bbq_wire_read_stations(results[0].file, m_server_key, &stations, &why)) {
		server_failed(now, tr("vibes.se sent a manifest that does not verify: %1").arg(why));
		finish_one();
		return;
	}

	/*
	 * Not served is not an outage: the server is up and simply does not
	 * publish this station, so the providers are asked straight away
	 * rather than after half an hour of waiting for nothing.
	 */
	if (!stations.contains(m_station_id)) {
		bbq_server_record_success(m_server_state, now);
		m_scraping = false;
		const bool providers_running = m_station_not_served_utc != 0;
		m_station_not_served_utc = now;
		save_server_state();
		if (!providers_running) {
			start_provider_round(now);
		}
		finish_one();
		return;
	}
	m_station_not_served_utc = 0;

	/* The head: applied when new, kept when unchanged. */
	const bbq_server_result &head = results[2];
	/*
	 * A head that does not verify is no better than silence, as the
	 * manifest above is. It was dropped without a word and the round
	 * counted as a success, so the server stayed healthy and scraping
	 * stayed off while the bands went stale with nothing saying why.
	 */
	if (head.status == bbq_server_status::ok) {
		if (!apply_head(head.file, true, &why)) {
			server_failed(now, tr("vibes.se sent a head that does not verify: %1").arg(why));
			finish_one();
			return;
		}
	} else if (head.status != bbq_server_status::unchanged) {
		server_failed(now, tr("vibes.se has no head for %1").arg(m_station_id));
		finish_one();
		return;
	}

	/*
	 * And one that verifies but is old is a failure too (sec 15.12.1):
	 * a stopped publisher or a daemon replaying its last valid head
	 * answers every round, and counting those as successes froze the
	 * client on old bands with the fallback never coming. Applied all
	 * the same -- it is still the newest there is, under its own age.
	 */
	if (bbq_server_head_is_stale(m_server_head_generated, now, m_server_policy)) {
		server_failed(now, tr("vibes.se's newest forecast is %1 hours old")
		                           .arg((now - m_server_head_generated) / 3600));
		finish_one();
		return;
	}

	std::vector<bbq_wire_index_entry> entries;
	if (results[1].status != bbq_server_status::ok ||
	    !bbq_wire_read_index(results[1].file, m_server_key, m_station_id, &entries, &why)) {
		server_failed(now, tr("vibes.se sent no usable index: %1").arg(why));
		finish_one();
		return;
	}

	bbq_server_record_success(m_server_state, now);
	m_scraping = false;
	save_server_state();

	/*
	 * The months this archive lacks or holds an older copy of, newest
	 * first, a dozen a round: a fresh install catches up over a few
	 * rounds rather than in one long download.
	 */
	/* Nowhere to keep a month: fetching one would be fetching it every round. */
	m_months_wanted.clear();
	if (!m_history.is_open()) {
		m_months_requested = 0;
		finish_one();
		return;
	}

	const std::map<int, QByteArray> held = m_history.server_months(m_station_id);
	for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
		const auto found = held.find(it->month);
		if (found == held.end() || found->second != it->digest) {
			m_months_wanted.push_back(*it);
			if (m_months_wanted.size() == 12) {
				break;
			}
		}
	}

	m_months_requested = int(m_months_wanted.size());
	if (m_months_wanted.empty()) {
		finish_one();
		return;
	}

	std::vector<bbq_server_request> requests;
	for (const bbq_wire_index_entry &entry : m_months_wanted) {
		bbq_server_request month;
		month.kind = bbq_wire_kind::month;
		month.station = m_station_id;
		month.month = entry.month;
		requests.push_back(month);
	}
	m_fetching_months = true;
	m_server->fetch(std::move(requests));
}

void bbq_wu_feed::months_done(const std::vector<bbq_server_result> &results) {
	m_fetching_months = false;
	int applied = 0;
	QStringList refused;

	for (size_t i = 0; i < m_months_wanted.size(); ++i) {
		const bbq_wire_index_entry &entry = m_months_wanted[i];
		const bbq_server_result result = i < results.size() ? results[i] : bbq_server_result();
		QString why;
		bbq_wire_month_rows rows;

		/*
		 * The index's digest ties the month to the signed index as well
		 * as to its own signature: a validly signed but OLDER month cannot
		 * be passed off as the one the index names.
		 */
		if (result.status == bbq_server_status::failed) {
			why = tr("no route answered");
		} else if (result.status != bbq_server_status::ok) {
			why = tr("the server did not hand it over");
		} else if (uint32_t(result.file.size()) != entry.bytes) {
			why = tr("%1 bytes where the index says %2")
			              .arg(result.file.size())
			              .arg(entry.bytes);
		} else if (bbq_wire_digest(result.file) != entry.digest) {
			why = tr("not the copy the index names");
		} else {
			QString unread;
			if (!bbq_wire_read_month(result.file, m_server_key, m_station_id,
			                         entry.month, &rows, &unread)) {
				why = tr("does not verify: %1").arg(unread);
			}
		}
		if (!why.isEmpty()) {
			refused << bbq_wire_month_name(entry.month) + QStringLiteral(": ") + why;
			continue;
		}

		/*
		 * Stored per provider, so each row keeps who reported it. Held only
		 * once every row is in the archive: a month marked held is asked
		 * for again only when it changes on the server, which a past one
		 * seldom does, so marking one the archive refused lost its rows.
		 */
		size_t start = 0;
		size_t stored = 0;
		while (start < rows.samples.size()) {
			size_t end = start;
			while (end < rows.samples.size() && rows.provider[end] == rows.provider[start]) {
				++end;
			}
			bbq_series run(bbq_band::observed, rows.providers.at(rows.provider[start]));
			run.set_samples(std::vector<bbq_sample>(rows.samples.begin() + long(start),
			                                        rows.samples.begin() + long(end)));
			stored += size_t(m_history.record_observations(m_station_id, run));
			start = end;
		}
		if (stored != rows.samples.size()) {
			/* The archive's fault, not the server's: said as the scrape says it. */
			note_partial_store(int(rows.samples.size()), int(stored));
			applied += stored > 0 ? 1 : 0;
			continue;
		}
		if (!m_history.set_server_month(m_station_id, entry.month, entry.digest)) {
			refused << bbq_wire_month_name(entry.month) +
			                   QStringLiteral(": stored, but not marked held: %1")
			                           .arg(m_history.last_error());
		}
		++applied;
	}

	m_months_wanted.clear();
	if (applied > 0) {
		load_observations();
		emit updated();
	}
	if (!refused.isEmpty()) {
		emit months_refused(refused);
	}
	finish_one();
}

void bbq_wu_feed::server_failed(qint64 now_utc, const QString &reason) {
	bbq_server_record_failure(m_server_state, now_utc, m_server_policy);
	emit band_failed(QStringLiteral("server"), reason);

	/*
	 * The keyless bands still come straight from their providers while
	 * the server is away -- that is not scraping, and it keeps the graph
	 * alive through an outage. The probe is what tells an outage from a
	 * traveller with no network at all (sec 15.12.1).
	 */
	if (m_have_geocode) {
		if (overdue(m_radar_attempted, radar_freshness_s, now_utc)) {
			attempt_radar(now_utc);
		}
		if (overdue(m_extended_attempted, extended_freshness_s, now_utc)) {
			attempt_extended(now_utc);
		}
	}
	probe_network(now_utc);

	if (!m_scraping && bbq_server_should_scrape(m_server_state, m_server_policy)) {
		m_scraping = true;
		start_provider_round(now_utc);
	}
	save_server_state();
}

void bbq_wu_feed::probe_network(qint64 now_utc) {
	/*
	 * Any HTTP answer at all from a host that is not the server: the
	 * status does not matter, only that something on the internet
	 * replied. open-meteo, because it is already a provider here and
	 * asking it for its root costs it nothing.
	 */
	QNetworkReply *reply = m_net->head(
	        QNetworkRequest(QUrl(QStringLiteral("https://api.open-meteo.com/"))));
	connect(reply, &QNetworkReply::finished, this, [this, reply, now_utc]() {
		reply->deleteLater();
		if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() <= 0) {
			return;
		}
		bbq_server_record_network_ok(m_server_state, now_utc);
		if (!m_scraping && bbq_server_should_scrape(m_server_state, m_server_policy)) {
			m_scraping = true;
			start_provider_round(QDateTime::currentSecsSinceEpoch());
		}
		save_server_state();
	});
}

void bbq_wu_feed::load_server_state() {
	if (m_server_key.isEmpty()) {
		return;
	}

	QByteArray bytes = m_history.state_value(QStringLiteral("policy"));
	QDataStream in(&bytes, QIODevice::ReadOnly);
	qint32 route = 0;
	qint32 failures = 0;
	in >> m_server_state.last_success_utc >> m_server_state.outage_since_utc >>
	        m_server_state.last_failure_utc >> failures >> m_server_state.network_ok_utc >>
	        m_server_state.next_attempt_utc >> route;
	if (in.status() != QDataStream::Ok) {
		m_server_state = bbq_server_state();
		route = 0;
	} else {
		m_server_state.failures = failures;
	}
	if (m_server) {
		m_server->set_preferred_route(route);
	}
	m_scraping = bbq_server_should_scrape(m_server_state, m_server_policy);

	/*
	 * The last head this station was sent, applied again at once: an
	 * offline launch shows the forecast it last had rather than nothing,
	 * each band under its own fetch time.
	 */
	if (bbq_wire_station_valid(m_station_id)) {
		const QByteArray head = m_history.state_value(QStringLiteral("head/") + m_station_id);
		/* One that no longer verifies, under a new key, is simply not shown. */
		QString unread;
		if (!head.isEmpty()) {
			apply_head(head, false, &unread);
		}
	}
}

void bbq_wu_feed::save_server_state() {
	QByteArray bytes;
	QDataStream out(&bytes, QIODevice::WriteOnly);
	out << m_server_state.last_success_utc << m_server_state.outage_since_utc
	    << m_server_state.last_failure_utc << qint32(m_server_state.failures)
	    << m_server_state.network_ok_utc << m_server_state.next_attempt_utc
	    << qint32(m_server ? m_server->preferred_route() : 0);
	m_history.set_state_value(QStringLiteral("policy"), bytes);
}

/* --- the publisher's schedule (project.md sec 15.16) ----------------- */

/*
 * Thirty seconds of slack, for the timer's own randomised delay: a band on
 * a five-minute interval, fetched at one round, must be due at the next
 * even when that round fires a few seconds early.
 */
const qint64 scheduled_slack_s = 30;

bool bbq_wu_feed::scheduled_due(const char *band, int interval_s, qint64 now_utc) const {
	const qint64 last = m_succeeded.value(QString::fromLatin1(band), 0);
	return last > now_utc || now_utc - last >= interval_s - scheduled_slack_s;
}

bool bbq_wu_feed::current_reading_holds(qint64 now_utc) const {
	const qint64 arrived = m_succeeded.value(QStringLiteral("current"), 0);
	return arrived > 0 && arrived <= now_utc && now_utc - arrived < bbq_current_validity_s;
}

void bbq_wu_feed::note_success(const char *band) {
	if (!m_scheduled) {
		return;
	}
	m_succeeded.insert(QString::fromLatin1(band), QDateTime::currentSecsSinceEpoch());
	save_schedule();
}

/*
 * Kept per station, in the store's named values: the success times and a
 * coordinate the station's own reply supplied. A pinned coordinate is not
 * kept -- it is the command line's, and comes again with each run.
 */
void bbq_wu_feed::load_schedule() {
	m_succeeded.clear();
	if (!m_scheduled || !m_history.is_open() || m_station_id.isEmpty()) {
		return;
	}

	const QByteArray bytes = m_history.state_value(QStringLiteral("schedule/") + m_station_id);
	QDataStream in(bytes);
	in.setVersion(QDataStream::Qt_6_0);
	quint32 version = 0;
	QHash<QString, qint64> succeeded;
	bool have_point = false;
	double latitude = 0.0;
	double longitude = 0.0;
	in >> version >> succeeded >> have_point >> latitude >> longitude;
	if (in.status() != QDataStream::Ok || version != 1 || succeeded.size() > 32) {
		return;
	}

	m_succeeded = succeeded;

	/*
	 * A round that mends an old day while today's readings are not due
	 * loads them from the archive, and their age is that of the last
	 * round that fetched them. As nought it was published, and every
	 * applet said "Never updated" until the next round.
	 */
	m_observed_fetched_utc = succeeded.value(QStringLiteral("observed"), 0);

	/* Not a success but an attempt, as the backfill's interval is (sec 12.13). */
	m_backfill_attempted = succeeded.value(QStringLiteral("backfill"), 0);
	m_fill_attempted = succeeded.value(QStringLiteral("fill"), 0);

	if (have_point && !m_have_geocode && std::isfinite(latitude) && std::isfinite(longitude) &&
	    std::abs(latitude) <= 90.0 && std::abs(longitude) <= 180.0) {
		m_latitude = latitude;
		m_longitude = longitude;
		m_have_geocode = true;
	}
}

void bbq_wu_feed::save_schedule() {
	if (!m_scheduled || !m_history.is_open() || m_station_id.isEmpty()) {
		return;
	}

	QByteArray bytes;
	QDataStream out(&bytes, QIODevice::WriteOnly);
	out.setVersion(QDataStream::Qt_6_0);
	const bool derived = m_have_geocode && !m_geocode_pinned;
	out << quint32(1) << m_succeeded << derived << (derived ? m_latitude : 0.0)
	    << (derived ? m_longitude : 0.0);
	m_history.set_state_value(QStringLiteral("schedule/") + m_station_id, bytes);
}

int bbq_wu_feed::wu_requests() const {
	return m_client->sent() + m_keys->sent();
}

bool bbq_wu_feed::open_history(const QString &path) {
	if (!m_history.open(path)) {
		m_history_error = m_history.last_error();
		return false;
	}

	/* The server's state lives in the store, so it can only be read now. */
	load_server_state();

	load_schedule();

	/* And so does the last key that worked (sec 2.6.1.3). */
	m_keys->remember(QString::fromLatin1(m_history.state_value(QStringLiteral("wu_key"))));
	return true;
}

bool bbq_wu_feed::set_view_range(qint64 from_utc, qint64 to_utc) {
	m_view_from = from_utc;
	m_view_to = to_utc;

	if (m_view_rest == nullptr) {
		m_view_rest = new QTimer(this);
		m_view_rest->setSingleShot(true);
		connect(m_view_rest, &QTimer::timeout, this, &bbq_wu_feed::attempt_view_fill);
	}
	m_view_rest->start(view_rest_ms);

	/*
	 * Reload only when the view has left what is in memory. This is
	 * called on every mouse move of a drag, and a database query per
	 * frame is exactly the kind of thing sec 13.1 is about.
	 *
	 * SAYING SO IS HALF THE POINT (sec 16.115). Returning early made
	 * this function cheap and left the caller pushing the composite
	 * back into the graph anyway, which threw away a cache costing
	 * 28 ms to rebuild -- so the answer has to reach the caller, not
	 * just save work here.
	 */
	if (m_loaded_to > m_loaded_from && from_utc >= m_loaded_from &&
	    to_utc <= m_loaded_to) {
		return false;
	}

	load_observations();
	return true;
}

void bbq_wu_feed::load_observations() {
	if (!m_history.is_open() || m_station_id.isEmpty()) {
		return;
	}

	if (m_view_to <= m_view_from) {
		/* Nothing has said what is being looked at yet. */
		const qint64 now = QDateTime::currentSecsSinceEpoch();
		m_view_from = now - 24 * 3600;
		m_view_to = now + 24 * 3600;
	}

	/*
	 * A margin either side, so a drag crosses loaded ground for a while
	 * before it needs the database again.
	 */
	const qint64 span = m_view_to - m_view_from;
	m_loaded_from = m_view_from - span;
	m_loaded_to = m_view_to + span;

	bbq_series stored =
	        m_history.observations(m_station_id, m_loaded_from, m_loaded_to);

	if (stored.is_empty()) {
		return;
	}

	/*
	 * Stamped with when the band was last FETCHED, not when it was read
	 * back. Reading from disk is not freshness, and sec 2.4's staleness
	 * check would otherwise report a stale band as new every time the
	 * view moved.
	 */
	stored.set_fetched_utc(m_observed_fetched_utc);

	const bbq_series *live = m_composite.band(bbq_band::observed);
	if (live != nullptr) {
		stored.set_zone(live->zone());
	}

	m_composite.set_series(std::move(stored));
}

bbq_series bbq_wu_feed::corrected_forecast(qint64 from_utc,
                                           qint64 to_utc) const {
	return bbq_corrected_forecast(m_composite, m_history, m_station_id,
	                              from_utc, to_utc,
	                              QDateTime::currentSecsSinceEpoch());
}
