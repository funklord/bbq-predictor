#ifndef BBQ_WU_FEED_H
#define BBQ_WU_FEED_H

#include <QHash>
#include <QObject>
#include <QDate>
#include <QString>
#include <QStringList>

#include "model/composite.h"
#include "server/transport.h"
#include "server/policy.h"
#include "store/history.h"
#include "met/nowcast.h"
#include "openmeteo/forecast.h"
#include "wu/client.h"
#include "wu/reader.h"

class QNetworkAccessManager;
class QTimer;
class bbq_wu_key_source;
class bbq_met_client;
class bbq_openmeteo_client;

/*
 * Keeps a bbq_composite fed from Weather Underground.
 *
 * The orchestration the diagnostic does by hand, made reusable and
 * asynchronous: no event loop of its own, so a window can own one and
 * stay responsive while the bands arrive.
 *
 * Bands land independently and the composite is updated as each does,
 * which is what sec 2.6.6 requires -- a dead station must not delay or
 * suppress the forecast bands, and an absent band is reported by name
 * rather than left as a hole.
 */
/*
 * Whether a fetched observation series covers a day that has ENDED.
 *
 * The observed band issues two requests per round -- the day in
 * progress and a backfill for the one behind it -- and both replies
 * arrive in the same handler carrying the same product. A member
 * naming the day that was asked for cannot say which reply is which:
 * whichever landed first consumed it, and the two checks were swapped
 * (sec 16.63). A complete backfill day was then reported as a station
 * that had stopped reporting, and the truncated-day check that cost
 * sec 12.13.1 never ran on a backfill at all.
 *
 * The reply knows. A series whose newest sample predates the start of
 * today is a day that has finished, and should be judged on whether it
 * reaches its end; one that does not is still running, and should be
 * judged on whether the station is still speaking.
 */
bool bbq_observed_day_has_ended(qint64 newest_utc, qint64 today_began_utc);

/*
 * Whether a stale observed band is the PROVIDER's history endpoint
 * running behind, rather than the station having gone quiet
 * (project.md sec 16.101).
 *
 * `behind_s` is how far the observed band's newest row is from now, and
 * `reported_utc` is the newest reading the station's own current
 * endpoint gave in the same round. A station answering more recently
 * than its own history says the history is what is late.
 *
 * A free function for the reason bbq_observed_day_has_ended is one: the
 * suite blocks the network, so a decision only reachable through a
 * reply is a decision nothing can test.
 */
bool bbq_history_is_behind(qint64 behind_s, qint64 reported_utc,
                           qint64 now_utc);

/*
 * How long a station the server does not publish is left before the
 * server is asked about it again (sec 15.14). The asking is the demand
 * the server admits stations by, and the hour is the daemon's own rate
 * for writing a station down, so asking oftener would add nothing.
 */
const qint64 bbq_unserved_recheck_s = 3600;

class bbq_wu_feed : public QObject {
	Q_OBJECT

public:
	explicit bbq_wu_feed(QObject *parent = nullptr);

	/*
	 * The pinned station (sec 2.6.5). Empty is a normal state: the
	 * forecast bands are geocode-keyed and need no station at all.
	 */
	void set_station(const QString &station_id);
	QString station() const { return m_station_id; }

	/*
	 * The forecast point. Derived from the station when one is pinned
	 * and no override is set (sec 2.6.7), so calling this is the
	 * override rather than the normal path.
	 */
	/*
	 * The forecast point. `pinned` says where it came from, and the
	 * distinction is load-bearing rather than informational: a pinned
	 * coordinate was chosen by configuration (an override, or --geocode)
	 * and belongs to no station, while an unpinned one is the cache
	 * derived from whichever station was being read at the time.
	 *
	 * Changing the station therefore discards an unpinned coordinate and
	 * keeps a pinned one. Sec 2.6.7.3.
	 */
	void set_geocode(double latitude, double longitude, bool pinned = true);

	bool has_geocode() const { return m_have_geocode; }

	/*
	 * Requests this feed has sent to Weather Underground, key pages
	 * included: what a round costs against the publisher's hourly budget
	 * (sec 15.14). The server and the keyless providers are not counted.
	 */
	int wu_requests() const;

	void refresh();

	/*
	 * Re-fetch each band on its own schedule (project.md sec 2.5).
	 *
	 * Per band rather than one interval for everything, because the
	 * bands do not change at the same speed: the station reports every
	 * five minutes and the fifteen-day hourly forecast does not change
	 * between breakfast and lunch. Refetching all of them on the
	 * fastest of those schedules would be four times the requests for
	 * no extra information -- against somebody else's quota, on a
	 * scraped key, which sec 2.5 is explicit about.
	 */
	/*
	 * Open the permanent store (project.md sec 12). The path is for
	 * tests; empty takes the real one. A feed whose store will not open
	 * still works -- it simply forgets, and says so.
	 */
	bool open_history(const QString &path = QString());
	const bbq_history &history() const { return m_history; }

	/*
	 * Mutable, for the one thing the interface changes about the store:
	 * which stations are pinned (sec 13). Everything else it does is a
	 * consequence of fetching.
	 */
	bbq_history &history() { return m_history; }
	QString history_error() const { return m_history_error; }

	/*
	 * Score everything scoreable, for every station holding a queue --
	 * not just the watched one (sec 14.5). Returns how many were
	 * verified, and drops what can no longer be.
	 *
	 * Public because it is otherwise reachable only at the end of a
	 * fetch round, which a test cannot run without the network. The
	 * defect it replaces was invisible for exactly that reason: pinned
	 * stations banked observations for months and were never scored
	 * against them, while the control that pins them promised they
	 * would be.
	 */
	int verify_all();

	/*
	 * Queue the CORRECTION for scoring, like any other forecast
	 * (sec 12.19).
	 *
	 * The corrected band was computed for the screen and never
	 * archived, so the one claim this project makes about its own
	 * arithmetic -- that removing a measured bias improves a forecast
	 * -- was the only claim in it nothing checked. Recording it against
	 * the same clock as the raw bands lets verify() score it beside
	 * them, and the archive then answers whether it helps.
	 *
	 * Returns how many rows were queued. Public for the reason
	 * verify_all() is: the round that would call it cannot be driven
	 * from a test without the network.
	 */
	int record_corrected(qint64 now_utc);

	/*
	 * What the graph is looking at. The observed band is served from the
	 * store rather than from the last fetch (sec 12.8), so panning into
	 * last month is the same operation as looking at this afternoon.
	 *
	 * Reloads only when the view leaves what is already in memory, and
	 * then takes a margin either side, because this is called on every
	 * mouse move during a drag.
	 */
	/*
	 * Tell the feed what the graph is showing. Returns whether anything
	 * was actually read: false means the range was already in memory and
	 * the composite is unchanged, so a caller must not rebuild anything
	 * from it (sec 16.115).
	 */
	bool set_view_range(qint64 from_utc, qint64 to_utc);

	/*
	 * The bias-corrected overlay for a range (sec 12.5). Empty until
	 * enough forecasts have been checked to justify moving a curve.
	 */
	bbq_series corrected_forecast(qint64 from_utc, qint64 to_utc) const;

	/*
	 * Discovery (sec 13). `discover_stations` asks what is around the
	 * coordinate the feed already holds; `search_places` turns a typed
	 * name into coordinates to discover from. Both are driven by the
	 * user or by a move, never by the heartbeat.
	 */
	void discover_stations();

	/*
	 * Discovery somewhere the feed is not pointed (sec 14.3). A device
	 * position answers "what is near ME", which is a different question
	 * from "what is near the station being watched" -- and must not
	 * move the forecast, or somebody in Gothenburg watching Stockholm
	 * would silently start being shown Gothenburg's weather.
	 */
	void discover_stations_at(double latitude, double longitude);

	/*
	 * DISCOVER ONLY WHEN THE FIX HAS ACTUALLY MOVED (sec 15.7.4).
	 *
	 * Returns whether it discovered. A fix that lands within
	 * discovery_move_km of where discovery last ran cannot change which
	 * stations are nearby, so asking again spends a request on a scraped
	 * key to be told what the archive already holds.
	 *
	 * Never having discovered counts as moved, so a fresh install still
	 * discovers on its first fix.
	 */
	bool discover_stations_if_moved(double latitude, double longitude);

	/*
	 * Kilometres from where discovery last ran, or -1 when it never has
	 * -- which reads as "must discover" rather than as "has not moved".
	 */
	double moved_since_discovery(double latitude, double longitude) const;
	void search_places(const QString &query);

	/*
	 * The known stations within station_reach_km of a place, nearest
	 * first. Measured here: a station's distance_km is from wherever it
	 * was last discovered.
	 */
	std::vector<bbq_station> stations_near(double latitude, double longitude) const;

	std::vector<bbq_station> stations() const { return m_history.stations(); }

	void start_auto_refresh();
	void stop_auto_refresh();

	/*
	 * Read from vibes.se before anything else (project.md sec 15.12).
	 *
	 * An empty key turns it off, and off is the state until the
	 * publisher's public key is built in: then every band comes from the
	 * providers as it always has. The publisher's own --fetch-once never
	 * calls this, since a server reading itself would publish nothing new.
	 */
	/*
	 * THE PUBLISHER'S ROUND (sec 15.16): fetch only what is due, by each
	 * band's own interval of sec 2.5.1, timed from its last SUCCESS and
	 * remembered in the store, so a new process every five minutes
	 * honours the intervals a long-lived one does. The station's derived
	 * coordinate is remembered beside it, since the observed reply that
	 * would supply it may not be due. Set before open_history and
	 * set_station; the applet never sets it, because its refresh is a
	 * person asking for everything now.
	 */
	void set_scheduled(bool scheduled) { m_scheduled = scheduled; }

	/*
	 * Whether a scheduled round's last current reading, which this round
	 * may not have been due to fetch, still covers now: it arrived within
	 * its validity of sec 3.9. Always false outside a scheduled round.
	 */
	bool current_reading_holds(qint64 now_utc) const;

	void set_server(const QByteArray &public_key,
	                std::vector<bbq_server_route> routes = bbq_server_default_routes());

	/* Whether this round goes to the server rather than to the providers. */
	bool server_active() const;

	/* The server has been gone long enough that the providers are asked too. */
	bool scraping() const { return m_scraping; }
	const bbq_server_state &server_state() const { return m_server_state; }

	const bbq_composite &composite() const { return m_composite; }

	/*
	 * Shows a saved fetch in place of one: the bands are taken as they
	 * are and nothing is asked of anybody, archived or scored.
	 */
	void show_saved(const bbq_composite &saved);
	bool is_busy() const { return m_outstanding > 0; }


signals:
	/* A band arrived and the composite changed. */
	void updated();

	/* A band did not arrive. Named, because absent must not read as empty. */
	void band_failed(const QString &band, const QString &reason);

	/*
	 * A band settled with nothing, where the display deliberately reports
	 * no failure: radar and extended, which sharpen bands that already
	 * have a source. Nothing on screen listens. The diagnostic does,
	 * because without it a run that timed out named these as bands that
	 * "had not failed, had not answered yet" (project.md sec 19).
	 */
	void band_quiet(const QString &band, const QString &reason);

	/*
	 * Months the server's index named that this round did not apply, one
	 * "YYYY-MM: why" each. Not band_failed: the rest of the round stands,
	 * the server is not counted down, and the month is asked for again
	 * next round. A publish landing between the index and the month
	 * refuses one once and cures itself, so the status line would flash
	 * for nothing; a month refused every round is a damaged file on the
	 * server, and the diagnostic and the log are where that shows
	 * (project.md sec 15.12.4).
	 */
	void months_refused(const QStringList &months);

	/* Discovery finished; the store has the stations it found. */
	void stations_discovered(int count);
	void places_found(const std::vector<bbq_wu_place> &places);

	/* Nothing further is outstanding, however it went. */
	void settled();

	/* How many queued forecasts were checked off in this round. */
	void verified(int count);

	/*
	 * The station said where it is (sec 2.6.7.1), so the derivation can
	 * be cached. Emitted rather than written here: the model does not
	 * know where settings live and should not learn.
	 */
	void geocode_derived(double latitude, double longitude);

private:
	void start_forecast_bands();
	void place_from_archive();

	/* What refresh() did before the server: every provider band. */
	void start_provider_round(qint64 now_utc);

	void start_server_round(qint64 now_utc);
	void server_round_done(const std::vector<bbq_server_result> &results);
	void months_done(const std::vector<bbq_server_result> &results);
	void server_failed(qint64 now_utc, const QString &reason);
	/*
	 * False, with why, for a head that does not verify; an older head
	 * than the one held is not applied and is not a failure.
	 */
	bool apply_head(const QByteArray &file, bool remember, QString *why);
	void load_server_state();
	void save_server_state();

	/* Sec 15.16: whether `band` is due, and the record of what arrived. */
	bool scheduled_due(const char *band, int interval_s, qint64 now_utc) const;
	void note_success(const char *band);
	void load_schedule();
	void save_schedule();
	void probe_network(qint64 now_utc);

	/*
	 * The radar and extended bands are not Weather Underground's and so
	 * are not in bbq_wu_product, which is what the schedule is keyed by.
	 * They carry their own last-attempted stamps rather than being
	 * squeezed into an enum that means something else.
	 */
	/*
	 * Yesterday's observations, which today's request cannot supply
	 * (sec 12.13). Separate because the two ask for different days on
	 * very different schedules: today's answer changes, yesterday's
	 * cannot.
	 */
	/*
	 * Forget how fresh the location-dependent bands are, because the
	 * location has moved (sec 2.6.7.5). Freshness answers "has the
	 * weather here changed since we asked", and "here" has.
	 */
	void forget_location_freshness();



	/*
	 * Say so when a finished day comes back truncated (sec 12.13.1).
	 * Public so a test can hand it a series without the network.
	 */
	/*
	 * THE BACKFILL'S DECISION, SEPARATED FROM ITS ACTION (sec 15.7.2).
	 *
	 * The day `station`'s backfill would ask for, or an INVALID QDate
	 * when there is nothing worth asking -- because the store already
	 * holds that day whole, by the same measure the reply-side
	 * complaint uses.
	 *
	 * Separated so that both call sites consult ONE decision, and so a
	 * test can watch the decision being made rather than infer it from
	 * a request going out -- which a headless suite cannot see.
	 *
	 * An invalid store or an empty station answers with yesterday --
	 * fetch -- rather than with nothing. Those cannot be established,
	 * and declining on the strength of not knowing would turn an
	 * unopened store into a silent refusal to ever backfill.
	 */
	QDate backfill_day_wanted(const QString &station) const;

	/*
	 * The newest day missing from what is held of `station`, or cut short,
	 * since its first observation and before yesterday; invalid when none
	 * is (sec 12.13.4). A day asked for once and answered is not named
	 * again: where the station was down, nothing will come.
	 */
	QDate missing_day(const QString &station, qint64 now_utc = 0) const;

	/*
	 * The newest day in view that the watched station's archive lacks, no
	 * further than a year back, or none: also before the first day held,
	 * where missing_day() does not go (sec 12.13.5).
	 */
	QDate day_wanted_in_view(qint64 now_utc = 0) const;
	void note_day_filled(const QString &station, const QDate &day);

	/*
	 * The zone whose midnight ends a day of `station`: its own, kept from
	 * its last answer, or the device's until it has given one (sec
	 * 2.6.5.3). `now_utc` is for a test to name.
	 */
	QTimeZone station_zone(const QString &station) const;
	void keep_station_zone(const QString &station, const bbq_series &series);
	QDate station_yesterday(const QString &station, qint64 now_utc = 0) const;

	/*
	 * Which pinned stations have something worth asking for, given what
	 * the store already holds. queue_pinned builds its queue from this,
	 * so asserting on it asserts the wiring rather than the arithmetic.
	 */
	QStringList pinned_worth_fetching() const;

	void attempt_backfill(qint64 now_utc);

	/*
	 * `now_utc` is nought for "ask the clock", which is what the
	 * program always passes (project.md sec 16.105).
	 *
	 * It exists because the scenario this decides on is not
	 * representable at every hour: a station is quiet when its newest
	 * sample is TODAY'S and more than 45 minutes old, and in the first
	 * 45 minutes after midnight no sample can be both. A test using the
	 * real clock therefore fails in a window each night, which is what
	 * it did at 00:59 -- for 78 minutes a day, on nothing to do with
	 * the code.
	 */
	void check_day_is_whole(const bbq_series &measured, qint64 now_utc = 0);

	/*
	 * Say so when the store wrote fewer rows than it was handed
	 * (sec 12.13.2). Public so a test can pose the mismatch directly.
	 */
	void note_partial_store(int given, int stored);

	/*
	 * Pinned stations, fetched sparingly and ONE AT A TIME (sec 14.4).
	 *
	 * Sequential is not a performance choice. These answers arrive on
	 * the same signal as the watched station's, carrying nothing that
	 * says whose they are, so the only thing that makes an answer
	 * attributable is that exactly one is outstanding.
	 */
	void queue_pinned(qint64 now_utc);
	void dispatch_pinned();
	void attempt_fill(qint64 now_utc);
	void attempt_view_fill();
	void ask_for_day(const QString &station, const QDate &day);
	bool day_wanted(const QString &station, const QDate &day, const QTimeZone &zone,
	                const QList<QByteArray> &asked) const;
	void attempt_radar(qint64 now_utc);
	void attempt_extended(qint64 now_utc);
	void attempt_regional();
	void finish_one();
	void report_observed_staleness(qint64 now_utc = 0);
	void tick();
	bool due(bbq_wu_product product, qint64 now_utc) const;
	void attempt(bbq_wu_product product, qint64 now_utc);

	QNetworkAccessManager *m_net;
	bbq_wu_key_source *m_keys;
	bbq_wu_client *m_client;
	bbq_met_client *m_met;
	bbq_openmeteo_client *m_open;

	/*
	 * Which native quarter-hourly model reaches the forecast point (sec
	 * 2.10.5), kept per run for the place it was learned at.
	 */
	bbq_regional_probe m_regional;

	bbq_composite m_composite;
	QString m_station_id;
	double m_latitude = 0.0;
	double m_longitude = 0.0;
	bool m_have_geocode = false;
	bool m_geocode_pinned = false;
	void load_observations();

	bbq_history m_history;

	/* vibes.se (sec 15.12): off while the key is empty. */
	bbq_server_client *m_server = nullptr;
	QByteArray m_server_key;
	bbq_server_policy m_server_policy;
	bbq_server_state m_server_state;
	bool m_scraping = false;
	/*
	 * When the manifest last said the server does not publish this
	 * station, or 0. Not a flag (sec 15.14): the server adds stations
	 * clients ask for, so an unserved station is asked about again
	 * after bbq_unserved_recheck_s -- which is also what keeps its
	 * demand alive -- and its providers keep running meanwhile.
	 */
	qint64 m_station_not_served_utc = 0;
	bool m_fetching_months = false;
	qint64 m_server_attempted = 0;
	qint64 m_server_head_generated = 0;
	QByteArray m_server_head;
	std::vector<bbq_wire_index_entry> m_months_wanted;

	/* Months asked for in the last round: what "fetch only what changed" is checked by. */
	int m_months_requested = 0;
	QString m_history_error;
	qint64 m_observed_fetched_utc = 0;

	/*
	 * How far behind the observed band was when this round's reply
	 * landed, nought for "nothing to say" (project.md sec 16.101).
	 *
	 * Held rather than reported at once, because naming the culprit
	 * needs the current band and that arrives in its own time.
	 */
	qint64 m_observed_behind_s = 0;

	/*
	 * A completed day that came back short, held for the same reason
	 * (project.md sec 16.106): saying WHY it is short needs the current
	 * band, and that arrives in its own time.
	 *
	 * Empty means nothing to say. Both this and the staleness above can
	 * be set in one round -- a backfill reply and a today reply take
	 * different branches -- so they are separate.
	 */
	QString m_observed_short_day;
	qint64 m_view_from = 0;
	qint64 m_view_to = 0;
	qint64 m_loaded_from = 0;
	qint64 m_loaded_to = 0;

	qint64 m_backfill_attempted = 0;

	/*
	 * Which coordinate the outstanding discovery asked about, so the
	 * origin can be recorded when the ANSWER arrives (sec 15.7.4).
	 * Recording it at dispatch would let one failed request suppress
	 * discovery for good, which is worse than the waste it replaces.
	 */
	double m_discovery_latitude = 0.0;
	double m_discovery_longitude = 0.0;
	bool m_discovery_outstanding = false;

	/* Which day the outstanding backfill asked for (sec 12.13.1). */

	QStringList m_pinned_queue;
	QString m_pinned_in_flight;
	QDate m_pinned_day;
	qint64 m_fill_attempted = 0;

	/* Runs from the last movement of the view to asking for its days. */
	class QTimer *m_view_rest = nullptr;
	qint64 m_view_fill_failed = 0;
	QHash<QString, qint64> m_pinned_attempted;
	qint64 m_radar_attempted = 0;
	qint64 m_extended_attempted = 0;

	/* Sec 15.16, used only when m_scheduled: band name to last success. */
	bool m_scheduled = false;
	QHash<QString, qint64> m_succeeded;
	int m_outstanding = 0;

	QTimer *m_timer = nullptr;

	/*
	 * When each product was last ATTEMPTED, not when it last succeeded.
	 *
	 * Attempts, because a band whose endpoint is failing would
	 * otherwise be retried on every tick -- its success time never
	 * advances, so it would look permanently due. Backing off on the
	 * band's own interval is the polite behaviour and costs nothing
	 * when everything is working.
	 *
	 * Staleness on the display still reads the SUCCESS times off the
	 * series (sec 2.4), so a band failing quietly still shows as old.
	 */
	/*
	 * The freshness record is per product and the question it answers
	 * is per station; where those disagree is reachable only with a
	 * round in flight, so a test needs to pose it directly (sec 14.9).
	 * Same device as bbq_wu_key_source's, for the same reason.
	 */
	friend class test_feed;
	friend class test_feed_server;

	/*
	 * The window's suite exists to check the WIRING between the parts
	 * (project.md sec 14.10), and some of that wiring reads this
	 * composite -- the verdict line and its tooltip are built from it.
	 * Without this a test can assert the string builder and not that
	 * anything calls it, which is the shape sec 16.42.1 was written
	 * about.
	 */
	friend class test_window;

	QHash<int, qint64> m_attempted;
};

#endif
