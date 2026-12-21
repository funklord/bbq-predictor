#include "wu/fetch_once.h"

#include <QDate>
#include <QDateTime>
#include <QEventLoop>
#include <QSet>
#include <QTextStream>
#include <QTimeZone>
#include <QTimer>

#include "model/composite.h"
#include "model/settings.h"
#include "wu/feed.h"
#include "wu/fetch_verdict.h"

#include "model/units.h"

namespace {

QString stamp(qint64 when_utc) {
	if (when_utc == 0) {
		return QStringLiteral("--");
	}

	const QTimeZone utc = bbq_utc();
	const QDateTime when = QDateTime::fromSecsSinceEpoch(when_utc, utc);
	return when.toString(QStringLiteral("MM-dd HH:mm"));
}

int count_gaps(const bbq_series &series) {
	int gaps = 0;

	for (std::size_t i = 0; i < series.size(); ++i) {
		if (series.has_gap_after(i)) {
			++gaps;
		}
	}

	return gaps;
}

QString describe_series(const bbq_series &series) {
	if (series.is_empty()) {
		return QStringLiteral("no samples");
	}

	QString text = QString::number(series.size());
	text += QStringLiteral(" samples, step ");
	text += QString::number(series.nominal_step_s());
	text += QStringLiteral("s, ");
	text += stamp(series.begin_utc());
	text += QStringLiteral("Z..");
	text += stamp(series.end_utc());
	text += QStringLiteral("Z, gaps ");
	text += QString::number(count_gaps(series));
	return text;
}

QString describe_reading(const bbq_composite &composite, qint64 when_utc) {
	const bbq_reading reading = composite.at(when_utc);
	if (!reading.is_valid()) {
		return QStringLiteral("no band covers it");
	}

	QString text;

	if (reading.sample->temperature.has_value()) {
		text += bbq_format_temperature(*reading.sample->temperature, 1);
		text += QStringLiteral(" C");
	} else {
		text += QStringLiteral("-- C");
	}

	text += QStringLiteral(", ");

	if (reading.sample->precip_rate.has_value()) {
		text += QString::number(*reading.sample->precip_rate, 'f', 2);
		text += QStringLiteral(" mm/h");
	} else {
		text += QStringLiteral("-- mm/h");
	}

	text += QStringLiteral("   from ");
	text += QString::fromLatin1(bbq_band_name(reading.series->band()));
	text += QStringLiteral(" (");
	text += reading.series->provider();
	text += QStringLiteral(")");
	return text;
}

/*
 * Walk the whole composite and report every instant no band covers.
 *
 * This exists because a single probe at "now" proves nothing: sec 3.9's
 * hole is intermittent, so a run that happens to land inside covered
 * time reports success exactly as loudly as a run that is genuinely
 * whole. Scanning says where the holes ARE, which is a claim that can
 * be checked rather than a green light that might be luck.
 *
 * Bounded by construction: it steps a fixed stride from the composite's
 * first sample to its last, so the iteration count is the coverage
 * divided by the stride and nothing about the data can extend it.
 */
void report_holes(QTextStream &out, const bbq_composite &composite, qint64 now_utc) {
	const qint64 begin = composite.begin_utc();
	const qint64 end = composite.end_utc();
	if (begin == 0 || end <= begin) {
		out << "  holes      nothing to scan\n";
		return;
	}

	/*
	 * A stride, so every boundary reported below carries up to this
	 * much error. Fine for locating holes; useless for judging whether
	 * one instant in particular is covered -- see now_covered.
	 */
	const qint64 stride = 60;
	int holes = 0;
	qint64 hole_start = 0;
	qint64 worst = 0;

	const auto close_hole = [&](qint64 at) {
		const qint64 width = at - hole_start;
		++holes;

		if (width > worst) {
			worst = width;
		}

		/*
		 * The width in units somebody reads (sec 16.45). A hole of
		 * twenty hours printed as "1196 min", which is the same fault
		 * the staleness line had and in the report a person opens when
		 * the archive looks wrong.
		 */
		out << "  hole       " << stamp(hole_start) << "Z..";
		out << stamp(at) << "Z  (" << bbq_describe_duration(width)
		    << ")\n";
		hole_start = 0;
	};

	/*
	 * Stops BEFORE the end, and closes an open hole afterwards.
	 *
	 * Two faults in one line otherwise. A sample covers a half-open
	 * span, so at(end) is never covered -- scanning up to and including
	 * it opened a hole on the final step of every run. And a hole still
	 * open when the scan finished was simply dropped: not counted, not
	 * printed. Those cancelled out on ordinary data and hid each other,
	 * but a genuinely uncovered tail would have been reported as
	 * "holes 0" -- a check answering the opposite of the truth.
	 */
	for (qint64 t = begin; t < end; t += stride) {
		const bool covered = composite.at(t).is_valid();

		if (!covered && hole_start == 0) {
			hole_start = t;
		}

		if (covered && hole_start != 0) {
			close_hole(t);
		}
	}

	if (hole_start != 0) {
		close_hole(end);
	}

	out << "  holes      " << holes;
	if (holes > 0) {
		out << ", worst " << bbq_describe_duration(worst);
	}
	out << "\n";

	/*
	 * Asked directly rather than read off the scan above.
	 *
	 * Inferring it from the stepped boundaries said IN A HOLE while the
	 * composite was answering "now" perfectly well from the current
	 * band: now had landed in the sub-stride sliver between the last
	 * uncovered step and the real edge of coverage. That is a check
	 * being wrong about code that was right, and the fix belongs in the
	 * check.
	 */
	const bool now_covered = composite.at(now_utc).is_valid();

	out << "  now        ";
	if (now_covered) {
		out << "covered\n";
	} else {
		out << "IN A HOLE -- sec 3.9 is not fixed\n";
	}

	/*
	 * The claim sec 3.9's fix actually makes, checked on its own.
	 *
	 * "now is covered" above can be true by luck -- the nowcast may
	 * happen to reach back over this instant on this particular run.
	 * What the current band promises is narrower and always testable:
	 * that IT covers now, so that when the other bands leave a hole
	 * there, something honest is sitting in it.
	 */
	const bbq_series *current = composite.band(bbq_band::current);
	out << "  current    ";
	if (current == nullptr || current->is_empty()) {
		out << "absent -- nothing anchors the present\n";
	} else if (current->at(now_utc) != nullptr) {
		out << "covers now, so the hole at now cannot reopen\n";
	} else {
		out << "present but does NOT cover now -- it is stale\n";
	}
}

} // namespace

int bbq_wu_fetch_once(const QString &station_id, const QString &geocode, int timeout_s,
                      const bbq_fetch_options &options) {
	QTextStream out(stdout);
	QTextStream error(stderr);

	/* Quiet keeps the failures and drops the report (sec 15.14). */
	QString discarded;
	if (options.quiet) {
		out.setString(&discarded);
	}

	/*
	 * Falls back to the configuration, in the same order the window
	 * uses (sec 2.6.8): the command line overrides the run, and what is
	 * configured answers when it says nothing.
	 *
	 * Without this the diagnostic reported "nothing configured" against
	 * a config file with a station in it -- the same divergence between
	 * check and application that sec 2.10.3 had just removed, arriving
	 * again in the same tool.
	 */
	QString station = station_id;
	if (station.isEmpty()) {
		station = bbq_settings::station();
	}

	/*
	 * Where the point came from goes with it, so a malformed one is
	 * reported against the place it was written: this said "--geocode
	 * wants LAT,LON" for a bad value in the settings file, naming a flag
	 * nobody had passed (sec 19).
	 */
	QString point = geocode;
	QString point_from = QStringLiteral("--geocode");
	if (point.isEmpty()) {
		point = bbq_settings::geocode_override();
		point_from = QStringLiteral("the geocode override in ") + bbq_settings::location();
	}
	if (point.isEmpty()) {
		point = bbq_settings::derived_geocode();
		point_from = QStringLiteral("the derived geocode in ") + bbq_settings::location();
	}

	if (station.isEmpty() && point.isEmpty()) {
		error << "fetch-once: nothing configured.\n";
		error << "fetch-once:   Give --station ID or --geocode LAT,LON, or\n";
		error << "fetch-once:   set a station in ";
		error << bbq_settings::location();
		error << "\n";
		return 2;
	}

	/*
	 * Driven through bbq_wu_feed rather than through the WU client.
	 *
	 * This diagnostic predated the feed and drove that client directly,
	 * so it exercised four Weather Underground products and neither of
	 * the other two providers -- a check that no longer inspected what
	 * the application does, which is the shape of vacuous pass this
	 * project keeps refusing elsewhere.
	 *
	 * It also carried its own copy of the band dispatch and the geocode
	 * derivation. Two copies of an orchestration is two things to keep
	 * in step, and the one nobody runs is the one that drifts.
	 */
	bbq_wu_feed feed;

	/*
	 * Archived, like a run of the applet is (sec 12.11).
	 *
	 * This fetches the same real observations through the same feed, and
	 * discarding them because the caller happened to be a diagnostic
	 * would put a hole in a record whose entire value is that it has no
	 * holes. A store that will not open is reported and not fatal: the
	 * check is still a check.
	 */
	feed.set_scheduled(options.scheduled);
	if (!feed.open_history(options.history_path)) {
		error << "fetch-once: history unavailable: " << feed.history_error()
		      << "\n";
	}

	if (options.use_server) {
		feed.set_server(bbq_settings::server_public_key(),
		                bbq_server_routes_from(bbq_settings::server_hosts()));
	}
	feed.set_station(station);

	if (!point.isEmpty()) {
		const QStringList parts = point.split(QLatin1Char(','));
		if (parts.size() != 2) {
			error << "fetch-once: " << point_from << " is '" << point
			      << "', which is not LAT,LON\n";
			return 2;
		}
		feed.set_geocode(parts.at(0).toDouble(), parts.at(1).toDouble());
	}

	int failures = 0;
	QSet<QString> failed_bands;
	QEventLoop loop;

	QObject::connect(&feed, &bbq_wu_feed::band_failed, &loop,
	                 [&](const QString &band, const QString &reason) {
		error << QStringLiteral("  %1").arg(band, -10);
		error << QStringLiteral(" FAIL  ");
		error << reason;
		error << "\n";
		error.flush();
		++failures;
		failed_bands.insert(band);
	});

	/*
	 * Radar and extended settle quietly when they bring nothing, and the
	 * display rightly says nothing (feed.h). The report says so, on out
	 * rather than error since it is not a failure, and the band is
	 * settled: a timeout must not then call it unanswered (sec 19).
	 */
	QSet<QString> quiet_bands;
	QObject::connect(&feed, &bbq_wu_feed::band_quiet, &loop,
	                 [&](const QString &band, const QString &reason) {
		out << QStringLiteral("  %1").arg(band, -10) << QStringLiteral(" none  ") << reason
		    << "\n";
		out.flush();
		quiet_bands.insert(band);
	});

	/*
	 * Months the server's index named and this round refused. Not a
	 * failure -- a publish mid-round causes one that the next round cures
	 * -- but the one place a month refused every round can be seen.
	 */
	QObject::connect(&feed, &bbq_wu_feed::months_refused, &loop,
	                 [&](const QStringList &months) {
		for (const QString &month : months) {
			out << QStringLiteral("  %1").arg(QStringLiteral("server"), -10)
			    << QStringLiteral(" month refused  ") << month << "\n";
		}
		out.flush();
	});

	QObject::connect(&feed, &bbq_wu_feed::settled, &loop, &QEventLoop::quit);

	/*
	 * The bound that holds whatever happens. A request that never
	 * answers settles nothing, so the loop needs an end of its own --
	 * and it lives here rather than in whatever invokes the binary,
	 * because a wrapper only guards the way somebody did not run it.
	 */
	bool timed_out = false;
	QTimer::singleShot(timeout_s * 1000, &loop, [&]() {
		timed_out = true;
		loop.quit();
	});

	out << (options.scheduled ? "fetch-once: fetching what is due, through the feed\n"
	                          : "fetch-once: fetching every band once, through the feed\n");
	out.flush();

	feed.refresh();

	/*
	 * A scheduled round seconds after the last has nothing due, and one
	 * without a request has already settled: a loop entered then runs to the
	 * timeout and calls every band unanswered.
	 */
	if (feed.is_busy()) {
		loop.exec();
	} else {
		out << "fetch-once: nothing was asked for\n";
	}

	const bbq_composite &composite = feed.composite();

	/*
	 * A TIMEOUT IS NOT A FAILURE, and saying so cost a real
	 * investigation (sec 14.7).
	 *
	 * This counted the timeout as one failed band, so a run where the
	 * key scrape was merely slow and FOUR bands were still in flight
	 * reported "1 band(s) failed" -- a count that is wrong and a word
	 * that is wrong, since none of them had failed and nothing had
	 * said they did. Read as a real failure it points at the scraper,
	 * which is the component this project already documents as fragile,
	 * so the wrong cause is also the believable one. The same command
	 * succeeded on the next run.
	 *
	 * Named rather than counted, because which bands did not arrive is
	 * the whole of what the reader needs and a number tells them none
	 * of it.
	 */
	/*
	 * Reported from the composite rather than as each band lands, so
	 * every provider is described the same way whoever supplied it.
	 */
	const bbq_band order[] = {
		bbq_band::observed,  bbq_band::current, bbq_band::nowcast_fine,
		bbq_band::nowcast,   bbq_band::extended, bbq_band::hourly,
		bbq_band::regional,
	};

	if (timed_out) {
		/*
		 * Only the bands that neither arrived nor FAILED (sec 19), decided
		 * in fetch_verdict.h where test_feed reaches it.
		 *
		 * NOT missing_bands(), which is the display's question and a
		 * narrower one: it leaves radar and extended out deliberately,
		 * because they enhance rather than supply and a complaint about
		 * them would mean nothing to a reader. A diagnostic asking what
		 * did not answer must not inherit that judgement -- a run where
		 * only the enhancements hung would have printed an empty list
		 * and read as though nothing were outstanding.
		 */
		QStringList names;
		QStringList arrived;
		for (bbq_band band : order) {
			const QString name = QString::fromLatin1(bbq_band_name(band));
			names << name;
			if (composite.band(band) != nullptr) {
				arrived << name;
			}
		}
		error << bbq_fetch_timeout_message(
		        timeout_s,
		        bbq_fetch_unanswered(names, arrived, (failed_bands + quiet_bands).values()));
	}

	for (bbq_band band : order) {
		const bbq_series *series = composite.band(band);
		if (series == nullptr) {
			continue;
		}

		out << QStringLiteral("  %1")
		                .arg(QString::fromLatin1(bbq_band_name(band)), -10);
		out << QStringLiteral(" %1  ").arg(series->provider(), -13);
		out << describe_series(*series);
		out << "\n";
	}

	out.flush();

	/*
	 * What the composite makes of it. The three probes below are the
	 * point: the same query at three instants should be answered by
	 * three different bands, which is declared precedence (sec 3.3)
	 * doing its job, and each answer says which band gave it, which is
	 * provenance surviving resolution (sec 3.4).
	 */
	const qint64 now = QDateTime::currentSecsSinceEpoch();

	out << "\ncomposite:\n";
	out << "  coverage   " << stamp(composite.begin_utc()) << "Z..";
	out << stamp(composite.end_utc()) << "Z\n";

	const std::vector<bbq_band> missing = composite.missing_bands();
	out << "  missing    ";
	if (missing.empty()) {
		out << "none";
	} else {
		for (bbq_band band : missing) {
			out << bbq_band_name(band) << " ";
		}
	}
	out << "\n";

	report_holes(out, composite, now);

	out << "  at now     " << describe_reading(composite, now) << "\n";
	out << "  at +3h     " << describe_reading(composite, now + 3 * 3600) << "\n";
	out << "  at +12h    " << describe_reading(composite, now + 12 * 3600) << "\n";
	out << "  at -2h     " << describe_reading(composite, now - 2 * 3600) << "\n";

	if (failures > 0) {
		error << QStringLiteral("fetch-once: %1 band(s) failed\n").arg(failures);
	}

	/*
	 * A BAND THAT WAS NEVER ASKED FOR HAS NOT ANSWERED (sec 16.39).
	 *
	 * `failures` counts bands that were requested and refused; it is
	 * incremented only from the band_failed handler. A band that was
	 * never REQUESTED neither fails nor arrives, so it left both this
	 * count and the timeout at zero -- and the run printed "every band
	 * answered" and returned 0 having asked for two of six.
	 *
	 * The hole is exactly one condition wide. bbq_wu_feed::refresh
	 * starts the forecast bands only under `if (m_have_geocode)`, and a
	 * band that WAS asked and neither answered nor failed would have
	 * held the loop open until the timeout. So "everything was asked"
	 * is "there was a geocode to ask with", and nothing else.
	 *
	 * The geocode is normally back-filled from the observed reply, so
	 * this is not the ordinary path: it is the one where an HTTP 200
	 * carried an empty observations array, which raises no error
	 * anywhere and left four bands unrequested in silence.
	 */
	const bool forecast_bands_asked = feed.has_geocode();

	if (!forecast_bands_asked) {
		error << "fetch-once: no geocode, so the forecast bands were "
		         "never requested -- this run asked for the station "
		         "bands alone\n";
	}

	const bbq_fetch_outcome outcome = bbq_fetch_verdict(
	        failures, timed_out, forecast_bands_asked,
	        composite.at(now).is_valid() ||
	                (options.scheduled && feed.current_reading_holds(now)));

	/*
	 * Whatever the round's outcome: the months come from the store,
	 * which a failed round leaves as it was, and the publisher keeps the
	 * last head when no band arrived. A publish that fails is an error
	 * of its own, never folded into a partial fetch.
	 */
	if (options.report) {
		options.report->wu_requests = feed.wu_requests();
		const bbq_series *observed = composite.band(bbq_band::observed);
		const bbq_series *current = composite.band(bbq_band::current);
		options.report->station_data =
		        (observed && !observed->is_empty()) || (current && !current->is_empty()) ||
		        (options.scheduled &&
		         feed.current_reading_holds(QDateTime::currentSecsSinceEpoch()));
	}

	/* The one line a quiet round prints, whatever it ends as. */
	const auto summary = [&](const char *verdict) {
		if (options.quiet) {
			QTextStream(stdout) << "fetch-once: " << station << ": " << verdict << ", "
			                    << feed.wu_requests() << " WU request(s)\n";
		}
	};

	if (options.after_round) {
		out.flush();
		const int published = options.after_round(composite, feed.history());
		if (published != 0) {
			summary("fetched, and the publish failed");
			return published;
		}
	}

	if (outcome == bbq_fetch_outcome::complete) {
		out << "fetch-once: every band answered\n";
		summary("every band answered");
		return 0;
	}

	/*
	 * PARTIAL IS NOT FAILURE, AND THE TIMER NEEDS TO KNOW WHICH (sec 15.6).
	 *
	 * A station going quiet for an hour is ordinary -- sec 12.13.1 is
	 * about exactly that -- and when it happens the other bands still
	 * answer, their rows still land in the archive, and verification
	 * still accumulates. A run like that is the daemon working, not
	 * failing.
	 *
	 * Returning 1 for it made a five-minute timer mark itself failed
	 * whenever a station was briefly quiet, which is both wrong and
	 * loud enough to drown a real fault. So the two are separated: the
	 * unit forgives 3 by name and still fails on 1, which is what makes
	 * the distinction worth having rather than a blanket
	 * SuccessExitStatus that would forgive a total outage too.
	 *
	 * Coverage of NOW is the test rather than a count of what failed,
	 * because it is the question the archive cares about: something
	 * described this moment and was written down.
	 */
	if (outcome == bbq_fetch_outcome::partial) {
		out << "fetch-once: partial -- something was missing, but the "
		       "composite still covers now\n";
		summary("partial");
		return 3;
	}

	error << "fetch-once: nothing covers now, so this run stored "
	         "nothing usable\n";
	summary("nothing usable");
	return 1;
}
