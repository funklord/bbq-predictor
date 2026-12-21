#include "bbq_version.h"

#include <QApplication>
#include <memory>
#include <QCoreApplication>
#include <cstdio>
#ifdef Q_OS_ANDROID
#include <QtCore/private/qjnihelpers_p.h>
#include <unistd.h>
#endif
#include <QPixmap>
#include <QTimer>
#include <QStringList>
#include <QFileInfo>
#include <QTextStream>
#ifdef Q_OS_ANDROID
#include <QJniObject>
#endif

#include "cli/options.h"
#include "qtkit/qtkit_back_key.h"
#include "qtkit/qtkit_finger.h"
#include "qtkit/qtkit_font.h"
#include "qtkit/qtkit_list.h"
#include "qtkit/qtkit_plain.h"
#include "qtkit/qtkit_single_instance.h"
#include "qtkit/qtkit_stop_signals.h"
#include "qtkit/qtkit_style.h"
#include "qtkit/qtkit_surface_guard.h"
#include "qtkit/qtkit_text_size.h"
#include "ui/accessibility.h"
#ifdef BBQ_PORTAL
#include "ui/desktop_portal.h"
#endif
#include "ui/main_window.h"
#include "ui/tray_icon.h"
#include "ui/widget_picture.h"
#ifdef BBQ_TUI
#include "tui/terminal.h"
#endif
#include "graph/forecast_graph.h"
#include "graph/interpolate.h"
#include "graph/sweep.h"
#include "model/band_file.h"
#include "ui/layout.h"
#include "wu/feed.h"
#include "wu/fetch_once.h"
#include <QFile>
#include <QStandardPaths>

#include "net/probe.h"
#include "net/tls_backend.h"
#include "model/settings.h"
#include "store/history.h"

/*
 * bbq-predictor -- a Qt Widgets weather applet for the tray and a window.
 *
 * The high-resolution temperature and rain graphs are the point of the
 * program; everything here is the shell around them. See project.md.
 *
 * Nothing is fetched yet. This binary comes up, shows an empty graph that
 * says it is empty, and sits in the tray.
 */

#ifndef BBQ_VERSION_STRING
/*
 * Defined by bbq-predictor.pro from the VERSION file. The fallback keeps a
 * bare compile working while making it obvious the build did not go
 * through `make`, rather than quietly claiming a version it does not know.
 */
#define BBQ_VERSION_STRING "unknown"
#endif

namespace {

void print_usage(QTextStream &out) {
	out << "usage: bbq-predictor [--version] [--help]\n";
	out << "       bbq-predictor --fetch-once [--station ID]";
	out << " [--geocode LAT,LON]\n";
	out << "\n";
	out << "A weather applet for the system tray and a window.\n";
	out << "\n";
	out << "  --version      print the version and exit\n";
	out << "  --help         print this and exit\n";
	out << "  --in-tray      start in the tray with no window, as a login does\n";
	out << "  --tui          the same window in this terminal; the graph is a\n";
	out << "                 picture where the terminal shows them and drawn\n";
	out << "                 in characters elsewhere. --tui text or pixels\n";
	out << "                 chooses.\n";
	out << "  --fetch-once   fetch every band once, report what arrived,\n";
	out << "                 and exit. A diagnostic, not a feature.\n";
	out << "  --station ID   the watched weather station, e.g. ISTOCK822\n";
	out << "  --geocode      LAT,LON for the forecast bands; derived from\n";
	out << "                 the station when omitted\n";
	out << "  --interp M     step|linear|monotone|akima|makima|natural|\n";
	out << "                 catmull\n";
	out << "  --layout L     auto|desktop|mobile, for --shot\n";
	out << "  --cursor N     park the readout on column N, for --shot\n";
	out << "  --tray-icon F  also save the tray icon, for --shot\n";
	out << "  --shot FILE    fetch, render the window to a PNG, and exit.\n";
	out << "                 A diagnostic: looking at the picture is how\n";
	out << "                 layout defects actually get found.\n";
	out << "  --sweep        fetch once, replay a pinch about now through\n";
	out << "                 the graph, and report what jittered. With\n";
	out << "                 --save-bands FILE the fetch is kept; with\n";
	out << "                 --load-bands FILE it is replayed instead.\n";
	out << "\n";
	out << "See bbq-predictor(1) for the diagnostics this omits.\n";
}

/* The curve --interp names, or the one given when it names none. */
bbq_interpolation interpolation_named(const QString &name, bbq_interpolation otherwise) {
	if (name == QStringLiteral("step")) {
		return bbq_interpolation::step;
	} else if (name == QStringLiteral("linear")) {
		return bbq_interpolation::linear;
	} else if (name == QStringLiteral("akima")) {
		return bbq_interpolation::akima;
	} else if (name == QStringLiteral("makima")) {
		return bbq_interpolation::makima;
	} else if (name == QStringLiteral("natural")) {
		return bbq_interpolation::natural;
	} else if (name == QStringLiteral("catmull")) {
		return bbq_interpolation::catmull;
	} else if (name == QStringLiteral("monotone")) {
		return bbq_interpolation::monotone;
	}
	return otherwise;
}

/*
 * THE PINCH, REPLAYED (project.md sec 3.18.6).
 *
 * Fetches once, or loads a saved fetch, and runs bbq_sweep() over it at
 * the window's defaults unless --interp, --smooth or --size say
 * otherwise; --size's width is the plot's width in columns. Exits with
 * the fetch's own status, so a sweep over a failed fetch does not look
 * like a clean one.
 */
int run_sweep(const QStringList &arguments) {
	QTextStream out(stdout);
	QTextStream error(stderr);

	const bbq_interpolation method = interpolation_named(
	        bbq_option_value(arguments, QStringLiteral("--interp")), bbq_default_interpolation);
	const QString smooth = bbq_option_value(arguments, QStringLiteral("--smooth"));
	const int smoothing_s = smooth.isEmpty() ? bbq_default_smoothing_s : smooth.toInt();
	int width = 800;
	const QStringList size =
	        bbq_option_value(arguments, QStringLiteral("--size")).split(QLatin1Char('x'));
	if (size.size() == 2 && size.at(0).toInt() > 0) {
		width = size.at(0).toInt();
	}

	const auto sweep = [&](const bbq_composite &composite, qint64 about) {
		out << bbq_sweep_report(bbq_sweep(composite, about, width, method, smoothing_s),
		                        about);
		out.flush();
	};

	const QString load = bbq_option_value(arguments, QStringLiteral("--load-bands"));
	if (!load.isEmpty()) {
		bbq_composite composite;
		qint64 about = 0;
		QString why;
		if (!bbq_read_band_file(load, &composite, &about, &why)) {
			error << "bbq-predictor: " << load << ": " << why << "\n";
			return 2;
		}
		sweep(composite, about);
		return 0;
	}

	const QString save = bbq_option_value(arguments, QStringLiteral("--save-bands"));
	bbq_fetch_options options;
	options.history_path = bbq_option_value(arguments, QStringLiteral("--history-path"));
	options.after_round = [&](const bbq_composite &composite, const bbq_history &) {
		const qint64 about = QDateTime::currentSecsSinceEpoch();
		if (!save.isEmpty()) {
			QString why;
			if (!bbq_write_band_file(save, composite, about, &why)) {
				error << "bbq-predictor: " << save << ": " << why << "\n";
				return 2;
			}
		}
		sweep(composite, about);
		return 0;
	};
	return bbq_wu_fetch_once(bbq_option_value(arguments, QStringLiteral("--station")),
	                         bbq_option_value(arguments, QStringLiteral("--geocode")), 30,
	                         options);
}

} // namespace

/*
 * THE ANDROID SERVICE ENTRY, WHICH RUNS BEFORE ANY QApplication EXISTS
 * (project.md sec 17).
 *
 * A background fetch has no screen and must not build one. QApplication
 * wants a platform plugin and a display connection; a service has
 * neither, and asking for them is how a service that should have
 * fetched quietly instead fails to start at all.
 *
 * So the flag is read from argv directly, before anything is
 * constructed. It cannot use bbq_option_value(), which wants the
 * QStringList that only exists once an application object does -- and
 * constructing one is the very thing being decided.
 */
bool has_flag(int argc, char *argv[], const char *name) {
	for (int i = 1; i < argc; ++i) {
		if (qstrcmp(argv[i], name) == 0) {
			return true;
		}
	}

	return false;
}

bool wants_service(int argc, char *argv[]) {
	return has_flag(argc, argv, "--android-service");
}

/*
 * The runs that draw nothing, read from raw argv because the answer
 * decides which application object gets built (sec 16.70.1).
 *
 * Every one of these reports and exits. They ran under a QApplication
 * before, so each of them aborted on a machine with no display -- and
 * `--probe` is the one somebody reaches for over ssh precisely when
 * nothing else works, while its manual page promised it "works
 * headless".
 *
 * `--history-path` is not in this list and must not be: it is a value
 * for the others, and a `--shot` aimed at a scratch archive still
 * draws. The test is exact, so it cannot match it by prefix either.
 */
bool wants_headless(int argc, char *argv[]) {
	static const char *const quiet[] = {
		"--probe",
		"--fetch-once",
		"--sweep",
		"--seed-verification",
		"--search",
		"--discover",
		"--stations",
		"--history",
	};

	for (const char *name : quiet) {
		if (has_flag(argc, argv, name)) {
			return true;
		}
	}

	return false;
}

/* How long a login may take to bring its panel up (sec 4.6). */
const int tray_wait_s = 60;

/*
 * THE BANDS THAT CARRY A SCORE (project.md sec 16.96).
 *
 * One list, because there were two: the report read four bands and the
 * seeding diagnostic wrote the same four, in separate arrays that had to
 * be kept in step by somebody noticing. A band added to one and not the
 * other is invisible -- seeding would write a score the report never
 * shows, or the report would look for one seeding never wrote, and
 * either reads as "no data yet".
 *
 * `corrected` is in it now and was in neither. The archive has been
 * scoring that band all along -- it is this program's own opinion about
 * somebody else's forecast (sec 12.5), so whether it beats what it
 * corrects is the one question it exists to answer -- and the diagnostic
 * could not show it. On the live archive it is dramatically better on
 * wind and slightly worse on temperature, which is sec 16.96's finding
 * and was reachable only by querying the database by hand.
 *
 * Not `observed` or `current`: those are measurements rather than
 * predictions, and scoring a measurement against itself is not a
 * question.
 */
/*
 * THE QUANTITIES THAT CARRY A SCORE (project.md sec 16.103).
 *
 * One list, for the reason bbq_scored_bands is one: the report walked
 * three and the seeding diagnostic wrote the same three, in separate
 * places, and `grill` was added to the store by sec 12.20 without
 * reaching either.
 *
 * So the archive has been scoring the verdict since 2026-09-04 -- the
 * thing this program exists to answer, and what main_window calls "the
 * first thing a reader actually wants" -- and the diagnostic for
 * reading the archive showed the three ingredients and not the answer.
 *
 * The scale is here because the seeding needs it and the report does
 * not: a degree, a tenth of a millimetre an hour, a few km/h and a
 * fraction of a verdict are different sizes, and a fixture that used
 * one number for all four would not look like anything the store
 * holds.
 */
struct bbq_scored_quantity {
	const char *name;
	double scale;
	double spread;
};

static const bbq_scored_quantity bbq_scored_quantities[] = {
	{"grill", 0.05, 0.02},
	{"temperature", 1.0, 0.5},
	{"precip_rate", 0.1, 0.05},
	{"wind_kph", 2.0, 1.0},
};

/*
 * THE LEAD BUCKETS A SCORE IS STRATIFIED BY (project.md sec 16.104).
 *
 * The third dimension of the same loop, and the third list that was
 * written out twice -- once for the report and once for the seeding
 * diagnostic. Sec 16.96 unified the bands after one had gone missing
 * from both and sec 16.103 the quantities after a fourth had; this one
 * had not drifted yet, and is here so it cannot.
 *
 * Every value of the enum, in order, which
 * a_bucket_added_to_the_enum_reaches_the_report holds it to: an eye
 * over two lists is what let the other two dimensions go wrong.
 */
static const bbq_lead_bucket bbq_scored_buckets[] = {
	bbq_lead_bucket::hour,
	bbq_lead_bucket::three_hours,
	bbq_lead_bucket::six_hours,
	bbq_lead_bucket::twelve_hours,
	bbq_lead_bucket::day,
	bbq_lead_bucket::two_days,
	bbq_lead_bucket::four_days,
	bbq_lead_bucket::week,
	bbq_lead_bucket::beyond,
};

static const bbq_band bbq_scored_bands[] = {
	bbq_band::nowcast_fine,
	bbq_band::nowcast,
	bbq_band::hourly,
	bbq_band::extended,
	bbq_band::regional,
	bbq_band::corrected,
};

int main(int argc, char *argv[]) {
	if (wants_service(argc, argv)) {
		/*
		 * No window, and on Android still a QApplication: the fetch
		 * needs the event loop, the network and the store, and the
		 * home-screen widget's picture is the graph drawn by the
		 * graph's own widget (sec 17.7). Off Android nothing draws one,
		 * and a QApplication would abort on a machine with no display.
		 */
#ifdef Q_OS_ANDROID
		/*
		 * LET QT'S SERVICE LOADER GO BEFORE ANYTHING ELSE (sec 17.7).
		 *
		 * QtServiceBase.onCreate holds the Android main thread in
		 * waitForServiceSetup() until somebody installs a bind
		 * listener, which only QAndroidService does, from its event
		 * loop. Under the QCoreApplication this was, the fetch ran and
		 * main() returned, and Qt's teardown then queued stopSelf onto
		 * the main thread that was still waiting: both threads parked
		 * and Android called it an ANR. Read from the ANR's own stack
		 * on the API 33 emulator, 2026-11-02, where sec 17.4 had
		 * concluded main() was never reached.
		 *
		 * And it must happen before the application is built, not in
		 * its loop: a QApplication registers its clipboard on that same
		 * main thread and waits for it, which hung the next attempt.
		 * Taking the lock and handing over the listener at once
		 * releases the loader immediately. The service binds nothing,
		 * so the listener has nothing to return.
		 */
		struct no_binding : QtAndroidPrivate::OnBindListener {
			jobject onBind(jobject) override { return nullptr; }
		};
		static no_binding listener;
		QtAndroidPrivate::acuqireServiceSetup(0);
		QtAndroidPrivate::setOnBindListener(&listener);

		/*
		 * AND NO exit() WHEN THIS RETURNS (sec 17.9). Qt's thread calls
		 * it once main() is done, unless told not to as Qt's embedded
		 * loader tells it, and exit() runs the static destructors under
		 * ART's live threads: on Android 17 the JIT's then died of a
		 * SIGSEGV. The job kills the process instead, once it is done.
		 */
		qputenv("QT_ANDROID_NO_EXIT_CALL", "1");

		QApplication service(argc, argv);
#else
		QCoreApplication service(argc, argv);
#endif
		QCoreApplication::setApplicationName(QStringLiteral("bbq-predictor"));
		QCoreApplication::setApplicationVersion(
		        QStringLiteral(BBQ_VERSION_STRING));

		bbq_ensure_tls_backend();

#ifdef Q_OS_ANDROID
		/*
		 * The fetch's report, where somebody can read it.
		 *
		 * fetch-once says what failed on stdout and stderr, which an
		 * Android app writes to nowhere, so the service's only words
		 * were "returned 1" (sec 17.7). One file, truncated by every
		 * run so it holds the last fetch and cannot grow, and one
		 * descriptor for both streams so neither overwrites the other:
		 *
		 *   adb shell run-as se.vibes.bbq_predictor cat files/fetch.log
		 */
		const QString report =
		        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
		        QStringLiteral("/fetch.log");
		if (std::freopen(QFile::encodeName(report).constData(), "w", stdout) != nullptr) {
			dup2(fileno(stdout), fileno(stderr));
		}
#endif

		/*
		 * Fetched from inside the event loop, the shape every other
		 * run here has. It was also how sec 17.2 tried to release the
		 * loader, which never waited on exec() alone; the release
		 * above is what does that now.
		 *
		 * The station is the one the applet is watching. A service that
		 * took its own would be a second setting to keep in step, and
		 * the first time they disagreed the archive would gain a
		 * station nobody had chosen.
		 */
		int outcome = 0;
		QTimer::singleShot(0, &service, [&outcome]() {
			const QString watched = bbq_settings::station();

			/*
			 * qWarning as well as the report, since logcat is where
			 * somebody looks first (sec 17.4).
			 */
			qWarning("bbq-predictor: service fetching for station '%s'",
			         watched.toUtf8().constData());

			bbq_fetch_options options;
			options.use_server = true;

			/*
			 * The widget follows the fetch, which is what the service
			 * is for: the archive alone changes nothing on a home
			 * screen. Drawn whatever the round's verdict, as the window
			 * does, since a partial round still moves the picture.
			 */
			options.after_round = [&watched](const bbq_composite &composite,
			                                 const bbq_history &history) {
				bbq_write_widget_picture_from(composite, history, watched);
				return 0;
			};

			/*
			 * THIRTY SECONDS, as the command line has. Sec 17.4 cut it
			 * to ten as an experiment against an ANR whose cause was
			 * the held loader, not the fetch; with onCreate returning
			 * at once a foreground service is not timed while it works.
			 */
			outcome = bbq_wu_fetch_once(watched,
			                            bbq_settings::geocode_override(), 30,
			                            options);

			qWarning("bbq-predictor: service fetch returned %d", outcome);
			std::fflush(stdout);

			/*
			 * Before quitting, while Qt can still reach Java: the job
			 * waits for this, and holds its process until it comes.
			 */
			bbq_background_fetch_done();
			QCoreApplication::quit();
		});

		service.exec();
		return outcome;
	}

	/*
	 * ANSWERED FROM RAW ARGV, ABOVE THE APPLICATION OBJECT (sec 16.70).
	 *
	 * These two sat below `QApplication app(...)`, under a comment
	 * saying they were "answered before anything is constructed, so
	 * both work without a display -- which is what makes them usable
	 * from a build chroot or a CI job that has no X or Wayland
	 * session."
	 *
	 * The premise was about WIDGETS and the fault is the APPLICATION
	 * object. Constructing a QApplication loads a platform plugin, and
	 * where none can be loaded it does not fail, it ABORTS -- so
	 * --version and --help died with SIGABRT on exactly the machine the
	 * comment named. The first CI run this project ever had found it in
	 * seventy seconds, which is the argument for having one.
	 *
	 * Nothing here needs Qt beyond a QTextStream, which needs no
	 * application at all.
	 */
	if (has_flag(argc, argv, "--version")) {
		QTextStream version(stdout);
		version << "bbq-predictor " << BBQ_VERSION_STRING << "\n";

		/*
		 * ATTRIBUTION, not a licence (sec 8.2).
		 *
		 * Naming the holder is a statement of fact: authorship vests
		 * automatically, saying who wrote something grants nothing, and
		 * this creates no obligation to add a LICENSE. Sec 8 records
		 * that this project deliberately has none, and that stays true
		 * with this line here.
		 *
		 * One of the two surfaces a person actually looks at for it,
		 * the other being the README. Deliberately NOT a per-file
		 * banner.
		 */
		version << "Copyright (C) 2026 Nabeel Sowan <nabeel@vibes.se>\n";
		return 0;
	}

	if (has_flag(argc, argv, "--help")) {
		QTextStream usage(stdout);
		print_usage(usage);
		return 0;
	}

	/*
	 * PUBLISHING MOVED TO ITS OWN PROGRAM (sec 15.13), AND SAYS SO.
	 *
	 * This program ignores what it does not recognise, so without this a
	 * command line written for the old --publish ran the fetch and
	 * silently stopped publishing -- and with nothing else on it, opened
	 * the window, which is how the gap was found. Refused by name, before
	 * any application object, so a cron line fails loudly where it is.
	 */
	static const char *const moved[] = {
		"--publish",
		"--signing-key",
		"--generate-signing-key",
	};

	for (const char *name : moved) {
		if (has_flag(argc, argv, name)) {
			QTextStream error(stderr);
			error << "bbq-predictor: " << name << " has moved to "
			         "bbq-predictor-publish(1)\n";
			return 2;
		}
	}

	/*
	 * WHICH APPLICATION OBJECT, DECIDED FROM ARGV (sec 16.70.1).
	 *
	 * A QApplication loads a platform plugin, and where none can be
	 * loaded it does not fail, it ABORTS -- so building one
	 * unconditionally made every diagnostic in this file require a
	 * display it has no use for. The Android service entry above
	 * already decides this way and for the same reason; this is that
	 * decision applied to the rest.
	 */
	const bool draws = !wants_headless(argc, argv);

	/*
	 * IN A TERMINAL (sec 4.4): the same window through qtty, which has to
	 * choose the platform before the application object is built.
	 */
	const bool in_terminal = draws && has_flag(argc, argv, "--tui");
	if (in_terminal) {
#ifdef BBQ_TUI
		if (!bbq_tui_has_terminal()) {
			QTextStream error(stderr);
			error << "bbq-predictor: --tui needs a terminal on its input "
			         "and output\n";
			return 2;
		}
		bbq_tui_prepare();
#else
		QTextStream error(stderr);
		error << "bbq-predictor: this build has no terminal view (it was "
		         "built with TUI=no)\n";
		return 2;
#endif
	}

	std::unique_ptr<QCoreApplication> app;
	if (draws) {
		app = std::make_unique<QApplication>(argc, argv);
	} else {
		app = std::make_unique<QCoreApplication>(argc, argv);
	}

	QCoreApplication::setApplicationName(QStringLiteral("bbq-predictor"));

	/*
	 * The desktop entry's id, so a Wayland compositor and a taskbar
	 * match the window to packaging/se.vibes.bbq-predictor.desktop and
	 * its icon; StartupWMClass there does the same on X11.
	 */
	if (draws) {
		QGuiApplication::setDesktopFileName(QStringLiteral("se.vibes.bbq-predictor"));
	}

	/*
	 * Before the window, which reads its margins as it is made. Not in a
	 * terminal, where four pixels are four cells (sec 10.9).
	 */
	if (draws && !in_terminal) {
		QApplication &shown = *static_cast<QApplication *>(app.get());
		qtkit_style::install(shown);
		/* The lists in the dialogs; the controls ask by name (sec 10.8). */
		qtkit_scroll_lists_by_finger(shown);
		/* TDE's own font: Qt's guess there is a size larger than every
		 * program beside it, and the graph's labels are sized from it. */
		qtkit_follow_desktop_font();
		/* A phone's "Font size", which Qt does not follow (sec 11.21). */
		qtkit_follow_text_size(shown);
	}

	/*
	 * Before anything reaches the network, including the diagnostics
	 * below -- on Android the TLS backend does not load itself, and
	 * every provider here is HTTPS (sec 11.6).
	 */
	bbq_ensure_tls_backend();
	QCoreApplication::setApplicationVersion(QStringLiteral(BBQ_VERSION_STRING));

	QTextStream out(stdout);
	const QStringList arguments = QCoreApplication::arguments();

	/*
	 * Answered before any widget is built, so it runs headless -- in a
	 * build chroot, over ssh, or anywhere without a display. Bounded by
	 * its own timeout rather than by whatever invokes it.
	 */
	/*
	 * What can this machine actually reach, and what did its TLS resolve
	 * to (sec 11.6). Runs under a QCoreApplication, so it works
	 * anywhere -- including over ssh with no display, and on a phone,
	 * where it is the only way to get the answer off the device.
	 *
	 * It said "before any widget exists" until sec 16.70.1, which was
	 * true and was not the reason: a QApplication was built above it
	 * either way, and building one without a platform plugin aborts.
	 */
	/*
	 * A marker file asks for the same thing, because on Android there is
	 * no command line to ask on.
	 *
	 * Qt's launcher does take arguments, but only ones baked into the
	 * manifest at build time; an intent extra does not reach argv. So a
	 * device diagnostic would otherwise need its own build, which is
	 * exactly the loop this probe exists to break. Dropping a file into
	 * the data directory needs no rebuild and works over adb:
	 *
	 *   adb shell run-as <package> touch files/run-probe
	 *
	 * Removed as it is read, so a diagnostic cannot become a permanent
	 * mode nobody remembers turning on.
	 */
	const QString marker =
	        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
	        QStringLiteral("/run-probe");

	if (arguments.contains(QStringLiteral("--probe")) ||
	    QFile::exists(marker)) {
		QFile::remove(marker);
		return bbq_net_probe(15);
	}

	if (arguments.contains(QStringLiteral("--sweep"))) {
		return run_sweep(arguments);
	}

	if (arguments.contains(QStringLiteral("--fetch-once"))) {
		bbq_fetch_options options;
		options.history_path =
		        bbq_option_value(arguments, QStringLiteral("--history-path"));
		return bbq_wu_fetch_once(
		        bbq_option_value(arguments, QStringLiteral("--station")),
		        bbq_option_value(arguments, QStringLiteral("--geocode")), 30, options);
	}


	const QString station =
	        bbq_option_value(arguments, QStringLiteral("--station"));
	const QString geocode =
	        bbq_option_value(arguments, QStringLiteral("--geocode"));

	/*
	 * What the store actually holds (project.md sec 12). Opens, reports
	 * and exits without fetching anything -- the same shape as the other
	 * diagnostics, and the only way to see whether the archive is
	 * growing without waiting a month to find out it is not.
	 */
	/*
	 * A store somewhere other than the real one. For tests, for looking
	 * at an archive without opening it in the applet, and for the
	 * seeding below -- which must never be aimed at the real thing.
	 */
	const QString history_path =
	        bbq_option_value(arguments, QStringLiteral("--history-path"));

	/*
	 * Synthetic verification statistics, so the corrected band can be
	 * exercised before a month of real weather has gone by (sec 12.5).
	 *
	 * It REFUSES to write to the default store. The whole value of the
	 * archive is that everything in it was measured, and a diagnostic
	 * that can quietly put invented numbers there would destroy that for
	 * the sake of a screenshot.
	 */
	const QString seed =
	        bbq_option_value(arguments, QStringLiteral("--seed-verification"));
	if (!seed.isEmpty()) {
		QTextStream report(stdout);

		/*
		 * TWO REFUSALS, because the message claims more than an
		 * empty-path check delivers (sec 16.66).
		 *
		 * "Refusing to write invented statistics to the real archive"
		 * was enforced by requiring SOME path, which is a different
		 * sentence: naming the real archive explicitly walked straight
		 * through it, and the archive is worth more now that it has
		 * something in it.
		 */
		if (history_path.isEmpty()) {
			report << "seed: refusing to write invented statistics to the "
			       << "real archive.\n";
			report << "seed:   give --history-path with a scratch file.\n";
			return 1;
		}

		if (bbq_history_is_same_file(history_path,
		                             bbq_history_default_path())) {
			report << "seed: that IS the real archive: "
			       << bbq_history_default_path() << "\n";
			report << "seed:   invented statistics go in a scratch file, "
			       << "not there.\n";
			return 1;
		}

		const double bias = seed.toDouble();
		const QString wanted =
		        station.isEmpty() ? bbq_settings::station() : station;

		bbq_history store;
		if (!store.open(history_path)) {
			report << "seed: cannot open: " << store.last_error() << "\n";
			return 1;
		}


		int written = 0;
		int bucket_index = 0;

		for (bbq_lead_bucket bucket : bbq_scored_buckets) {
			++bucket_index;

			for (bbq_band band : bbq_scored_bands) {
				/*
				 * Growing with lead time, because that is the shape real
				 * forecast error has: a one-hour prediction is nearly
				 * right and a ten-day one is a guess. A flat synthetic
				 * bias would draw a corrected curve parallel to the
				 * forecast and would not exercise the stratification at
				 * all.
				 */
				const double scaled = bias * bucket_index;

				/*
				 * Each in its own units. Rain is a tenth of the
				 * temperature figure, because a band over-forecasting
				 * rain by half a degree's worth would be a downpour;
				 * wind is a few times it; the verdict is a fraction,
				 * being a score between nought and one.
				 */
				for (const bbq_scored_quantity &quantity :
				     bbq_scored_quantities) {
					const double error = scaled * quantity.scale;

					if (store.set_verification(
					            wanted, band,
					            QString::fromLatin1(quantity.name), bucket, 50,
					            error, qAbs(error) + quantity.spread,
					            qAbs(error) + quantity.spread * 1.6)) {
						++written;
					}
				}

				/*
				 * A reliability curve that drifts off the diagonal with
				 * lead time: the band over-predicts rain, and does so
				 * more the further ahead it looks. A curve sitting
				 * exactly on the diagonal would exercise the arithmetic
				 * without showing whether it can report a fault.
				 */
				for (int bin = 0; bin <= 10; ++bin) {
					const double said = bin / 10.0;
					const double drift = 0.04 * bucket_index;
					const double happened =
					        qBound(0.0, said - drift, 1.0);

					const int trials = 20;
					const int rained =
					        static_cast<int>(happened * trials + 0.5);
					const double error =
					        (said - happened) * (said - happened) * trials;

					if (store.set_reliability(wanted, band, bucket, bin, trials,
					                          rained, error)) {
						++written;
					}
				}
			}
		}

		report << "seed: wrote " << written << " synthetic rows to "
		       << history_path << "\n";
		report << "seed:   bias " << QString::number(bias, 'f', 2)
		       << " C per lead bucket, n=50 each\n";
		report << "seed:   THESE ARE INVENTED. Do not read them as measurements.\n";
		return 0;
	}

	/*
	 * Turn a typed place into coordinates (sec 13), so that discovery
	 * can reach somewhere the reader is not standing.
	 */
	const QString search =
	        bbq_option_value(arguments, QStringLiteral("--search"));
	if (!search.isEmpty()) {
		QTextStream report(stdout);

		bbq_wu_feed feed;
		QEventLoop loop;
		std::vector<bbq_wu_place> answers;
		bool answered = false;

		QObject::connect(&feed, &bbq_wu_feed::places_found, &loop,
		                 [&](const std::vector<bbq_wu_place> &places) {
			answers = places;
			answered = true;
			loop.quit();
		});

		QTimer::singleShot(30000, &loop, &QEventLoop::quit);
		feed.search_places(search);
		loop.exec();

		if (!answered) {
			report << "search: no answer within 30 seconds\n";
			return 1;
		}

		report << "search: " << answers.size() << " match(es) for \"" << search
		       << "\"\n";

		for (const bbq_wu_place &place : answers) {
			report << "    " << QString::number(place.latitude, 'f', 4) << ","
			       << QString::number(place.longitude, 'f', 4) << "  "
			       << place.address << "\n";
		}

		return 0;
	}

	/*
	 * Look for stations around a coordinate and keep what is found
	 * (sec 13). Bounded twice: the discovery finishes it, and a timer
	 * finishes it anyway, so a request that never answers cannot leave
	 * this running.
	 */
	if (arguments.contains(QStringLiteral("--discover"))) {
		QTextStream report(stdout);

		const QString where =
		        geocode.isEmpty() ? bbq_settings::derived_geocode() : geocode;
		const QStringList parts = where.split(QLatin1Char(','));

		if (parts.size() != 2) {
			report << "discover: needs --geocode LAT,LON "
			       << "(none given and none cached)\n";
			return 1;
		}

		bbq_wu_feed feed;

		/*
		 * REMEMBERING IS THE WHOLE JOB, so an archive that will not
		 * open is a failure rather than a footnote (sec 16.102).
		 *
		 * This discarded the result. Discovery writes what it finds --
		 * remember_station and set_discovery_origin -- so with the
		 * store shut it looked up the stations, threw them away, and
		 * reported:
		 *
		 *     discover: remembered 0 station(s) near 59.33,18.07
		 *
		 * and exited 0. Which reads as "there is nothing near you", the
		 * opposite of what happened, and is the same sentence a genuine
		 * empty answer produces.
		 *
		 * The other two callers of open_history already say so --
		 * fetch-once prints "history unavailable" and the window puts
		 * it in its error line -- so this was the one surface of three
		 * that stayed quiet.
		 *
		 * Non-zero and no lookup, unlike those two, because they have
		 * something left to do without the archive and this has
		 * nothing: the count it prints IS the number of rows it wrote.
		 */
		if (!feed.open_history(history_path)) {
			report << "discover: history unavailable: " << feed.history_error()
			       << "\n";
			report << "discover:   nothing found could be remembered, so "
			          "nothing was looked up\n";
			return 1;
		}

		feed.set_geocode(parts.at(0).toDouble(), parts.at(1).toDouble(), true);

		QEventLoop loop;
		int discovered = -1;

		QObject::connect(&feed, &bbq_wu_feed::stations_discovered, &loop,
		                 [&](int count) {
			discovered = count;
			loop.quit();
		});

		QTimer::singleShot(30000, &loop, &QEventLoop::quit);
		feed.discover_stations();
		loop.exec();

		if (discovered < 0) {
			report << "discover: no answer within 30 seconds\n";
			return 1;
		}

		report << "discover: remembered " << discovered << " station(s) near "
		       << where << "\n";
		return 0;
	}

	/*
	 * The station list, and which of them are pinned (sec 13). Exists
	 * so that discovery can be checked without any interface at all --
	 * the same reason --history and --probe exist.
	 */
	if (arguments.contains(QStringLiteral("--stations"))) {
		QTextStream report(stdout);

		bbq_history store;
		if (!store.open(history_path)) {
			report << "stations: cannot open: " << store.last_error() << "\n";
			return 1;
		}

		const std::vector<bbq_station> known = store.stations();
		report << "stations: " << known.size() << " known, "
		       << store.pinned_stations().size() << " pinned\n";

		for (const bbq_station &one : known) {
			report << (one.pinned ? "  * " : "    ");
			report << one.id.leftJustified(14);

			if (one.distance_km >= 0.0) {
				report << QString::number(one.distance_km, 'f', 1).rightJustified(6)
				       << " km";
			} else {
				report << "         ";
			}

			report << "  " << one.name << "\n";
		}

		if (known.empty()) {
			report << "  (none yet -- run with --discover to look)\n";
		}

		return 0;
	}

	if (arguments.contains(QStringLiteral("--history"))) {
		const QString wanted =
		        station.isEmpty() ? bbq_settings::station() : station;

		bbq_history store;
		QTextStream report(stdout);

		if (!store.open(history_path)) {
			report << "history: cannot open: " << store.last_error() << "\n";
			return 1;
		}

		report << "history: " << store.location() << "\n";
		report << "station: " << wanted << "\n";

		const int observations = store.observation_count(wanted);
		report << "observations: " << observations << "\n";

		if (observations > 0) {
			const QDateTime first =
			        QDateTime::fromSecsSinceEpoch(store.earliest_observation(wanted));
			report << "earliest: " << first.toString(Qt::ISODate) << "\n";
		}

		if (observations > 0) {
			/*
			 * THE RESOLUTION, BECAUSE IT BOUNDS EVERY NUMBER BELOW
			 * (sec 16.94).
			 *
			 * A forecast cannot be scored finer than the grid it is
			 * scored against. Observations were stored in whole degrees
			 * until 2026-12-20, when the request began to ask for
			 * tenths (sec 2.6.5.2). Printed as a count of what actually
			 * arrived rather than as a statement about the provider, so
			 * an archive that holds both says so by itself.
			 */
			const int whole = store.whole_degree_observations(wanted);
			report << "temperature resolution: whole degrees in " << whole
			       << " of " << observations << "\n";

			if (whole == observations) {
				report << "  so a mean absolute error near 0.25 is the "
				          "rounding, not the forecast\n";
			}
		}

		report << "forecasts awaiting a check: " << store.pending_count(wanted)
		       << "\n";


		bool any = false;

		for (const bbq_scored_quantity &scored : bbq_scored_quantities) {
			const QString quantity = QString::fromLatin1(scored.name);
			/*
			 * NAMED, because otherwise the epoch is invisible until
			 * it bites (sec 16.120). A bump empties this whole
			 * section, and a reader who cannot see which generation
			 * is being reported has no way to tell a reset score
			 * from a broken one.
			 */
			report << "\n" << quantity << " error, by band and lead time"
			       << " (epoch " << bbq_scoring_epoch(quantity) << "):\n";

			for (bbq_band band : bbq_scored_bands) {
				for (bbq_lead_bucket bucket : bbq_scored_buckets) {
					const bbq_verification score =
					        store.verification(wanted, band, quantity, bucket);

					if (score.count == 0) {
						continue;
					}

					any = true;
					report << "  " << bbq_band_name(band) << " at "
					       << bbq_lead_bucket_name(bucket) << ": n=" << score.count
					       << " bias=" << QString::number(score.bias, 'f', 2)
					       << " MAE="
					       << QString::number(score.mean_absolute_error, 'f', 2)
					       << " RMSE="
					       << QString::number(score.root_mean_square_error, 'f', 2)
					       << "\n";
				}
			}
		}

		/*
		 * Rain chance is scored differently and so is reported
		 * differently (sec 12.4). A percentage forecast is not wrong
		 * when it stays dry, so what is shown is the Brier score against
		 * the baseline it has to be read against, and the reliability
		 * curve underneath it: of all the times this band said forty
		 * percent, how often did it rain?
		 */
		report << "\nrain chance (Brier, lower is better):\n";

		for (bbq_band band : bbq_scored_bands) {
			for (bbq_lead_bucket bucket : bbq_scored_buckets) {
				const bbq_brier score = store.brier(wanted, band, bucket);
				if (score.count == 0) {
					continue;
				}

				any = true;
				report << "  " << bbq_band_name(band) << " at "
				       << bbq_lead_bucket_name(bucket) << ": n=" << score.count
				       << " Brier=" << QString::number(score.score, 'f', 3)
				       << " baseline=" << QString::number(score.baseline, 'f', 3);

				/*
				 * NO SKILL NUMBER WHERE THERE IS NO SKILL TO MEASURE
				 * (sec 16.19, and sec 16.98 for why it is said twice).
				 *
				 * Skill is measured against always predicting the
				 * observed base rate, and with no rain at all that
				 * baseline scores a perfect zero. There is nothing to
				 * be better than, so the quantity is undefined rather
				 * than bad -- and skill() answers 0.0 to avoid dividing
				 * by it, which printed here as "skill=0.00" and reads
				 * as a band no better than knowing nothing. A band that
				 * correctly said it would stay dry every time had
				 * earned the opposite sentence.
				 *
				 * The window already says this. The diagnostic did not,
				 * so the same measurement described a band two ways
				 * depending on which surface a reader happened to be
				 * looking at.
				 */
				if (score.has_skill()) {
					report << " skill="
					       << QString::number(score.skill(), 'f', 2);
				} else {
					report << " skill=n/a (nothing to beat)";
				}

				report << " (rained "
				       << QString::number(score.base_rate * 100.0, 'f', 0)
				       << "% of the time)\n";

				const std::vector<bbq_reliability_bin> bins =
				        store.reliability(wanted, band, bucket);

				for (const bbq_reliability_bin &bin : bins) {
					if (bin.count == 0) {
						continue;
					}

					report << "      said "
					       << QString::number(bin.forecast() * 100.0, 'f', 0)
					       << "%, rained "
					       << QString::number(bin.observed() * 100.0, 'f', 0)
					       << "%  (n=" << bin.count << ")\n";
				}
			}
		}

		if (!any) {
			report << "  nothing verified yet -- a forecast is only checked "
			       << "once the hour it predicted has been observed\n";
		}

		return 0;
	}

	/*
	 * ONE APPLET TO A DESKTOP (sec 4.5). Two were two icons in the panel,
	 * fetching each on its own. Only a launch that says nothing of itself:
	 * one with a station, a shot or a view named is a second window on
	 * purpose, and the terminal's is another place to look from.
	 */
	const bool in_tray = arguments.contains(QStringLiteral("--in-tray"));
	std::unique_ptr<qtkit_single_instance> one;
	if (!in_terminal && arguments.size() == (in_tray ? 2 : 1)) {
		one = std::make_unique<qtkit_single_instance>(QStringLiteral("bbq-predictor"));
		/* At a login nobody asked for a window, of either copy. */
		if (one->claim({}, !in_tray) == qtkit_single_instance::outcome::another) {
			if (!in_tray && !one->handed_over()) {
				QTextStream error(stderr);
				error << "bbq-predictor: it runs already, and does not answer.\n";
				return 1;
			}
			return 0;
		}
	}

	/*
	 * Before any widget exists, so no accessible interface is cached
	 * from Qt's own factory first (sec 10.7) -- and only where widgets
	 * will exist at all, since a headless run installs a factory for
	 * nothing.
	 */
	bbq_install_accessibility_workaround();

	/* Before the first window: with a screen reader on, Qt on Android
	 * aborts as a second one opens, and every drop-down is one (sec 11.19). */
	qtkit_guard_surfaces(*qApp);

	/* Places and stations are named by whoever answers, and a label or a
	 * tooltip shows a name as it is, never as styled text. */
	qtkit_show_words_as_written(*qApp);
	qtkit_copy_from_lists(*qApp);

	/* A logout or a kill ends it as Quit does, with the archive closed.
	 * qtty has the terminal's own to put back. */
	if (!in_terminal) {
		qtkit_on_stop_signals();
	}

	/*
	 * A tray applet must not exit when its window is closed -- closing
	 * the window is how it gets put away, not how it is quit.
	 *
	 * That holds only where there IS a tray. Without one the window is
	 * the entire user interface, and keeping the process alive after it
	 * closes leaves something running with no way to see it, reach it or
	 * quit it short of kill. So the answer follows the tray (sec 4.1),
	 * and is decided before the window is shown.
	 */
	QApplication::setQuitOnLastWindowClosed(!bbq_tray_icon::is_available());

	bbq_forecast_graph *graph = nullptr;
#ifdef BBQ_TUI
	if (in_terminal) {
		bbq_tui_setup(*qApp);
		graph = new bbq_terminal_graph(bbq_tui_graph_resolve(
		        bbq_option_value(arguments, QStringLiteral("--tui"))));
	}
#endif

#ifdef BBQ_PORTAL
	/*
	 * Before the window, which states its palette as it is made. Not in a
	 * terminal, whose own ground is the answer there.
	 */
	std::unique_ptr<bbq_desktop_portal> portal;
	if (!in_terminal) {
		portal = std::make_unique<bbq_desktop_portal>();
	}
#endif

	bbq_main_window window(nullptr, graph);
#ifdef BBQ_PORTAL
	if (portal) {
		QObject::connect(portal.get(), &bbq_desktop_portal::scheme_changed, &window,
		                 &bbq_main_window::follow_scheme);
	}
#endif
#ifdef Q_OS_ANDROID
	new qtkit_back_key(*qApp);
#endif
	/*
	 * Made again where a tray comes after the program (sec 4.6): which kind
	 * of tray it is for, Qt settles as the icon is made.
	 */
	std::unique_ptr<bbq_tray_icon> tray;
	const auto make_tray = [&tray, &window]() {
		tray = std::make_unique<bbq_tray_icon>();
		QObject::connect(tray.get(), &bbq_tray_icon::toggle_requested,
		                 &window, &bbq_main_window::toggle_visibility);
	};
	make_tray();
	if (one) {
		one->on_asked([&window](const QStringList &) { qtkit_bring_forward(&window); });
	}

	/*
	 * The tray follows the data. Updated on a failure as well as a
	 * success, because sec 2.4's point is that a refresh which stopped
	 * working must show somewhere, and the tray is where a glance
	 * lands.
	 */
	const auto refresh_tray = [&tray, &window]() {
		tray->show_state(window.feed()->composite(), window.verdict());
	};

	QObject::connect(window.feed(), &bbq_wu_feed::updated, &window, refresh_tray);
	QObject::connect(window.feed(), &bbq_wu_feed::settled, &window, refresh_tray);

	/*
	 * Said out loud on the session that cannot show a tray, rather than
	 * discovered as an icon that never appears (project.md sec 4.1). With
	 * no tray and no window there would be no way back to the program at
	 * all, so the window is shown in that case instead of hidden.
	 */
	const auto without_a_tray = [&window]() {
		QTextStream error(stderr);
		error << "bbq-predictor: no system tray on this session.\n";
		error << "bbq-predictor:   On GNOME this needs a StatusNotifierItem\n";
		error << "bbq-predictor:   shell extension. Running as a plain window.\n";
		QApplication::setQuitOnLastWindowClosed(true);
		window.show();
	};
	QTimer tray_wait;
	if (in_terminal) {
		/* qtty shows it, as the whole terminal, and there is no tray. */
#ifdef BBQ_TUI
		QObject::connect(static_cast<bbq_terminal_graph *>(graph),
		                 &bbq_terminal_graph::terminal_scheme_changed, &window, [&window]() {
			window.apply_theme(bbq_theme_resolve(bbq_settings::theme()));
		});
		window.set_control_spacing(bbq_tui_cell().width(), 0);

		/* Where the keys go first: the graph's are the ones worth having. */
		window.graph()->setFocus();
#endif
	} else if (in_tray) {
		/*
		 * STARTED BY THE LOGIN (sec 4.6), which is before the panel as
		 * often as after it. The tray is waited for, and where none comes
		 * a window is the one way to the program.
		 */
		QApplication::setQuitOnLastWindowClosed(false);
		tray->show();
		QObject::connect(&tray_wait, &QTimer::timeout, &window,
		                 [&tray_wait, &tray, &window, make_tray, refresh_tray, without_a_tray,
		                  left = tray_wait_s]() mutable {
			if (bbq_tray_icon::is_available()) {
				tray_wait.stop();
				make_tray();
				refresh_tray();
				tray->show();
				qInfo("bbq-predictor: the tray is there, %d s after the program",
				      tray_wait_s - left + 1);
			} else if (--left <= 0) {
				tray_wait.stop();
				if (!window.isVisible()) {
					without_a_tray();
				}
			}
		});
		if (!bbq_tray_icon::is_available()) {
			tray_wait.start(1000);
		}
	} else if (bbq_tray_icon::is_available()) {
		tray->show();
		window.show();
	} else {
		without_a_tray();
	}

	/*
	 * Pick the curve for a shot, so four renderings can be compared
	 * side by side. The window's drop-down is the real control.
	 */
	const QString interp =
	        bbq_option_value(arguments, QStringLiteral("--interp"));
	if (!interp.isEmpty()) {
		window.set_interpolation(
		        interpolation_named(interp, window.graph()->interpolation()));
	}

	const QString want_layout =
	        bbq_option_value(arguments, QStringLiteral("--layout"));
	if (!want_layout.isEmpty()) {
		window.set_layout(bbq_layout_resolve(want_layout));
	}

	const QString smooth =
	        bbq_option_value(arguments, QStringLiteral("--smooth"));
	if (!smooth.isEmpty()) {
		window.set_smoothing(smooth.toInt());
	}

	/*
	 * The view, for looking at a zoom or a pan without a mouse
	 * (project.md sec 13). "span" alone, or "span,from" to place the
	 * left edge at an absolute moment.
	 *
	 * Interaction is the one thing a screenshot cannot exercise by
	 * itself, so this is how a zoomed graph gets checked the same way
	 * every other layout question in this project has been: by rendering
	 * it and looking.
	 */
	const QString view = bbq_option_value(arguments, QStringLiteral("--view"));
	if (!view.isEmpty()) {
		const QStringList parts = view.split(QLatin1Char(','));
		const qint64 span = parts.at(0).toLongLong();

		if (span > 0) {
			qint64 edge = QDateTime::currentSecsSinceEpoch() - span / 4;
			if (parts.size() == 2) {
				edge = parts.at(1).toLongLong();
			}

			window.graph()->set_view(edge, span);
		}
	}

	/* Wind is off by default; a shot may want it on. */
	if (arguments.contains(QStringLiteral("--wind"))) {
		window.set_show_wind(true);
	}

	/* Render at a given size, for reproducing a defect seen on a device. */
	const QString want_size =
	        bbq_option_value(arguments, QStringLiteral("--size"));

	const QString cursor =
	        bbq_option_value(arguments, QStringLiteral("--cursor"));
	if (!cursor.isEmpty()) {
		window.graph()->set_cursor_column(cursor.toInt());
	}

	window.set_history_path(history_path);

	/*
	 * A saved fetch in place of a live one, as --sweep takes it: the
	 * README's pictures are made from one nobody's station supplied.
	 * After the event loop starts, since what a shot waits for is said
	 * once and is connected below.
	 */
	const QString load = bbq_option_value(arguments, QStringLiteral("--load-bands"));
	if (load.isEmpty()) {
		window.begin(station, geocode);
	} else {
		bbq_composite saved;
		qint64 about = 0;
		QString why;
		if (!bbq_read_band_file(load, &saved, &about, &why)) {
			QTextStream error(stderr);
			error << "bbq-predictor: " << load << ": " << why << "\n";
			return 2;
		}
		QTimer::singleShot(0, &window, [&window, saved, about]() {
			window.show_saved(saved, about);
		});
	}

	/*
	 * The tray icon, rendered to a file. A tray cannot be screenshotted
	 * from here and the icon is now the applet's main surface, so this
	 * is the only way to look at what it says before shipping it.
	 */
	const QString tray_shot =
	        bbq_option_value(arguments, QStringLiteral("--tray-icon"));

	const QString shot = bbq_option_value(arguments, QStringLiteral("--shot"));

	/*
	 * Render and exit. Bounded twice over: the shot is taken when the
	 * feed settles, and a wall-clock timer takes it regardless so a
	 * request that never answers cannot leave this running forever.
	 *
	 * EITHER option arms this, and that is a fix rather than a tidy-up.
	 * The condition used to be --shot alone, so --tray-icon on its own
	 * did exactly nothing: it wrote no file and never exited, because
	 * nothing was ever connected to quit. The README documents it as a
	 * diagnostic in its own right, and now it is one.
	 */
	/*
	 * Declared out here, not inside the block below, and that is a
	 * correctness matter rather than a placement preference.
	 *
	 * The lambdas that read it are invoked from timers during
	 * app.exec(), which outlives any inner scope -- so a `taken` local
	 * to the block was a dead stack slot by the time the shot fired.
	 * AddressSanitizer calls it a stack-use-after-scope and aborts on
	 * it; without the sanitizer the slot usually still held the right
	 * byte, which is why every screenshot this project reasoned about
	 * came out correct anyway. main's own frame is alive for the whole
	 * of exec(), so here it is genuinely alive whenever a timer fires.
	 */
	bool taken = false;

	if (!shot.isEmpty() || !tray_shot.isEmpty()) {
		const auto take = [&window, &tray, shot, tray_shot, want_layout, want_size,
		                   cursor,
		                   &taken]() {
			if (taken) {
				return;
			}
			taken = true;

			/*
			 * The mobile preview is given a phone's proportions here,
			 * at the last possible moment.
			 *
			 * A resize before show() does not survive, and one after it
			 * needs an event-loop turn to reach the widget -- the
			 * offscreen platform says as much when it warns that it
			 * does not propagate size hints. Doing it immediately
			 * before the grab is the only point where it is certain to
			 * have been applied.
			 *
			 * It lives here rather than in the layout because a phone
			 * does not resize its own window: the shape has to work at
			 * whatever size it is handed, and this is only how that
			 * gets looked at from a desktop.
			 */
			/*
			 * A phone's proportions, or whatever was asked for.
			 *
			 * --size exists because a defect found on one device has to
			 * be reproducible without it: the Fold's cover screen is
			 * far narrower in logical pixels than the 420 assumed here,
			 * and labels clipped there that were fine at this width.
			 * Guessing a width to test at is how a device-specific
			 * layout bug stays device-specific.
			 */
			int wide = 420;
			int tall = 860;

			if (!want_size.isEmpty()) {
				const QStringList parts = want_size.split(QLatin1Char('x'));
				if (parts.size() == 2) {
					wide = parts.at(0).toInt();
					tall = parts.at(1).toInt();
				}
			}

			if (bbq_layout_resolve(want_layout) == bbq_layout::mobile ||
			    !want_size.isEmpty()) {
				window.resize(wide, tall);
				QCoreApplication::processEvents();
			}

			if (!tray_shot.isEmpty()) {
				/*
				 * BOTH sizes, because the icon carries both and the
				 * small one is what most panels actually draw.
				 *
				 * This saved 44 alone, so the size that ships to a
				 * 22-pixel panel had never been looked at -- and a
				 * halo that reads well at 44 can close up the counters
				 * of a digit at 22. A diagnostic that shows half of
				 * what the program produces invites a conclusion about
				 * the other half (sec 4.3).
				 */
				const QFileInfo where(tray_shot);
				QTextStream report(stdout);

				for (int size : {44, 22}) {
					QString path = tray_shot;
					if (size != 44) {
						path = where.path() + QStringLiteral("/") +
						       where.completeBaseName() +
						       QStringLiteral("-") + QString::number(size) +
						       QStringLiteral(".") + where.suffix();
					}

					const QPixmap glyph = tray->icon().pixmap(size, size);
					if (glyph.save(path)) {
						report << "shot: wrote " << path << "\n";
					}
				}
			}

			if (!shot.isEmpty()) {
				const QPixmap picture = window.grab();
				QTextStream report(stdout);
				if (picture.save(shot)) {
					report << "shot: wrote " << shot << "\n";

					/*
					 * A CURSOR OUTSIDE THE PLOT DREW NOTHING AND SAID
					 * NOTHING (sec 16.108).
					 *
					 * The readout is drawn for every column inside the
					 * plot and for none outside it, which is right --
					 * but --cursor took any number and a shot with no
					 * readout in it looks exactly like a shot of a
					 * graph that has no readout.
					 *
					 * The range cannot be given in --help because it is
					 * not fixed: the plot's width is the window's less
					 * the gutters, and the right gutter is sized to the
					 * widest axis label, which depends on the weather.
					 * At 820 pixels it was 710 columns on a fixture and
					 * fewer on live data, which is how ten minutes went
					 * into wondering why --cursor 700 drew nothing.
					 *
					 * Said after the render, because that is when the
					 * geometry exists.
					 */
					const int columns = window.graph()->plot_rect().width();
					if (!cursor.isEmpty() && columns > 0 &&
					    (cursor.toInt() < 0 || cursor.toInt() >= columns)) {
						report << "shot:   --cursor " << cursor.toInt()
						       << " is outside the plot, which is " << columns
						       << " column(s) wide here -- no readout was "
						          "drawn\n";
					}
				} else {
					report << "shot: could not write " << shot << "\n";
				}
			}

			QApplication::quit();
		};

		QObject::connect(window.feed(), &bbq_wu_feed::settled, &window,
		                 [take]() { QTimer::singleShot(300, take); });
		QTimer::singleShot(30000, &window, take);
	}

	/*
	 * THROUGH QApplication, NOT THE POINTER'S TYPE (sec 16.133). exec()
	 * is static, so app->exec() on a unique_ptr<QCoreApplication> named
	 * QCoreApplication::exec() and skipped QGuiApplication::exec() --
	 * the only place Qt calls QAccessible::setRootObject(qApp). From
	 * 8edc558 until this, no screen reader on any platform reached the
	 * window: on Android Qt had no accessibility context and answered
	 * every child list empty, so TalkBack found nothing at all.
	 */
#ifdef BBQ_TUI
	if (in_terminal) {
		return bbq_tui_exec(*qApp, window);
	}
#endif
	return draws ? QApplication::exec() : QCoreApplication::exec();
}
