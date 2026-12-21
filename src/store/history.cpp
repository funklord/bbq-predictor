#include "store/history.h"

#include "model/grill.h"

#include <QDir>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QVariant>

#include <cmath>
#include <iterator>

namespace {

/*
 * Rain is taken to have occurred above this rate. A threshold, and
 * labelled as one (project.md sec 12.4) rather than left as a bare
 * number in a comparison.
 */
const double rain_occurred_mm_h = 0.1;

/*
 * When a quantity's observations stop counting as measurements
 * (project.md sec 12.14).
 *
 * A sensor that reports the same number for six hours is not measuring
 * anything, and scoring a forecast against it produces a bias that
 * looks exactly like a real one. Found on the station this project was
 * written against: 288 observations in a day, tempAvg 22 for every one
 * of them, dew point also 22 and humidity 99 -- a soaked or enclosed
 * probe -- while its wind and pressure moved normally. The temperature
 * verification came out at -6.67 C, which is not a forecast error but
 * the distance from the weather to a stuck probe.
 *
 * That number does not merely sit in a table. The corrected band is
 * drawn from it, so a stuck sensor becomes a curve on the graph with
 * the authority of a measurement behind it.
 *
 * Six hours and twenty-four samples, deliberately conservative. An hour
 * of unchanging temperature is ordinary weather, especially at the
 * whole-degree quantisation this source reports; six hours of it,
 * across a sunrise or a sunset, is a fault. The test is exact equality
 * rather than a tolerance, because the fault this catches is a repeated
 * number and a tolerance would start refusing calm days.
 */
const int stuck_minimum_samples = 24;
const qint64 stuck_minimum_span_s = 6 * 3600;

/*
 * How long past its valid time a queued forecast waits before it is
 * given up on. A station that goes quiet for a day should not leave the
 * queue holding rows nothing will ever check.
 */
const qint64 give_up_after_s = 36 * 3600;

/*
 * How far apart a forecast's valid time and an observation may be and
 * still be considered the same moment.
 *
 * The bands do not share a clock: an hourly forecast lands on the hour
 * and the station reports whenever it feels like it, so demanding an
 * exact match would verify almost nothing. Half the station's nominal
 * cadence is the widest that cannot match the wrong sample.
 */
const qint64 match_within_s = 150;

/*
 * THE SCORED QUANTITIES, AND WHICH GENERATION OF THE RULES SCORES EACH
 * (sec 16.120).
 *
 * One table because there used to be two: these names, and a second
 * list pairing them with epochs. A name in the second that did not
 * match the first took a fallback silently -- so a bump would have done
 * nothing at all, with the rows still arriving under the old epoch and
 * the score it was meant to restart still accumulating. `grill` was
 * already missing from one of them when this was found.
 *
 * BUMP THE EPOCH IN THE SAME COMMIT AS THE RULE. Nothing can detect a
 * rule change on its own; what this arrangement removes is the second
 * way to get it wrong, not the first.
 */
struct scored_quantity {
	const char *name;
	int epoch;
};

const scored_quantity scored[] = {
	{"temperature", 1},
	{"precip_rate", 1},
	{"wind_kph", 1},
	/*
	 * The verdict itself (sec 12.20). Not one of the fields a provider
	 * sends -- it is what this program makes of them, and the only
	 * output anybody acts on.
	 */
	{"grill", 1},
};

QString quantity_name(int index) {
	if (index < 0 || index >= int(std::size(scored))) {
		return QStringLiteral("unknown");
	}

	return QString::fromLatin1(scored[index].name);
}

/*
 * Commit, or roll back and say why. A count of rows written inside a
 * transaction is a promise only once it commits: a commit that failed
 * stored none of them, and left the transaction open, so the next
 * transaction() failed and every write after it went into one that was
 * never committed while this process lived. The callers report zero
 * rather than what they had counted.
 */
bool finish(QSqlDatabase &database, QString *error) {
	if (database.commit()) {
		return true;
	}
	*error = database.lastError().text();
	database.rollback();
	return false;
}

} // namespace

bbq_lead_bucket bbq_lead_bucket_for(qint64 lead_s) {
	if (lead_s <= 3600) {
		return bbq_lead_bucket::hour;
	}
	if (lead_s <= 3 * 3600) {
		return bbq_lead_bucket::three_hours;
	}
	if (lead_s <= 6 * 3600) {
		return bbq_lead_bucket::six_hours;
	}
	if (lead_s <= 12 * 3600) {
		return bbq_lead_bucket::twelve_hours;
	}
	if (lead_s <= 24 * 3600) {
		return bbq_lead_bucket::day;
	}
	if (lead_s <= 2 * 24 * 3600) {
		return bbq_lead_bucket::two_days;
	}
	if (lead_s <= 4 * 24 * 3600) {
		return bbq_lead_bucket::four_days;
	}
	if (lead_s <= 7 * 24 * 3600) {
		return bbq_lead_bucket::week;
	}

	return bbq_lead_bucket::beyond;
}

const char *bbq_lead_bucket_name(bbq_lead_bucket bucket) {
	switch (bucket) {
	case bbq_lead_bucket::hour:
		return "1h";
	case bbq_lead_bucket::three_hours:
		return "3h";
	case bbq_lead_bucket::six_hours:
		return "6h";
	case bbq_lead_bucket::twelve_hours:
		return "12h";
	case bbq_lead_bucket::day:
		return "1d";
	case bbq_lead_bucket::two_days:
		return "2d";
	case bbq_lead_bucket::four_days:
		return "4d";
	case bbq_lead_bucket::week:
		return "7d";
	case bbq_lead_bucket::beyond:
		return "7d+";
	}

	return "?";
}

qint64 bbq_lead_bucket_centre_s(bbq_lead_bucket bucket) {
	switch (bucket) {
	case bbq_lead_bucket::hour:
		return 1800;
	case bbq_lead_bucket::three_hours:
		return 2 * 3600;
	case bbq_lead_bucket::six_hours:
		return 4 * 3600 + 1800;
	case bbq_lead_bucket::twelve_hours:
		return 9 * 3600;
	case bbq_lead_bucket::day:
		return 18 * 3600;
	case bbq_lead_bucket::two_days:
		return 36 * 3600;
	case bbq_lead_bucket::four_days:
		return 3 * 24 * 3600;
	case bbq_lead_bucket::week:
		return 5 * 24 * 3600 + 12 * 3600;
	case bbq_lead_bucket::beyond:
		return 11 * 24 * 3600;
	}

	return 3600;
}

bbq_history::bbq_history() {
	/*
	 * A connection name of our own, so two of these -- or a test and the
	 * applet in one process -- do not fight over Qt's default handle.
	 */
	static int serial = 0;
	m_connection = QStringLiteral("bbq_history_%1").arg(++serial);
}

bool bbq_history::checkpoint() {
	if (!m_open) {
		return false;
	}

	/*
	 * TRUNCATE rather than PASSIVE, and the difference is the whole
	 * point: PASSIVE folds what it can and leaves the log file at
	 * whatever size it had reached, so a copy of the database alone is
	 * complete while the log beside it still looks like the real
	 * archive. TRUNCATE takes it to zero, and a zero-length log is
	 * unambiguous to whoever finds it.
	 *
	 * It can be refused -- a reader holding the file will do it -- and
	 * that is not an error worth reporting to anybody: the next attempt
	 * gets it, and nothing has been lost either way.
	 */
	QSqlQuery query(QSqlDatabase::database(m_connection));
	return query.exec(QStringLiteral("PRAGMA wal_checkpoint(TRUNCATE)"));
}

bbq_history::~bbq_history() {
	if (m_open) {
		/*
		 * Before the close, because after it there is no connection to
		 * ask. A destructor is the last chance on a desktop; on Android
		 * it is usually not reached at all, which is why the window
		 * also checkpoints when it stops being looked at.
		 */
		checkpoint();
		QSqlDatabase::database(m_connection).close();
		m_open = false;
	}

	QSqlDatabase::removeDatabase(m_connection);
}

bool bbq_history::exec(const QString &statement) {
	QSqlQuery query(QSqlDatabase::database(m_connection));

	if (query.exec(statement)) {
		return true;
	}

	m_last_error = query.lastError().text();
	return false;
}

QString bbq_history_default_path() {
	/*
	 * AppDataLocation, not AppConfigLocation. The INI is a preference a
	 * person edits; this is measurement, and putting megabytes of it in
	 * a config directory would be filing it under the wrong thing
	 * (sec 12.2).
	 */
	const QString directory =
	        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);

	return directory + QStringLiteral("/history.sqlite");
}


bool bbq_history_is_same_file(const QString &left, const QString &right) {
	if (left.isEmpty() || right.isEmpty()) {
		return false;
	}

	const QFileInfo one(left);
	const QFileInfo two(right);

	/*
	 * Canonical resolves symlinks and `..`, and returns empty for a
	 * path that does not exist -- so it is used only when both do.
	 */
	if (one.exists() && two.exists()) {
		return one.canonicalFilePath() == two.canonicalFilePath();
	}

	return one.absoluteFilePath() == two.absoluteFilePath();
}


bool bbq_history::open(const QString &path) {
	m_path = path;

	if (m_path.isEmpty()) {
		m_path = bbq_history_default_path();
		QDir().mkpath(QFileInfo(m_path).path());
	}

	QSqlDatabase database =
	        QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connection);
	database.setDatabaseName(m_path);

	if (!database.open()) {
		m_last_error = database.lastError().text();
		return false;
	}

	m_open = true;

	/*
	 * Write-ahead logging, because two copies of the applet open at once
	 * is a real case on this machine and the default journal makes one
	 * of them block the other. Synchronous NORMAL is the usual companion:
	 * a crash can lose the last transaction, and the last transaction is
	 * five minutes of weather that will be re-fetched anyway.
	 */
	exec(QStringLiteral("PRAGMA journal_mode = WAL"));
	exec(QStringLiteral("PRAGMA synchronous = NORMAL"));

	if (!create_schema()) {
		/*
		 * NOT OPEN AFTER ALL (sec 16.78).
		 *
		 * SQLite opens lazily: a file that is not a database at all
		 * passes `database.open()` and fails at the first statement,
		 * which is here. `m_open` was already true by then, so every
		 * one of the nineteen `if (!m_open)` guards downstream let a
		 * call through to a database that had refused to exist -- and
		 * the caller was told "Parameter count mismatch" by a prepared
		 * statement rather than "file is not a database" by the open.
		 *
		 * Seen on a corrupt archive: the applet drew, said nothing was
		 * remembered, and named the wrong cause for it on the status
		 * line.
		 */
		m_open = false;
		return false;
	}

	/*
	 * An older file gains what it lacks, before anything reads it.
	 */
	if (!migrate_schema()) {
		m_open = false;
		return false;
	}

	/*
	 * Stamped after the tables exist, so a half-created file is never
	 * marked as a whole one.
	 */
	if (schema_version() == 0) {
		exec(QStringLiteral("PRAGMA user_version = %1")
		             .arg(current_schema_version()));
	}

	return true;
}

int bbq_scoring_epoch(const QString &quantity) {
	for (const scored_quantity &known : scored) {
		if (quantity == QLatin1String(known.name)) {
			return known.epoch;
		}
	}

	/*
	 * An unlisted quantity scores under 1 rather than under nothing, so
	 * one added without touching the table above is scored from its
	 * first row. It cannot be reached by a misspelling any more: these
	 * are the same strings the rows are written with.
	 */
	return 1;
}

int bbq_history::current_schema_version() {
	return 2;
}

int bbq_history::schema_version() const {
	if (!m_open) {
		return 0;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	if (!query.exec(QStringLiteral("PRAGMA user_version")) || !query.next()) {
		return 0;
	}

	return query.value(0).toInt();
}

bool bbq_history::migrate_schema() {
	/*
	 * ASKED OF THE TABLE, NOT OF THE VERSION STAMP (sec 16.120).
	 *
	 * `user_version` is a claim about the file written by whoever made
	 * it; `table_info` is the file. They agree in every case anybody has
	 * met, and when they do not it is the shape that decides whether a
	 * statement below will work.
	 */
	QSqlQuery columns(QSqlDatabase::database(m_connection));
	if (!columns.exec(QStringLiteral("PRAGMA table_info(verification)"))) {
		m_last_error = columns.lastError().text();
		return false;
	}

	bool has_epoch = false;
	bool has_table = false;

	while (columns.next()) {
		has_table = true;
		if (columns.value(1).toString() == QStringLiteral("epoch")) {
			has_epoch = true;
		}
	}

	if (!has_table || has_epoch) {
		/*
		 * The shape is current. Make the stamp say so, because the
		 * rebuild below commits before writing it: a process that dies
		 * in that window leaves a migrated table claiming to be the old
		 * one, and this early return is the only place that could ever
		 * notice.
		 */
		if (has_epoch && schema_version() != current_schema_version()) {
			exec(QStringLiteral("PRAGMA user_version = %1")
			             .arg(current_schema_version()));
		}

		return true;
	}

	/*
	 * SQLite cannot add a column to a primary key, so the table is
	 * rebuilt. Every existing row is stamped with the CURRENT epoch of
	 * its own quantity rather than with nothing: these rows were
	 * produced by today's rules, and stamping them zero would discard
	 * every score in the archive on the morning the column landed --
	 * which is the opposite of what the column is for.
	 */
	if (!exec(QStringLiteral("BEGIN IMMEDIATE"))) {
		return false;
	}

	const bool built =
	        exec(QStringLiteral(
	                "CREATE TABLE verification_rebuilt ("
	                "station TEXT NOT NULL,"
	                "band INTEGER NOT NULL,"
	                "quantity TEXT NOT NULL,"
	                "lead_bucket INTEGER NOT NULL,"
	                "epoch INTEGER NOT NULL,"
	                "count INTEGER NOT NULL,"
	                "sum_error REAL NOT NULL,"
	                "sum_absolute_error REAL NOT NULL,"
	                "sum_square_error REAL NOT NULL,"
	                "PRIMARY KEY (station, band, quantity, lead_bucket, epoch))")) &&
	        exec(QStringLiteral(
	                "INSERT INTO verification_rebuilt SELECT station, band, "
	                "quantity, lead_bucket, 1, count, sum_error, "
	                "sum_absolute_error, sum_square_error FROM verification"));

	if (!built) {
		exec(QStringLiteral("ROLLBACK"));
		return false;
	}

	/*
	 * Then the quantities whose current epoch is not 1, one statement
	 * each. Written this way rather than as a CASE so that adding a
	 * quantity to bbq_scoring_epoch needs no second edit here.
	 */
	QSqlQuery quantities(QSqlDatabase::database(m_connection));
	if (quantities.exec(QStringLiteral(
	            "SELECT DISTINCT quantity FROM verification_rebuilt"))) {
		while (quantities.next()) {
			const QString quantity = quantities.value(0).toString();
			const int epoch = bbq_scoring_epoch(quantity);

			if (epoch == 1) {
				continue;
			}

			QSqlQuery stamp(QSqlDatabase::database(m_connection));
			stamp.prepare(QStringLiteral(
			        "UPDATE verification_rebuilt SET epoch = ? "
			        "WHERE quantity = ?"));
			stamp.addBindValue(epoch);
			stamp.addBindValue(quantity);
			stamp.exec();
		}
	}

	if (!exec(QStringLiteral("DROP TABLE verification")) ||
	    !exec(QStringLiteral(
	            "ALTER TABLE verification_rebuilt RENAME TO verification"))) {
		exec(QStringLiteral("ROLLBACK"));
		return false;
	}

	if (!exec(QStringLiteral("COMMIT"))) {
		return false;
	}

	exec(QStringLiteral("PRAGMA user_version = %1")
	             .arg(current_schema_version()));
	return true;
}

bool bbq_history::create_schema() {
	/*
	 * Observations. The primary key is what makes re-storing harmless:
	 * the same station reporting the same instant twice is one row, so a
	 * refresh that overlaps the last one costs nothing.
	 */
	if (!exec(QStringLiteral(
	            "CREATE TABLE IF NOT EXISTS observation ("
	            "station TEXT NOT NULL,"
	            "valid_utc INTEGER NOT NULL,"
	            "duration_s INTEGER NOT NULL,"
	            "temperature REAL,"
	            "precip_rate REAL,"
	            "wind_kph REAL,"
	            "provider TEXT NOT NULL,"
	            "PRIMARY KEY (station, valid_utc))"))) {
		return false;
	}

	/*
	 * The queue. The UNIQUE index is the bound described in sec 12.6 --
	 * one forecast per band per valid time per lead bucket, so
	 * re-forecasting the same hour every refresh stores it once per
	 * bucket rather than once per fetch.
	 */
	if (!exec(QStringLiteral(
	            "CREATE TABLE IF NOT EXISTS forecast_pending ("
	            "station TEXT NOT NULL,"
	            "band INTEGER NOT NULL,"
	            "lead_bucket INTEGER NOT NULL,"
	            "issued_utc INTEGER NOT NULL,"
	            "valid_utc INTEGER NOT NULL,"
	            "temperature REAL,"
	            "precip_rate REAL,"
	            "precip_chance REAL,"
	            "wind_kph REAL,"
	            "PRIMARY KEY (station, band, valid_utc, lead_bucket))"))) {
		return false;
	}

	if (!exec(QStringLiteral(
	            "CREATE INDEX IF NOT EXISTS forecast_pending_valid "
	            "ON forecast_pending (station, valid_utc)"))) {
		return false;
	}

	/*
	 * Sums, not samples. Everything the field's usual scores need can be
	 * recovered from these three and the count: bias from the signed
	 * sum, MAE from the absolute one, RMSE from the squared one.
	 */
	if (!exec(QStringLiteral(
	            "CREATE TABLE IF NOT EXISTS verification ("
	            "station TEXT NOT NULL,"
	            "band INTEGER NOT NULL,"
	            "quantity TEXT NOT NULL,"
	            "lead_bucket INTEGER NOT NULL,"
	            "epoch INTEGER NOT NULL,"
	            "count INTEGER NOT NULL,"
	            "sum_error REAL NOT NULL,"
	            "sum_absolute_error REAL NOT NULL,"
	            "sum_square_error REAL NOT NULL,"
	            "PRIMARY KEY (station, band, quantity, lead_bucket, epoch))"))) {
		return false;
	}

	/*
	 * Rain chance is scored differently and so is stored differently
	 * (sec 12.4). A percentage forecast is not wrong when it stays dry,
	 * so what is accumulated is occurrence against probability bin --
	 * the makings of a Brier score and a reliability curve, not a mean
	 * error.
	 */
	if (!exec(QStringLiteral(
	            "CREATE TABLE IF NOT EXISTS reliability ("
	            "station TEXT NOT NULL,"
	            "band INTEGER NOT NULL,"
	            "lead_bucket INTEGER NOT NULL,"
	            "probability_bin INTEGER NOT NULL,"
	            "count INTEGER NOT NULL,"
	            "rain_count INTEGER NOT NULL,"
	            "sum_square_error REAL NOT NULL,"
	            "PRIMARY KEY (station, band, lead_bucket, probability_bin))"))) {
		return false;
	}

	/*
	 * The stations the program has heard of (sec 13). Kept in the
	 * archive rather than in the INI because it is a record of what was
	 * found, not a preference -- the same division sec 12.2 draws
	 * between measurement and settings. WHICH one is watched is the
	 * preference, and stays in the INI.
	 */
	return exec(QStringLiteral(
	        "CREATE TABLE IF NOT EXISTS station ("
	        "id TEXT PRIMARY KEY,"
	        "name TEXT,"
	        "latitude REAL,"
	        "longitude REAL,"
	        "distance_km REAL,"
	        "pinned INTEGER NOT NULL DEFAULT 0,"
	        "first_seen_utc INTEGER NOT NULL,"
	        "last_seen_utc INTEGER NOT NULL)")) &&
	       /*
	        * WHERE discovery last ran, so a later fix can be asked
	        * whether it has moved far enough to change the answer
	        * (sec 15.7.4).
	        *
	        * Beside the station list rather than in the INI, by the
	        * division the comment above draws: this is a record of what
	        * was found -- of where we were when we found it -- and not a
	        * preference. It also has to travel with the list it
	        * describes, since an origin that disagreed with the archive
	        * beside it would decline a discovery the list needed.
	        *
	        * One row, pinned to id 0 by the check, because there is
	        * exactly one last place discovery ran.
	        */
	       exec(QStringLiteral("CREATE TABLE IF NOT EXISTS discovery ("
	                           "id INTEGER PRIMARY KEY CHECK (id = 0),"
	                           "latitude REAL NOT NULL,"
	                           "longitude REAL NOT NULL,"
	                           "ran_utc INTEGER NOT NULL)")) &&

	       /*
	        * What the applet has taken from vibes.se (sec 15.12): the
	        * digest of every month file applied, so a launch fetches only
	        * months that changed rather than a station's whole decade,
	        * and a few named values -- the outage the retry policy is
	        * counting, the route that last answered -- that have to
	        * outlive a restart for the policy to mean anything. Beside the
	        * rows they describe, for the reason the discovery origin is.
	        */
	       exec(QStringLiteral("CREATE TABLE IF NOT EXISTS server_month ("
	                           "station TEXT NOT NULL,"
	                           "month INTEGER NOT NULL,"
	                           "digest BLOB NOT NULL,"
	                           "PRIMARY KEY (station, month))")) &&
	       exec(QStringLiteral("CREATE TABLE IF NOT EXISTS server_state ("
	                           "name TEXT PRIMARY KEY,"
	                           "value BLOB NOT NULL)"));
}

std::map<int, QByteArray> bbq_history::server_months(const QString &station) const {
	std::map<int, QByteArray> months;
	if (!m_open) {
		return months;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral("SELECT month, digest FROM server_month WHERE station = ?"));
	query.addBindValue(station);
	if (!query.exec()) {
		m_last_error = query.lastError().text();
		return months;
	}
	while (query.next()) {
		months[query.value(0).toInt()] = query.value(1).toByteArray();
	}
	return months;
}

bool bbq_history::set_server_month(const QString &station, int month, const QByteArray &digest) {
	if (!m_open) {
		return false;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "INSERT OR REPLACE INTO server_month (station, month, digest) VALUES (?, ?, ?)"));
	query.addBindValue(station);
	query.addBindValue(month);
	query.addBindValue(digest);
	if (!query.exec()) {
		m_last_error = query.lastError().text();
		return false;
	}
	return true;
}

QByteArray bbq_history::state_value(const QString &name) const {
	if (!m_open) {
		return QByteArray();
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral("SELECT value FROM server_state WHERE name = ?"));
	query.addBindValue(name);
	if (!query.exec() || !query.next()) {
		return QByteArray();
	}
	return query.value(0).toByteArray();
}

bool bbq_history::set_state_value(const QString &name, const QByteArray &value) {
	if (!m_open) {
		return false;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "INSERT OR REPLACE INTO server_state (name, value) VALUES (?, ?)"));
	query.addBindValue(name);
	/* A null array would go in as NULL, which the column refuses. */
	query.addBindValue(value.isNull() ? QByteArray("") : value);
	if (!query.exec()) {
		m_last_error = query.lastError().text();
		return false;
	}
	return true;
}

bool bbq_history::discovery_origin(double *latitude, double *longitude) const {
	if (!m_open || latitude == nullptr || longitude == nullptr) {
		return false;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	if (!query.exec(QStringLiteral(
	            "SELECT latitude, longitude FROM discovery WHERE id = 0")) ||
	    !query.next()) {
		return false;
	}

	*latitude = query.value(0).toDouble();
	*longitude = query.value(1).toDouble();
	return true;
}

qint64 bbq_history::discovery_ran_utc() const {
	if (!m_open) {
		return 0;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	if (!query.exec(QStringLiteral(
	            "SELECT ran_utc FROM discovery WHERE id = 0")) ||
	    !query.next()) {
		return 0;
	}

	return query.value(0).toLongLong();
}

bool bbq_history::set_discovery_origin(double latitude, double longitude,
                                       qint64 ran_utc) {
	if (!m_open) {
		return false;
	}

	QSqlQuery keep(QSqlDatabase::database(m_connection));
	keep.prepare(QStringLiteral(
	        "INSERT INTO discovery (id, latitude, longitude, ran_utc) "
	        "VALUES (0, ?, ?, ?) "
	        "ON CONFLICT(id) DO UPDATE SET "
	        "latitude = excluded.latitude, "
	        "longitude = excluded.longitude, "
	        "ran_utc = excluded.ran_utc"));
	keep.addBindValue(latitude);
	keep.addBindValue(longitude);
	keep.addBindValue(ran_utc);

	return keep.exec();
}

bool bbq_history::remember_station(const bbq_station &station) {
	if (!m_open || station.id.isEmpty()) {
		return false;
	}

	QSqlDatabase database = QSqlDatabase::database(m_connection);
	QSqlQuery keep(database);

	/*
	 * PINNED IS NOT TOUCHED, and that is the point of writing this as an
	 * upsert rather than a replace. Discovery runs again every time the
	 * coordinate moves, so a rediscovery that reset the flag would unpin
	 * whatever the user had chosen, silently, at the moment they walked
	 * somewhere. first_seen_utc is left alone for the same reason: it
	 * records when this program first heard of the station, not when it
	 * last saw it.
	 */
	keep.prepare(QStringLiteral(
	        "INSERT INTO station (id, name, latitude, longitude, distance_km, "
	        "pinned, first_seen_utc, last_seen_utc) "
	        "VALUES (?, ?, ?, ?, ?, 0, ?, ?) "
	        "ON CONFLICT (id) DO UPDATE SET "
	        "name = excluded.name, latitude = excluded.latitude, "
	        "longitude = excluded.longitude, "
	        "distance_km = excluded.distance_km, "
	        "last_seen_utc = excluded.last_seen_utc"));

	keep.addBindValue(station.id);
	keep.addBindValue(station.name);
	keep.addBindValue(station.latitude);
	keep.addBindValue(station.longitude);
	keep.addBindValue(station.distance_km);
	keep.addBindValue(station.first_seen_utc);
	keep.addBindValue(station.last_seen_utc);

	if (!keep.exec()) {
		m_last_error = keep.lastError().text();
		return false;
	}

	return true;
}

bool bbq_history::set_station_pinned(const QString &id, bool pinned) {
	if (!m_open || id.isEmpty()) {
		return false;
	}

	QSqlDatabase database = QSqlDatabase::database(m_connection);
	QSqlQuery pin(database);
	pin.prepare(QStringLiteral("UPDATE station SET pinned = ? WHERE id = ?"));
	pin.addBindValue(pinned ? 1 : 0);
	pin.addBindValue(id);

	if (!pin.exec()) {
		m_last_error = pin.lastError().text();
		return false;
	}

	return true;
}

namespace {

std::vector<bbq_station> read_stations(QSqlQuery &query) {
	std::vector<bbq_station> found;

	while (query.next()) {
		bbq_station station;
		station.id = query.value(0).toString();
		station.name = query.value(1).toString();
		station.latitude = query.value(2).toDouble();
		station.longitude = query.value(3).toDouble();
		station.distance_km = query.value(4).toDouble();
		station.pinned = query.value(5).toInt() != 0;
		station.first_seen_utc = query.value(6).toLongLong();
		station.last_seen_utc = query.value(7).toLongLong();
		found.push_back(station);
	}

	return found;
}

/* The column list, written once so the two queries cannot disagree. */
const char *const station_columns = "id, name, latitude, longitude, distance_km, pinned, first_seen_utc, last_seen_utc";

} // namespace

std::vector<bbq_station> bbq_history::stations() const {
	std::vector<bbq_station> found;

	if (!m_open) {
		return found;
	}

	QSqlDatabase database = QSqlDatabase::database(m_connection);
	QSqlQuery list(database);

	/*
	 * Pinned first, then by distance where one is known, then by name.
	 * A station discovered from somewhere else has a distance measured
	 * from there and no longer means much here, but it is still a better
	 * order than none -- and the pinned ones are what the reader is
	 * looking for.
	 */
	list.prepare(QString::fromLatin1(
	        "SELECT %1 FROM station "
	        "ORDER BY pinned DESC, "
	        "CASE WHEN distance_km >= 0 THEN distance_km ELSE 1e9 END, "
	        "name, id").arg(QString::fromLatin1(station_columns)));

	if (!list.exec()) {
		return found;
	}

	return read_stations(list);
}

QStringList bbq_history::stations_with_pending() const {
	QStringList found;

	if (!m_open) {
		return found;
	}

	QSqlDatabase database = QSqlDatabase::database(m_connection);
	QSqlQuery list(database);
	list.prepare(QStringLiteral(
	        "SELECT DISTINCT station FROM forecast_pending ORDER BY station"));

	if (!list.exec()) {
		return found;
	}

	while (list.next()) {
		found.append(list.value(0).toString());
	}

	return found;
}

std::vector<bbq_station> bbq_history::pinned_stations() const {
	std::vector<bbq_station> found;

	if (!m_open) {
		return found;
	}

	QSqlDatabase database = QSqlDatabase::database(m_connection);
	QSqlQuery list(database);
	list.prepare(QString::fromLatin1(
	        "SELECT %1 FROM station WHERE pinned != 0 ORDER BY id")
	                     .arg(QString::fromLatin1(station_columns)));

	if (!list.exec()) {
		return found;
	}

	return read_stations(list);
}

int bbq_history::record_observations(const QString &station,
                                     const bbq_series &series) {
	if (!m_open || series.is_empty()) {
		return 0;
	}

	QSqlDatabase database = QSqlDatabase::database(m_connection);
	database.transaction();

	/*
	 * The newest answer stands, but for a whole number that is the rounding
	 * of what is held: a server's month from before tenths were asked for
	 * (sec 12.13.4) says less than the day fetched since.
	 */
	QSqlQuery query(database);
	query.prepare(QStringLiteral(
	        "INSERT INTO observation "
	        "(station, valid_utc, duration_s, temperature, precip_rate, "
	        "wind_kph, provider) VALUES (?, ?, ?, ?, ?, ?, ?) "
	        "ON CONFLICT (station, valid_utc) DO UPDATE SET "
	        "duration_s = excluded.duration_s, "
	        "temperature = CASE WHEN excluded.temperature = ROUND(excluded.temperature) "
	        "AND ABS(excluded.temperature - temperature) <= 0.5 "
	        "THEN temperature ELSE excluded.temperature END, "
	        "precip_rate = excluded.precip_rate, "
	        "wind_kph = CASE WHEN excluded.wind_kph = ROUND(excluded.wind_kph) "
	        "AND ABS(excluded.wind_kph - wind_kph) <= 0.5 "
	        "THEN wind_kph ELSE excluded.wind_kph END, "
	        "provider = excluded.provider"));

	int stored = 0;
	for (const bbq_sample &sample : series.samples()) {
		query.addBindValue(station);
		query.addBindValue(sample.start_utc);
		query.addBindValue(sample.duration_s);
		query.addBindValue(sample.temperature.has_value()
		                           ? QVariant(*sample.temperature)
		                           : QVariant());
		query.addBindValue(sample.precip_rate.has_value()
		                           ? QVariant(*sample.precip_rate)
		                           : QVariant());
		query.addBindValue(sample.wind_kph.has_value()
		                           ? QVariant(*sample.wind_kph)
		                           : QVariant());
		query.addBindValue(series.provider());

		if (query.exec()) {
			++stored;
		} else {
			m_last_error = query.lastError().text();
		}
	}

	return finish(database, &m_last_error) ? stored : 0;
}

int bbq_history::record_forecast(const QString &station,
                                 const bbq_series &series, qint64 issued_utc) {
	if (!m_open || series.is_empty()) {
		return 0;
	}

	QSqlDatabase database = QSqlDatabase::database(m_connection);
	database.transaction();

	/*
	 * IGNORE, not REPLACE. The first forecast seen in a bucket is the
	 * one kept, so a bucket's verification always describes a prediction
	 * made at that lead time rather than the most recent revision of it.
	 */
	QSqlQuery query(database);
	query.prepare(QStringLiteral(
	        "INSERT OR IGNORE INTO forecast_pending "
	        "(station, band, lead_bucket, issued_utc, valid_utc, temperature, "
	        "precip_rate, precip_chance, wind_kph) "
	        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)"));

	int stored = 0;
	for (const bbq_sample &sample : series.samples()) {
		const qint64 lead = sample.start_utc - issued_utc;
		if (lead <= match_within_s) {
			/*
			 * Already happened when it was fetched, or so near that the
			 * reading which scores it may be in already: nothing to
			 * predict. The second half also keeps a forecast scored a
			 * minute early from being queued and scored again by another
			 * process's fetch in that minute (sec 12.21). It is in the
			 * queue from an earlier fetch, where the bucket has one.
			 */
			continue;
		}

		query.addBindValue(station);
		query.addBindValue(static_cast<int>(series.band()));
		query.addBindValue(static_cast<int>(bbq_lead_bucket_for(lead)));
		query.addBindValue(issued_utc);
		query.addBindValue(sample.start_utc);
		query.addBindValue(sample.temperature.has_value()
		                           ? QVariant(*sample.temperature)
		                           : QVariant());
		query.addBindValue(sample.precip_rate.has_value()
		                           ? QVariant(*sample.precip_rate)
		                           : QVariant());
		query.addBindValue(sample.precip_chance.has_value()
		                           ? QVariant(*sample.precip_chance)
		                           : QVariant());
		query.addBindValue(sample.wind_kph.has_value()
		                           ? QVariant(*sample.wind_kph)
		                           : QVariant());

		if (query.exec()) {
			stored += query.numRowsAffected() > 0 ? 1 : 0;
		} else {
			m_last_error = query.lastError().text();
		}
	}

	return finish(database, &m_last_error) ? stored : 0;
}

int bbq_history::verify(const QString &station) {
	if (!m_open) {
		return 0;
	}

	QSqlDatabase database = QSqlDatabase::database(m_connection);

	/*
	 * Every queued forecast that now has an observation near its valid
	 * time, paired with it in one statement. Doing the matching in SQL
	 * rather than in a loop of queries is what keeps this cheap as the
	 * observation table grows.
	 *
	 * NEAREST READING FIRST, since a forecast can pair with two: stations
	 * report every 264 to 300 seconds and the window is 300 wide. The
	 * first one scores it, below.
	 */
	QSqlQuery find(database);
	find.prepare(QStringLiteral(
	        "SELECT f.band, f.lead_bucket, f.valid_utc, f.temperature, "
	        "f.precip_rate, f.precip_chance, f.wind_kph, "
	        "o.temperature, o.precip_rate, o.wind_kph "
	        "FROM forecast_pending f JOIN observation o "
	        "ON o.station = f.station "
	        "AND o.valid_utc BETWEEN f.valid_utc - ? AND f.valid_utc + ? "
	        "WHERE f.station = ? "
	        "ORDER BY ABS(o.valid_utc - f.valid_utc)"));
	find.addBindValue(match_within_s);
	find.addBindValue(match_within_s);
	find.addBindValue(station);

	if (!find.exec()) {
		m_last_error = find.lastError().text();
		return 0;
	}

	struct pairing {
		int band = 0;
		int bucket = 0;
		qint64 valid_utc = 0;
		double forecast[3] = {0.0, 0.0, 0.0};
		bool have_forecast[3] = {false, false, false};
		double observed[3] = {0.0, 0.0, 0.0};
		bool have_observed[3] = {false, false, false};
		double chance = 0.0;
		bool have_chance = false;
		bool rained = false;
		bool know_rain = false;
	};

	std::vector<pairing> pairings;

	while (find.next()) {
		pairing found;
		found.band = find.value(0).toInt();
		found.bucket = find.value(1).toInt();
		found.valid_utc = find.value(2).toLongLong();

		found.have_forecast[0] = !find.value(3).isNull();
		found.forecast[0] = find.value(3).toDouble();
		found.have_forecast[1] = !find.value(4).isNull();
		found.forecast[1] = find.value(4).toDouble();
		found.have_chance = !find.value(5).isNull();
		found.chance = find.value(5).toDouble();
		found.have_forecast[2] = !find.value(6).isNull();
		found.forecast[2] = find.value(6).toDouble();

		found.have_observed[0] = !find.value(7).isNull();
		found.observed[0] = find.value(7).toDouble();
		found.have_observed[1] = !find.value(8).isNull();
		found.observed[1] = find.value(8).toDouble();
		found.have_observed[2] = !find.value(9).isNull();
		found.observed[2] = find.value(9).toDouble();

		if (found.have_observed[1]) {
			found.know_rain = true;
			found.rained = found.observed[1] > rain_occurred_mm_h;
		}

		pairings.push_back(found);
	}

	if (pairings.empty()) {
		return 0;
	}

	database.transaction();

	QSqlQuery fold(database);
	fold.prepare(QStringLiteral(
	        "INSERT INTO verification "
	        "(station, band, quantity, lead_bucket, epoch, count, sum_error, "
	        "sum_absolute_error, sum_square_error) "
	        "VALUES (?, ?, ?, ?, ?, 1, ?, ?, ?) "
	        "ON CONFLICT (station, band, quantity, lead_bucket, epoch) "
	        "DO UPDATE SET "
	        "count = count + 1, "
	        "sum_error = sum_error + excluded.sum_error, "
	        "sum_absolute_error = sum_absolute_error + excluded.sum_absolute_error, "
	        "sum_square_error = sum_square_error + excluded.sum_square_error"));

	QSqlQuery reliability(database);
	reliability.prepare(QStringLiteral(
	        "INSERT INTO reliability "
	        "(station, band, lead_bucket, probability_bin, count, rain_count, "
	        "sum_square_error) VALUES (?, ?, ?, ?, 1, ?, ?) "
	        "ON CONFLICT (station, band, lead_bucket, probability_bin) DO UPDATE SET "
	        "count = count + 1, "
	        "rain_count = rain_count + excluded.rain_count, "
	        "sum_square_error = sum_square_error + excluded.sum_square_error"));

	QSqlQuery drop(database);
	drop.prepare(QStringLiteral(
	        "DELETE FROM forecast_pending WHERE station = ? AND band = ? "
	        "AND valid_utc = ? AND lead_bucket = ?"));

	int verified = 0;

	/*
	 * Which quantities are being measured at all, decided before any of
	 * them is scored. See the note on stuck_minimum_span_s.
	 */
	bool stuck[3] = {false, false, false};

	/* What each stuck quantity is stuck AT, which decides sec 12.20.1. */
	double stuck_at[3] = {0.0, 0.0, 0.0};

	for (int q = 0; q < 3; ++q) {
		int seen = 0;
		double lowest = 0.0;
		double highest = 0.0;
		qint64 earliest = 0;
		qint64 latest = 0;

		for (const pairing &found : pairings) {
			if (!found.have_observed[q]) {
				continue;
			}

			if (seen == 0) {
				lowest = found.observed[q];
				highest = found.observed[q];
				earliest = found.valid_utc;
				latest = found.valid_utc;
			}

			lowest = std::min(lowest, found.observed[q]);
			highest = std::max(highest, found.observed[q]);
			earliest = std::min(earliest, found.valid_utc);
			latest = std::max(latest, found.valid_utc);
			++seen;
		}

		const bool enough = seen >= stuck_minimum_samples;
		const bool spans = (latest - earliest) >= stuck_minimum_span_s;
		stuck[q] = enough && spans && highest == lowest;
		stuck_at[q] = highest;

		if (stuck[q]) {
			/*
			 * Said out loud. A quantity quietly missing from the
			 * record is the shape of fault this whole section keeps
			 * finding, so refusing to score one announces itself.
			 */
			qWarning("bbq-predictor: %s at %s never changed across %lld "
			         "hours of %d observations; not scoring it",
			         quantity_name(q).toUtf8().constData(),
			         station.toUtf8().constData(),
			         static_cast<long long>((latest - earliest) / 3600),
			         seen);
		}
	}

	const bbq_grill_policy policy;

	for (const pairing &found : pairings) {
		/*
		 * TAKEN OUT OF THE QUEUE FIRST, AND SCORED ONLY BY WHOEVER DID
		 * (sec 12.21). The queue was read before this transaction, so
		 * another process on the same archive can have read it too: the
		 * tray applet beside --tui, or the phone's background fetch
		 * beside its app. Scoring first and deleting afterwards, both
		 * counted the same forecasts, for good. The delete is also this
		 * transaction's first write, so it waits for the other's and
		 * then sees what that one left.
		 */
		drop.addBindValue(station);
		drop.addBindValue(found.band);
		drop.addBindValue(found.valid_utc);
		drop.addBindValue(found.bucket);

		if (!drop.exec()) {
			m_last_error = drop.lastError().text();
			continue;
		}
		if (drop.numRowsAffected() < 1) {
			continue;
		}
		++verified;

		for (int q = 0; q < 4; ++q) {
			double error = 0.0;

			if (q == 3) {
				/*
				 * THE VERDICT, scored from both sides (sec 12.20).
				 *
				 * The three quantities above do not answer this between
				 * them: the score is a product of ramps, so a forecast
				 * half a degree out on temperature and a hair out on
				 * rain can still move a window from 0.6 to 0.2 because
				 * the rain ramp crossed. "Each ingredient is roughly
				 * right" and "the recommendation was right" are
				 * different claims.
				 *
				 * Both sides are built from the rows already paired
				 * here, so this costs no fetch and no schema. Scored
				 * only where BOTH sides have every field: a score from
				 * two out of three is not comparable with one from
				 * three, and averaging them would quietly mix two
				 * different measurements.
				 */
				bool complete = true;
				bbq_sample predicted;
				bbq_sample measured;

				for (int part = 0; part < 3; ++part) {
					if (!found.have_forecast[part] ||
					    !found.have_observed[part]) {
						complete = false;
					}
				}

				/*
				 * A DRY SPELL IS NOT A DEAD GAUGE (sec 12.20.1).
				 *
				 * The stuck guard asks whether a quantity ever moved,
				 * and for temperature or wind a flat line across hours
				 * is pathological. For rain it is the ordinary state of
				 * good weather: measured on the device, 68 observations
				 * across 23 hours all read 0.0 mm/h, which trips the
				 * guard every dry day.
				 *
				 * Vetoing the verdict on that made this quantity inert
				 * in exactly the weather somebody would light a fire
				 * in -- the common case, and the one the program is
				 * for. So a stuck rain gauge blocks the verdict only
				 * when it is stuck at something OTHER than zero: stuck
				 * at zero is indistinguishable from dry and is far more
				 * often dry, while stuck at 3 mm/h is a broken gauge
				 * whatever the sky is doing.
				 *
				 * Temperature and wind still veto outright. Neither has
				 * a value that means "nothing is happening".
				 */
				const bool rain_is_dry = stuck[1] && stuck_at[1] == 0.0;

				if (!complete || stuck[0] || stuck[2] ||
				    (stuck[1] && !rain_is_dry)) {
					continue;
				}

				predicted.temperature = found.forecast[0];
				predicted.precip_rate = found.forecast[1];
				predicted.wind_kph = found.forecast[2];

				measured.temperature = found.observed[0];
				measured.precip_rate = found.observed[1];
				measured.wind_kph = found.observed[2];

				error = bbq_grill_weather_score(predicted, policy) -
				        bbq_grill_weather_score(measured, policy);
			} else {
				/*
				 * THE SAME ALLOWANCE THE VERDICT GETS (sec 12.20.1).
				 *
				 * The argument above is about rain and not about the
				 * verdict, and it was applied in only one of the two
				 * places that needed it: a gauge stuck at zero is
				 * indistinguishable from dry and far more often dry,
				 * so refusing to score rain in dry weather made the
				 * quantity inert in the common case.
				 *
				 * The cost was visible and took days to notice. The
				 * record line reports all four quantities together, so
				 * one that never scores holds the whole line at "none
				 * yet" -- measured on a phone running for a week with
				 * 24 pairings banked and nothing to show for them.
				 *
				 * And the case being discarded is the informative one:
				 * a forecast that promised rain on a day that stayed
				 * dry is exactly the error worth recording, and it is
				 * only visible against observations that are all zero.
				 */
				const bool rain_is_dry =
				        q == 1 && stuck[1] && stuck_at[1] == 0.0;

				if (stuck[q] && !rain_is_dry) {
					continue;
				}

				if (!found.have_forecast[q] || !found.have_observed[q]) {
					continue;
				}

				error = found.forecast[q] - found.observed[q];
			}

			fold.addBindValue(station);
			fold.addBindValue(found.band);
			fold.addBindValue(quantity_name(q));
			fold.addBindValue(found.bucket);
			fold.addBindValue(bbq_scoring_epoch(quantity_name(q)));
			fold.addBindValue(error);
			fold.addBindValue(std::fabs(error));
			fold.addBindValue(error * error);

			if (!fold.exec()) {
				m_last_error = fold.lastError().text();
			}
		}

		if (found.have_chance && found.know_rain) {
			/*
			 * Deciles. The bin is the forecast probability rounded to a
			 * tenth, and what is scored against it is whether rain
			 * actually happened -- the Brier score is the mean of that
			 * squared difference.
			 */
			const double probability = found.chance / 100.0;
			const double outcome = found.rained ? 1.0 : 0.0;
			const double error = probability - outcome;

			reliability.addBindValue(station);
			reliability.addBindValue(found.band);
			reliability.addBindValue(found.bucket);
			reliability.addBindValue(static_cast<int>(probability * 10.0 + 0.5));
			reliability.addBindValue(found.rained ? 1 : 0);
			reliability.addBindValue(error * error);

			if (!reliability.exec()) {
				m_last_error = reliability.lastError().text();
			}
		}

	}

	return finish(database, &m_last_error) ? verified : 0;
}

int bbq_history::expire(const QString &station, qint64 now_utc) {
	if (!m_open) {
		return 0;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "DELETE FROM forecast_pending WHERE station = ? AND valid_utc < ?"));
	query.addBindValue(station);
	query.addBindValue(now_utc - give_up_after_s);

	if (!query.exec()) {
		m_last_error = query.lastError().text();
		return 0;
	}

	return query.numRowsAffected();
}

bool bbq_history::set_verification(const QString &station, bbq_band band,
                                   const QString &quantity,
                                   bbq_lead_bucket bucket, int count,
                                   double bias, double mean_absolute_error,
                                   double root_mean_square_error) {
	if (!m_open || count <= 0) {
		return false;
	}

	/*
	 * Stored as the sums the table actually holds, so a seeded row is
	 * indistinguishable from an accumulated one and verify() can keep
	 * adding to it afterwards.
	 */
	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "INSERT OR REPLACE INTO verification "
	        "(station, band, quantity, lead_bucket, epoch, count, sum_error, "
	        "sum_absolute_error, sum_square_error) "
	        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)"));
	query.addBindValue(station);
	query.addBindValue(static_cast<int>(band));
	query.addBindValue(quantity);
	query.addBindValue(static_cast<int>(bucket));
	query.addBindValue(bbq_scoring_epoch(quantity));
	query.addBindValue(count);
	query.addBindValue(bias * count);
	query.addBindValue(mean_absolute_error * count);
	query.addBindValue(root_mean_square_error * root_mean_square_error * count);

	if (!query.exec()) {
		m_last_error = query.lastError().text();
		return false;
	}

	return true;
}

bool bbq_history::set_reliability(const QString &station, bbq_band band,
                                  bbq_lead_bucket bucket, int probability_bin,
                                  int count, int rain_count,
                                  double sum_square_error) {
	if (!m_open || count <= 0) {
		return false;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "INSERT OR REPLACE INTO reliability "
	        "(station, band, lead_bucket, probability_bin, count, rain_count, "
	        "sum_square_error) VALUES (?, ?, ?, ?, ?, ?, ?)"));
	query.addBindValue(station);
	query.addBindValue(static_cast<int>(band));
	query.addBindValue(static_cast<int>(bucket));
	query.addBindValue(probability_bin);
	query.addBindValue(count);
	query.addBindValue(rain_count);
	query.addBindValue(sum_square_error);

	if (!query.exec()) {
		m_last_error = query.lastError().text();
		return false;
	}

	return true;
}

bbq_brier bbq_history::brier(const QString &station, bbq_band band,
                             bbq_lead_bucket bucket) const {
	bbq_brier result;

	if (!m_open) {
		return result;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "SELECT SUM(count), SUM(rain_count), SUM(sum_square_error) "
	        "FROM reliability WHERE station = ? AND band = ? AND lead_bucket = ?"));
	query.addBindValue(station);
	query.addBindValue(static_cast<int>(band));
	query.addBindValue(static_cast<int>(bucket));

	if (!query.exec() || !query.next() || query.value(0).isNull()) {
		return result;
	}

	result.count = query.value(0).toInt();
	if (result.count <= 0) {
		result.count = 0;
		return result;
	}

	const double n = result.count;
	const double rained = query.value(1).toDouble();

	result.score = query.value(2).toDouble() / n;
	result.base_rate = rained / n;

	/*
	 * The score of ignoring the weather entirely and always predicting
	 * the observed base rate. It is what "good" has to be measured
	 * against: a Brier of 0.1 is excellent in a dry climate and poor in
	 * a changeable one, and only the comparison says which this is.
	 */
	result.baseline = result.base_rate * (1.0 - result.base_rate);

	return result;
}

std::vector<bbq_reliability_bin> bbq_history::reliability(
        const QString &station, bbq_band band, bbq_lead_bucket bucket) const {
	std::vector<bbq_reliability_bin> bins;

	if (!m_open) {
		return bins;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "SELECT probability_bin, count, rain_count FROM reliability "
	        "WHERE station = ? AND band = ? AND lead_bucket = ? "
	        "ORDER BY probability_bin"));
	query.addBindValue(station);
	query.addBindValue(static_cast<int>(band));
	query.addBindValue(static_cast<int>(bucket));

	if (!query.exec()) {
		m_last_error = query.lastError().text();
		return bins;
	}

	while (query.next()) {
		bbq_reliability_bin bin;
		bin.probability_bin = query.value(0).toInt();
		bin.count = query.value(1).toInt();
		bin.rain_count = query.value(2).toInt();
		bins.push_back(bin);
	}

	return bins;
}

bbq_verification bbq_history::verification(const QString &station,
                                           bbq_band band,
                                           const QString &quantity,
                                           bbq_lead_bucket bucket) const {
	bbq_verification result;

	if (!m_open) {
		return result;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "SELECT count, sum_error, sum_absolute_error, sum_square_error "
	        "FROM verification WHERE station = ? AND band = ? AND quantity = ? "
	        "AND lead_bucket = ? AND epoch = ?"));
	query.addBindValue(station);
	query.addBindValue(static_cast<int>(band));
	query.addBindValue(quantity);
	query.addBindValue(static_cast<int>(bucket));
	query.addBindValue(bbq_scoring_epoch(quantity));

	if (!query.exec() || !query.next()) {
		return result;
	}

	result.count = query.value(0).toInt();
	if (result.count <= 0) {
		result.count = 0;
		return result;
	}

	const double n = result.count;
	result.bias = query.value(1).toDouble() / n;
	result.mean_absolute_error = query.value(2).toDouble() / n;
	result.root_mean_square_error = std::sqrt(query.value(3).toDouble() / n);

	return result;
}

bbq_series bbq_history::observations(const QString &station, qint64 from,
                                     qint64 to) const {
	bbq_series series(bbq_band::observed, QStringLiteral("history"));

	if (!m_open) {
		return series;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "SELECT valid_utc, duration_s, temperature, precip_rate, wind_kph "
	        "FROM observation WHERE station = ? AND valid_utc >= ? "
	        "AND valid_utc < ? ORDER BY valid_utc"));
	query.addBindValue(station);
	query.addBindValue(from);
	query.addBindValue(to);

	if (!query.exec()) {
		m_last_error = query.lastError().text();
		return series;
	}

	std::vector<bbq_sample> samples;
	while (query.next()) {
		bbq_sample sample;
		sample.start_utc = query.value(0).toLongLong();
		sample.duration_s = query.value(1).toInt();

		if (!query.value(2).isNull()) {
			sample.temperature = query.value(2).toDouble();
		}
		if (!query.value(3).isNull()) {
			sample.precip_rate = query.value(3).toDouble();
		}
		if (!query.value(4).isNull()) {
			sample.wind_kph = query.value(4).toDouble();
		}

		samples.push_back(sample);
	}

	series.set_samples(std::move(samples));
	return series;
}

std::vector<bbq_history::observation_row>
bbq_history::observation_rows(const QString &station, qint64 from, qint64 to) const {
	std::vector<observation_row> rows;
	if (!m_open) {
		return rows;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "SELECT valid_utc, duration_s, temperature, precip_rate, wind_kph, "
	        "provider FROM observation WHERE station = ? AND valid_utc >= ? "
	        "AND valid_utc < ? ORDER BY valid_utc"));
	query.addBindValue(station);
	query.addBindValue(from);
	query.addBindValue(to);

	if (!query.exec()) {
		m_last_error = query.lastError().text();
		return rows;
	}

	while (query.next()) {
		observation_row row;
		row.sample.start_utc = query.value(0).toLongLong();
		row.sample.duration_s = query.value(1).toInt();
		if (!query.value(2).isNull()) {
			row.sample.temperature = query.value(2).toDouble();
		}
		if (!query.value(3).isNull()) {
			row.sample.precip_rate = query.value(3).toDouble();
		}
		if (!query.value(4).isNull()) {
			row.sample.wind_kph = query.value(4).toDouble();
		}
		row.provider = query.value(5).toString();
		rows.push_back(std::move(row));
	}
	return rows;
}

std::vector<bbq_history::observation_month>
bbq_history::observation_months(const QString &station) const {
	std::vector<observation_month> months;
	if (!m_open) {
		return months;
	}

	/*
	 * Grouped by UTC month in SQL, so the whole archive is summarised
	 * without a row leaving the database. The totals cost half as much
	 * again as the times alone, which could not see a day fetched again in
	 * tenths (sec 15.12.4).
	 */
	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "SELECT strftime('%s', valid_utc, 'unixepoch', 'start of month'), "
	        "COUNT(*), MIN(valid_utc), MAX(valid_utc), TOTAL(temperature), "
	        "TOTAL(precip_rate), TOTAL(wind_kph), TOTAL(duration_s) FROM observation "
	        "WHERE station = ? GROUP BY 1 ORDER BY 1"));
	query.addBindValue(station);

	if (!query.exec()) {
		m_last_error = query.lastError().text();
		return months;
	}

	while (query.next()) {
		observation_month month;
		month.begin_utc = query.value(0).toLongLong();
		month.rows = query.value(1).toInt();
		month.first_utc = query.value(2).toLongLong();
		month.last_utc = query.value(3).toLongLong();
		for (int column = 4; column < 8; ++column) {
			month.totals += QByteArray::number(query.value(column).toDouble(), 'g', 12) + '/';
		}
		months.push_back(month);
	}
	return months;
}

qint64 bbq_history::earliest_observation(const QString &station) const {
	if (!m_open) {
		return 0;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "SELECT MIN(valid_utc) FROM observation WHERE station = ?"));
	query.addBindValue(station);

	if (!query.exec() || !query.next() || query.value(0).isNull()) {
		return 0;
	}

	return query.value(0).toLongLong();
}

qint64 bbq_history::newest_observation(const QString &station, qint64 from,
                                       qint64 to) const {
	if (!m_open) {
		return 0;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "SELECT MAX(valid_utc) FROM observation "
	        "WHERE station = ? AND valid_utc >= ? AND valid_utc < ?"));
	query.addBindValue(station);
	query.addBindValue(from);
	query.addBindValue(to);

	if (!query.exec() || !query.next() || query.value(0).isNull()) {
		return 0;
	}

	return query.value(0).toLongLong();
}

bool bbq_history::is_in_whole_degrees(const QString &station, qint64 from, qint64 to) const {
	if (!m_open) {
		return false;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "SELECT COUNT(temperature), "
	        "SUM(ABS(temperature - ROUND(temperature)) > 0.001) FROM observation "
	        "WHERE station = ? AND valid_utc >= ? AND valid_utc < ?"));
	query.addBindValue(station);
	query.addBindValue(from);
	query.addBindValue(to);
	/* A few whole readings in a row are only weather. */
	return query.exec() && query.next() && query.value(0).toInt() >= 48 &&
	       query.value(1).toInt() == 0;
}

int bbq_history::whole_degree_observations(const QString &station) const {
	if (!m_open) {
		return 0;
	}

	/*
	 * Compared against its own truncation rather than tested with a
	 * modulo, because the column is REAL and a modulo on a floating
	 * value is a different question with a different answer at the
	 * edges.
	 */
	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "SELECT COUNT(*) FROM observation WHERE station = ? "
	        "AND temperature IS NOT NULL "
	        "AND temperature = CAST(temperature AS INTEGER)"));
	query.addBindValue(station);

	if (!query.exec() || !query.next()) {
		m_last_error = query.lastError().text();
		return 0;
	}

	return query.value(0).toInt();
}

int bbq_history::verified_count(const QString &station) const {
	if (!m_open) {
		return 0;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "SELECT SUM(count) FROM verification WHERE station = ?"));
	query.addBindValue(station);

	if (!query.exec() || !query.next() || query.value(0).isNull()) {
		return 0;
	}

	return query.value(0).toInt();
}

int bbq_history::observation_count(const QString &station) const {
	if (!m_open) {
		return 0;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "SELECT COUNT(*) FROM observation WHERE station = ?"));
	query.addBindValue(station);

	if (!query.exec() || !query.next()) {
		return 0;
	}

	return query.value(0).toInt();
}

int bbq_history::pending_count(const QString &station) const {
	if (!m_open) {
		return 0;
	}

	QSqlQuery query(QSqlDatabase::database(m_connection));
	query.prepare(QStringLiteral(
	        "SELECT COUNT(*) FROM forecast_pending WHERE station = ?"));
	query.addBindValue(station);

	if (!query.exec() || !query.next()) {
		return 0;
	}

	return query.value(0).toInt();
}

int bbq_history::pending_count(const QString &station, bbq_band band) const {
	if (!m_open) {
		return 0;
	}

	QSqlDatabase database = QSqlDatabase::database(m_connection);
	QSqlQuery count(database);
	count.prepare(QStringLiteral("SELECT count(*) FROM forecast_pending "
	                             "WHERE station = ? AND band = ?"));
	count.addBindValue(station);
	count.addBindValue(static_cast<int>(band));

	if (!count.exec() || !count.next()) {
		return 0;
	}

	return count.value(0).toInt();
}
