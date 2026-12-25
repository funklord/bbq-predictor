#include <QAccessible>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QListWidget>
#include <QDialog>
#include <QToolButton>
#include <QSlider>
#include <QSettings>
#include <QDir>
#include <QLineEdit>
#include <QLayout>
#include <QMouseEvent>
#include <QNetworkProxy>
#include <QStandardPaths>
#include <QAbstractItemView>
#include <QLabel>
#include <QPushButton>
#include <QDialogButtonBox>
#include <QScrollArea>
#include <QTimer>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QSignalSpy>
#include <QAction>
#include <QMenu>
#include <QScopeGuard>
#include <QTest>
#include <QWheelEvent>
#include <QWindow>

#include <memory>

#include "model/settings.h"
#include "graph/forecast_graph.h"
#include "ui/theme.h"
#include "ui/widget_picture.h"
#include "model/composite.h"
#include "store/history.h"
#include "ui/layout.h"
#include "qtkit/qtkit_flow_layout.h"
#include "qtkit/qtkit_sheet.h"
#include "qtkit/qtkit_style.h"
#include "ui/locator.h"
#include "ui/main_window.h"
#include "ui/tray_icon.h"
#include "wu/feed.h"

/*
 * The window's wiring (project.md sec 14.10).
 *
 * This binary exists because every defect found in this layer was in
 * the connections rather than in a function: a fix to the feed that the
 * graph never saw, an error message that outlived the station it was
 * about, a display label written to the configuration as a station id.
 * Each was found by hand, on a phone, and each was invisible to a suite
 * that stopped at the feed.
 *
 * TWO GUARDS, both of them load-bearing.
 *
 * The window reads and WRITES real configuration -- watch_station calls
 * bbq_settings::set_station -- so the config and data locations are
 * redirected into a temporary directory before QApplication is built,
 * which is when Qt resolves and caches them. Without it a test run
 * would rewrite the station somebody is watching.
 *
 * `QStandardPaths::setTestModeEnabled` was used first and removed. It
 * protects the real file, and it OVERRIDES the environment -- so the
 * two together are not belt and braces: test mode wins, and the run
 * leaves a settings file in $HOME on a machine whose owner did not ask
 * for one. The assertion below caught that within a minute of being
 * written, which is the argument for stating a guard as what it must
 * not do rather than as what it should.
 *
 * And watch_station refreshes, which fetches. An application-wide proxy
 * pointing at a closed port on the loopback interface means a request
 * that escapes cannot leave the machine: this project scrapes a key it
 * is not licensed to have, and a test suite firing at a third party on
 * every run would be wrong whatever it was measuring.
 */
class test_window : public QObject {
	Q_OBJECT

private slots:
	void the_window_follows_the_device_into_the_dark();
	void a_mouse_gets_controls_of_a_desktops_height();
	void a_list_on_a_phone_has_rows_a_finger_can_hit();
	void a_place_already_chosen_is_not_asked_for();
	void power_saving_is_mentioned_until_declined();
	void a_station_gone_silent_is_said_and_another_offered();
	void the_graph_can_have_the_window_to_itself();
	void a_cook_says_what_makes_a_good_afternoon();
	void a_phone_that_keeps_the_network_from_the_app_is_named();
	void initTestCase();
	void a_fix_is_answered_exactly_once();
	void the_tray_does_not_call_a_future_stamp_fresh();
	void a_label_is_not_stored_as_a_station_id();
	void the_station_list_is_not_filled_while_it_is_open();
	void the_wheel_over_the_controls_changes_no_setting();
	void the_verdict_is_said_when_it_changes();
	void a_place_found_becomes_the_place_watched();
	void no_window_is_claimed_only_as_far_as_the_forecast_goes();

	/*
	 * The scrim's bound, which the widget's whole clamp rests on
	 * (project.md sec 16.26).
	 */
	void no_wallpaper_can_get_between_the_scrim_and_an_ink();
	void a_scrim_light_enough_to_pass_an_ink_is_reported_unbounded();
	void the_clamp_nudges_a_colour_rather_than_redesigning_it();
	void the_widget_render_leaves_the_parked_readout_where_it_was();
	void the_picture_is_posed_at_now_with_no_cursor();
	void the_posed_picture_draws_a_curve_that_clears_its_ground();
	void a_widget_render_halos_in_the_ground_it_lands_on();
	void a_following_window_is_still_following_after_a_render();
	void the_server_default_tries_a_local_host_before_a_remote_one();
	void a_graph_setting_follows_the_default_until_somebody_chooses();
	void the_tooltip_lists_every_window_the_count_promises();
	void refreshing_the_status_actually_hands_the_label_that_list();
	void a_window_that_dips_says_so_and_a_steady_one_does_not();
	void a_phone_gets_the_extra_windows_on_the_surface();
	void the_station_box_asks_for_room_once_it_has_stations();
	void the_tray_tip_says_an_age_in_units_a_reader_thinks_in();
	void changing_station_clears_the_old_curves();
	void changing_station_clears_the_old_error();
	void pinning_marks_the_station_in_the_store();
	void a_station_not_watched_can_be_pinned();
	void a_warm_band_and_a_cold_one_read_differently();
	void the_record_line_reports_the_verdict_too();
	void the_list_names_the_station_actually_being_read();
	void the_view_still_pans_and_zooms_through_the_window();
	void a_pan_inside_the_loaded_range_keeps_the_window_cache();
	void the_widget_picture_can_be_made_without_a_device();
	void turning_and_unfolding_the_device_keeps_what_was_on_screen();
	void a_fix_from_where_discovery_already_ran_is_not_sent_to_it();
	void a_wrapping_row_asks_its_height_at_its_own_preferred_width();
	void an_unscored_lead_does_not_claim_the_archive_is_empty();
	void the_tray_says_how_old_its_reading_is();
	void the_tray_menu_starts_it_at_the_login();
	void text_twice_the_size_is_cut_nowhere();
	void the_tray_reads_the_owner_of_now_not_the_finest_band();
	void the_tray_says_nought_not_minus_nought();
	void every_labelled_control_is_named_by_its_label();
	void a_drop_down_says_its_label_where_android_reads_it();
	void a_dry_spell_is_not_a_rain_forecast_with_no_skill();

private:
	static bbq_series bandful(bbq_band band, qint64 start, int count);
};

void test_window::initTestCase() {
	QNetworkProxy blocked(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"),
	                      1);
	QNetworkProxy::setApplicationProxy(blocked);

	/*
	 * Proof that the redirection took, stated as what it must NOT be.
	 *
	 * The first version asked whether the path contained "test", which
	 * is the weaker question: a path can satisfy it and still sit in
	 * $HOME, and this one did. A test that silently wrote to the real
	 * configuration would pass exactly as loudly as one that did not.
	 */
	const QString where = QStandardPaths::writableLocation(
	        QStandardPaths::AppConfigLocation);
	const QString home = QDir::homePath();

	QVERIFY2(!where.startsWith(home),
	         qPrintable(QStringLiteral("config still lands in $HOME: %1")
	                            .arg(where)));
}

bbq_series test_window::bandful(bbq_band band, qint64 start, int count) {
	std::vector<bbq_sample> samples;
	for (int i = 0; i < count; ++i) {
		bbq_sample sample;
		sample.start_utc = start + i * 3600;
		sample.duration_s = 3600;
		sample.temperature = 15.0;
		samples.push_back(sample);
	}

	bbq_series made(band, QStringLiteral("test"));
	made.set_samples(std::move(samples));
	return made;
}

void test_window::a_label_is_not_stored_as_a_station_id() {
	/*
	 * The list shows "ISTOCK877  4.0 km" because the distance is what
	 * makes one of ten choosable, and the box is editable -- so
	 * committing the field hands back the LABEL. It was written to the
	 * configuration as the station, and the next fetch asked Weather
	 * Underground for a station with a space and a distance in its name
	 * (sec 14.2.1). Measured on the device before it was fixed.
	 */
	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	bbq_station near;
	near.id = QStringLiteral("ITEST877");
	near.distance_km = 4.0;
	QVERIFY(window.feed()->history().remember_station(near));

	window.refresh_station_list();

	const int listed = window.m_station_box->findData(near.id);
	QVERIFY2(listed >= 0, "the remembered station never reached the list");

	const QString label = window.m_station_box->itemText(listed);
	QVERIFY2(label != near.id,
	         "the list is showing bare ids, so this test cannot fail");

	window.watch_station(label);

	QCOMPARE(bbq_settings::station(), near.id);
}

namespace {
QStringList announced;
void hear(QAccessibleEvent *event) {
	if (event->type() == QAccessible::Announcement) {
		announced << static_cast<QAccessibleAnnouncementEvent *>(event)->message();
	}
}
} // namespace

/*
 * The verdict is said to a screen reader when it changes, once it stands
 * still (sec 16.142), and not before it is seen.
 */
void test_window::the_verdict_is_said_when_it_changes() {
	bbq_main_window window;
	window.show();
	QVERIFY(QTest::qWaitForWindowExposed(&window));

	announced.clear();
	QAccessible::installUpdateHandler(hear);
	const auto restore = qScopeGuard([] { QAccessible::installUpdateHandler(nullptr); });

	window.m_verdict->setText(QStringLiteral("Grill Sat 12:00 to 15:00"));
	window.m_verdict->repaint();
	QTRY_COMPARE(announced, QStringList{QStringLiteral("Grill Sat 12:00 to 15:00")});
}

/*
 * A wheel over a control in the scrolling controls changes nothing there
 * (sec 16.141): over Interpolation it chose another method and saved it.
 */
void test_window::the_wheel_over_the_controls_changes_no_setting() {
	bbq_main_window window;
	window.resize(800, 300);
	window.show();
	QVERIFY(QTest::qWaitForWindowExposed(&window));

	QComboBox *const method = window.m_method_box;
	QVERIFY(method->count() > 2);
	method->setCurrentIndex(1);
	const QPoint middle = method->rect().center();
	/* Down a notch, which would choose the next method. */
	QWheelEvent wheel(QPointF(middle), QPointF(method->mapToGlobal(middle)), QPoint(0, 0),
	                  QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
	QApplication::sendEvent(method, &wheel);
	QCOMPARE(method->currentIndex(), 1);
}

/*
 * A discovery round that lands while the station list is open waits until
 * it is closed, and the entries already there are left alone (sec 16.139).
 * Emptied and filled under an open list, the row under the finger was
 * another station's by the time it was let go of.
 */
void test_window::the_station_list_is_not_filled_while_it_is_open() {
	bbq_settings::set_station(QString());

	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	bbq_station first;
	first.id = QStringLiteral("ITESTOPEN1");
	first.distance_km = 1.0;
	QVERIFY(window.feed()->history().remember_station(first));
	window.refresh_station_list();
	QCOMPARE(window.m_station_box->count(), 1);

	window.show();
	QVERIFY(QTest::qWaitForWindowExposed(&window));
	window.m_station_box->showPopup();
	QTRY_VERIFY(window.m_station_box->view()->isVisible());

	bbq_station second;
	second.id = QStringLiteral("ITESTOPEN2");
	second.distance_km = 0.5;
	QVERIFY(window.feed()->history().remember_station(second));
	window.refresh_station_list();
	QTest::qWait(200);
	QCOMPARE(window.m_station_box->count(), 1);

	window.m_station_box->hidePopup();
	QTRY_COMPARE(window.m_station_box->count(), 2);
	QVERIFY(window.m_station_box->findData(second.id) >= 0);
}

/*
 * Find moved the forecast to the place named and left the thermometer where
 * it was, and saved neither (sec 14.2.2).
 */
void test_window::a_place_found_becomes_the_place_watched() {
	bbq_settings::set_station(QString());

	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	const auto remember = [&window](const char *id, double latitude, double longitude,
	                                double distance_km) {
		bbq_station one;
		one.id = QString::fromLatin1(id);
		one.latitude = latitude;
		one.longitude = longitude;
		one.distance_km = distance_km;
		return window.feed()->history().remember_station(one);
	};
	/* The first is nearest to somewhere else, and says the least distance. */
	QVERIFY(remember("ITESTSTHLM", 59.33, 18.06, 0.1));
	QVERIFY(remember("ITESTLUNDFAR", 55.75, 13.25, 6.0));
	QVERIFY(remember("ITESTLUND", 55.71, 13.20, 1.4));

	/* Nothing is watched, and the box does not say otherwise. */
	window.refresh_station_list();
	QCOMPARE(window.m_station_box->currentText(), QString());

	const auto go_to = [&window](double latitude, double longitude, const char *name) {
		window.m_place = bbq_main_window::wanted_place{latitude, longitude,
		                                               QString::fromLatin1(name)};
		emit window.feed()->settled();
	};
	go_to(55.70, 13.19, "Lund");
	QCOMPARE(window.feed()->station(), QStringLiteral("ITESTLUND"));
	QCOMPARE(bbq_settings::station(), QStringLiteral("ITESTLUND"));
	QCOMPARE(bbq_settings::derived_geocode(), QStringLiteral("55.7100,13.2000"));
	QVERIFY(window.feed()->has_geocode());
	QVERIFY(window.m_station_box->currentText().startsWith(QLatin1String("ITESTLUND ")));

	/* The nearest gives nothing while the forecast arrives: the next. */
	const auto arrives = [&window](bbq_band band) {
		window.feed()->m_composite.set_series(
		        bandful(band, QDateTime::currentSecsSinceEpoch(), 6));
	};
	emit window.feed()->settled();
	QCOMPARE(window.feed()->station(), QStringLiteral("ITESTLUND")); /* no network */
	arrives(bbq_band::hourly);
	emit window.feed()->settled();
	QCOMPARE(window.feed()->station(), QStringLiteral("ITESTLUNDFAR"));

	/* That one is quiet too, and there is no other. */
	arrives(bbq_band::hourly);
	emit window.feed()->settled();
	QCOMPARE(window.feed()->station(), QStringLiteral("ITESTLUND"));
	arrives(bbq_band::hourly);
	emit window.feed()->settled();
	QCOMPARE(window.feed()->station(), QStringLiteral("ITESTLUND"));

	/* One that answers is kept, whatever it does later. */
	go_to(55.75, 13.25, "Sodra Sandby");
	QCOMPARE(window.feed()->station(), QStringLiteral("ITESTLUNDFAR"));
	arrives(bbq_band::hourly);
	arrives(bbq_band::current);
	emit window.feed()->settled();
	window.feed()->m_composite.set_series(bbq_series(bbq_band::current, QString()));
	emit window.feed()->settled();
	QCOMPARE(window.feed()->station(), QStringLiteral("ITESTLUNDFAR"));

	/* Once: a later round does not bring somebody back. */
	window.watch_station(QStringLiteral("ITESTSTHLM"));
	emit window.feed()->settled();
	QCOMPARE(window.feed()->station(), QStringLiteral("ITESTSTHLM"));
	QCOMPARE(bbq_settings::derived_geocode(), QStringLiteral("59.3300,18.0600"));

	/* No station there: the one watched stays, and so does its forecast. */
	go_to(67.86, 20.23, "Kiruna");
	QCOMPARE(window.feed()->station(), QStringLiteral("ITESTSTHLM"));
	QVERIFY(window.m_last_error.contains(QLatin1String("Kiruna")));
	QCOMPARE(bbq_settings::derived_geocode(), QStringLiteral("59.3300,18.0600"));

	bbq_settings::set_station(QString());
}

/* Nothing fetched read "No grilling window in the next three days". */
void test_window::no_window_is_claimed_only_as_far_as_the_forecast_goes() {
	bbq_settings::set_station(QString());

	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));
	const auto says = [&window]() {
		window.refresh_status();
		return window.verdict();
	};

	/* No place: what to do, and no failure, since nothing was tried. */
	window.feed()->refresh();
	QVERIFY2(says().contains(QLatin1String("Find...")), qPrintable(says()));
	QCOMPARE(window.m_last_error, QString());
	emit window.feed()->band_failed(QStringLiteral("place_search"), QStringLiteral("offline"));
	QVERIFY(window.m_last_error.contains(QLatin1String("offline")));

	window.watch_station(QStringLiteral("ITESTVERDICT"));
	QCOMPARE(says(), QStringLiteral("No forecast yet."));

	/* Freezing, so that there is no window in either. */
	const auto cold = [&window](int hours) {
		const qint64 begins = QDateTime::currentSecsSinceEpoch() - 3600;
		bbq_series band = bandful(bbq_band::hourly, begins, hours + 1);
		std::vector<bbq_sample> samples = band.samples();
		for (bbq_sample &one : samples) {
			one.temperature = -5.0;
		}
		band.set_samples(std::move(samples));
		window.feed()->m_composite.set_series(band);
	};
	cold(8);
	const QString short_one = says();
	QVERIFY2(short_one.startsWith(QLatin1String("No grilling window in the next ")) &&
	                 short_one.endsWith(QLatin1String(" h.")),
	         qPrintable(short_one));
	cold(5 * 24);
	QCOMPARE(says(), QStringLiteral("No grilling window in the next three days."));

	bbq_settings::set_station(QString());
}

void test_window::changing_station_clears_the_old_curves() {
	/*
	 * THE INERT FIX (sec 14.8.3).
	 *
	 * Dropping the old station's bands from the feed's composite is
	 * invisible on its own: the graph holds a COPY, taken by value, and
	 * learns of a change only when a fetch lands or the view moves.
	 * After a station change neither is guaranteed, and where the fetch
	 * fails -- the case the drop exists for -- neither ever comes. The
	 * feed was correct and the screen went on drawing the previous
	 * station.
	 *
	 * Asserted on the GRAPH's composite rather than the feed's, which
	 * is the whole point: the feed's is what the earlier test already
	 * covers, and it passed while this was broken.
	 */
	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	window.watch_station(QStringLiteral("ITEST1"));

	/*
	 * Put the bands on the GRAPH, which is where the stale copy lived.
	 * Reaching into the feed would test the half that already has a
	 * suite; what has never been checked is whether the window pushes
	 * anything through after a station change.
	 */
	bbq_composite drawn_before;
	drawn_before.set_series(bandful(bbq_band::observed, 1600000000, 6));
	drawn_before.set_series(bandful(bbq_band::current, 1600000000, 6));
	window.m_graph->set_composite(drawn_before);

	QVERIFY2(window.m_graph->composite().has_band(bbq_band::observed),
	         "setup failed: the graph never held the first station's band");

	window.watch_station(QStringLiteral("ITEST2"));

	const bbq_series *drawn =
	        window.m_graph->composite().band(bbq_band::observed);
	QVERIFY2(drawn == nullptr || drawn->is_empty(),
	         "the graph went on drawing the old station's observations");

	const bbq_series *now = window.m_graph->composite().band(bbq_band::current);
	QVERIFY2(now == nullptr || now->is_empty(),
	         "the graph went on drawing the old station's current reading");
}

void test_window::changing_station_clears_the_old_error() {
	/*
	 * "hourly: Connection refused" is a fact about a fetch for the
	 * previous station. Left up, it reports a fault in the station now
	 * being watched (sec 14.8.2).
	 */
	bbq_main_window window;
	window.watch_station(QStringLiteral("ITEST1"));

	window.m_last_error = QStringLiteral("hourly: Connection refused");
	window.watch_station(QStringLiteral("ITEST2"));

	QVERIFY2(window.m_last_error.isEmpty(),
	         "the old station's error survived the station changing");
}

void test_window::pinning_marks_the_station_in_the_store() {
	/*
	 * Pinning is what makes a station cost requests, so it is a control
	 * rather than a consequence (sec 14.4). The checkbox is the only
	 * way one becomes pinned, and nothing had ever exercised it.
	 */
	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	bbq_station one;
	one.id = QStringLiteral("ITEST1");
	QVERIFY(window.feed()->history().remember_station(one));

	window.watch_station(one.id);
	QCOMPARE(static_cast<int>(window.feed()->history().pinned_stations().size()),
	         0);

	window.m_pin_box->setChecked(true);

	const std::vector<bbq_station> pinned =
	        window.feed()->history().pinned_stations();
	QCOMPARE(static_cast<int>(pinned.size()), 1);
	QCOMPARE(pinned.front().id, one.id);

	window.m_pin_box->setChecked(false);
	QCOMPARE(static_cast<int>(window.feed()->history().pinned_stations().size()),
	         0);
}

/*
 * A second station's pin, without watching it (sec 12.18.2). The second
 * station here was once pinned by editing the store, because the Pin box
 * answers only for the watched one. The dialog writes only what changed:
 * an OK over an untouched list must leave the watched station's pin and
 * every other alone.
 */
void test_window::a_station_not_watched_can_be_pinned() {
	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	bbq_station watched;
	watched.id = QStringLiteral("ITEST1");
	bbq_station other;
	other.id = QStringLiteral("ITEST2");
	QVERIFY(window.feed()->history().remember_station(watched));
	QVERIFY(window.feed()->history().remember_station(other));

	window.watch_station(watched.id);
	window.m_pin_box->setChecked(true);

	const auto pinned_ids = [&window]() {
		QStringList ids;
		for (const bbq_station &one : window.feed()->history().pinned_stations()) {
			ids << one.id;
		}
		ids.sort();
		return ids;
	};

	/* Untouched, OK changes nothing. */
	{
		std::unique_ptr<QDialog> dialog(window.make_pin_dialog());
		dialog->accept();
	}
	QCOMPARE(pinned_ids(), QStringList{watched.id});

	/* The other station, checked in the list, is pinned on OK. */
	{
		std::unique_ptr<QDialog> dialog(window.make_pin_dialog());
		QListWidget *list = dialog->findChild<QListWidget *>();
		QVERIFY(list);
		QCOMPARE(list->count(), 2);
		for (int i = 0; i < list->count(); ++i) {
			if (list->item(i)->data(Qt::UserRole).toString() == other.id) {
				list->item(i)->setCheckState(Qt::Checked);
			}
		}
		dialog->accept();
	}
	QCOMPARE(pinned_ids(), (QStringList{watched.id, other.id}));
	QCOMPARE(window.m_station_box->currentData().toString(), watched.id);

	/* Cancel writes nothing. */
	{
		std::unique_ptr<QDialog> dialog(window.make_pin_dialog());
		QListWidget *list = dialog->findChild<QListWidget *>();
		for (int i = 0; i < list->count(); ++i) {
			list->item(i)->setCheckState(Qt::Unchecked);
		}
		dialog->reject();
	}
	QCOMPARE(pinned_ids(), (QStringList{watched.id, other.id}));

	/* Unpinning the watched one from the list shows in its Pin box. */
	{
		std::unique_ptr<QDialog> dialog(window.make_pin_dialog());
		QListWidget *list = dialog->findChild<QListWidget *>();
		for (int i = 0; i < list->count(); ++i) {
			if (list->item(i)->data(Qt::UserRole).toString() == watched.id) {
				list->item(i)->setCheckState(Qt::Unchecked);
			}
		}
		dialog->accept();
	}
	QCOMPARE(pinned_ids(), QStringList{other.id});
	QVERIFY(!window.m_pin_box->isChecked());

	/* A finger has the whole row for a tick, and a screen reader, which
	 * only selects, turns it too, each tap once (sec 11.19). */
	const auto no_devices = qScopeGuard([]() { qtkit_set_finger(-1); });
	qtkit_set_finger(1);
	std::unique_ptr<QDialog> dialog(window.make_pin_dialog());
	dialog->resize(360, 400);
	dialog->show();
	QListWidget *list = dialog->findChild<QListWidget *>();
	QListWidgetItem *row = list->item(0);
	const Qt::CheckState first = row->checkState();
	const QRect where = list->visualItemRect(row);
	QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, where.center());
	QVERIFY2(row->checkState() != first, "a tap on the row did not turn its tick");
	QTest::mouseClick(list->viewport(), Qt::LeftButton, {},
	                  QPoint(where.left() + 8, where.center().y()));
	QVERIFY2(row->checkState() == first, "a tap on the tick turned it twice, or not");

	list->clearSelection();
	for (const bool turned : {true, false}) {
		list->selectionModel()->select(list->model()->index(0, 0), QItemSelectionModel::Select);
		QCoreApplication::processEvents();
		QCOMPARE(row->checkState() != first, turned);
	}
}

void test_window::a_warm_band_and_a_cold_one_read_differently() {
	/*
	 * The record line, which has never once been drawn (sec 14.11).
	 *
	 * Verification has been empty on every machine this has run on --
	 * a forecast is scored only after the hour it predicted has been
	 * observed -- so the code that reports a score has never had a
	 * score to report. This seeds one, which is the only way to look
	 * at it before the weather obliges.
	 *
	 * The pair is the test. A band that runs warm and one that runs
	 * cold are different problems, and the sign is the whole of what
	 * separates them, so a single case cannot ask the question: the
	 * cold one is right whatever the code does, because the minus
	 * comes from the number.
	 */
	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	/*
	 * A station id of its own. The configuration persists across cases
	 * in one process, and watch_station returns early when the station
	 * is already the configured one -- so reusing an id from an earlier
	 * case leaves this window's feed with no station at all, and the
	 * note comes back empty for a reason that has nothing to do with
	 * what is being asked.
	 */
	const QString station = QStringLiteral("ITESTNOTE");
	window.watch_station(station);

	const qint64 now = 1700000000;
	const qint64 when = now + 3600;

	bbq_composite composite;
	composite.set_series(bandful(bbq_band::hourly, now, 6));

	bbq_history &store = window.feed()->history();

	QVERIFY(store.set_verification(station, bbq_band::hourly,
	                               QStringLiteral("temperature"),
	                               bbq_lead_bucket::hour, 12, 1.2, 1.4, 1.6));

	const QString warm = window.verification_note(composite, when, now);
	QVERIFY2(warm.contains(QStringLiteral("+1.2")),
	         qPrintable(QStringLiteral("a warm band did not say so: %1")
	                            .arg(warm)));

	QVERIFY(store.set_verification(station, bbq_band::hourly,
	                               QStringLiteral("temperature"),
	                               bbq_lead_bucket::hour, 12, -1.2, 1.4, 1.6));

	const QString cold = window.verification_note(composite, when, now);
	QVERIFY2(cold.contains(QStringLiteral("-1.2")),
	         qPrintable(QStringLiteral("a cold band did not say so: %1")
	                            .arg(cold)));

	/* And the two must not read the same, which is the point. */
	QVERIFY2(warm != cold, "warm and cold produced the same record line");
}

void test_window::the_list_names_the_station_actually_being_read() {
	/*
	 * TWO PLACES ON ONE AXIS, in the control that names the place
	 * (sec 14.12).
	 *
	 * --station overrides the configuration for one run and
	 * deliberately does not write to it, so that trying a different
	 * station leaves the configured one alone. The list did not know
	 * that: it selected `bbq_settings::station()`, the configured one,
	 * while the feed read the override. Found in a rendered shot --
	 * the box said ISTOCK822 and every number beside it came from
	 * ISTOCK877.
	 */
	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	const QString configured = QStringLiteral("ITESTCONF");
	const QString override_id = QStringLiteral("ITESTOVER");

	for (const QString &id : {configured, override_id}) {
		bbq_station one;
		one.id = id;
		QVERIFY(window.feed()->history().remember_station(one));
	}

	/* What begin() does with an override: the feed is moved, the
	 * configuration is not. */
	bbq_settings::set_station(configured);
	window.feed()->set_station(override_id);

	window.refresh_station_list();

	QCOMPARE(window.m_station_box->currentData().toString(), override_id);
}

/*
 * Panning inside what is already loaded must not throw away the grilling
 * windows (sec 16.115).
 *
 * They are cached because scanning for them is linear in the composite's
 * span -- 195 ms over a year (sec 16.57) -- and set_composite is what
 * forgets them. The view_changed handler called it on every mouse move,
 * so the cache was emptied a frame before each read: measured on the
 * phone, 120 recomputes over 125 frames of a drag, 94% of the frame.
 *
 * The assertion is on the CACHE rather than on any drawing, because the
 * picture is identical either way -- which is exactly why this survived
 * being looked at.
 */
/*
 * The widget's picture, produced and inspected without a phone
 * (sec 16.119).
 *
 * Sec 16.109.3 recorded that this file's contents had no test at all,
 * because everything that made one sat inside Q_OS_ANDROID with the two
 * JNI calls. Only WHETHER to draw and WHAT SHAPE are Android's; posing,
 * rendering, the reading and the atomic rename are the same everywhere
 * and are the whole of what can be wrong with the picture.
 *
 * The properties asserted are the ones measured off the device in sec
 * 16.109.5, and they are a pair: the scrim must let the wallpaper
 * through, and the ground under the curve must not. Either alone is
 * satisfiable by a picture that fails the other.
 */
void test_window::the_widget_picture_can_be_made_without_a_device() {
	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	window.watch_station(QStringLiteral("ITESTWIDGET"));

	/*
	 * Anchored to NOW, because the poser follows the present -- the
	 * first version of this test used a fixed epoch in 2023 and produced
	 * a picture that was 98% scrim with the reading on it and no curve
	 * at all. Every assertion below passed on that, which is what makes
	 * the anchor part of the test rather than part of the setup.
	 */
	const qint64 base = QDateTime::currentSecsSinceEpoch() - 12 * 3600;

	/*
	 * With its ZONE set, which bandful does not do. Without one the
	 * graph has no time axis to draw against and renders an empty plot
	 * -- and the first version of this test did exactly that and passed.
	 */
	bbq_series band = bandful(bbq_band::hourly, base, 48);
	band.set_zone(bbq_utc());

	bbq_composite composite;
	composite.set_series(std::move(band));

	/*
	 * The view FIRST, then the data. set_view emits view_changed, whose
	 * handler asks the feed for the range and -- when the feed has
	 * nothing loaded, which is the case here -- pushes the feed's empty
	 * composite into the graph (sec 16.115). Done the other way round
	 * this test rendered "No forecast data yet" and still passed
	 * everything asserted below.
	 */
	window.m_graph->set_view(base, 24 * 3600);
	window.m_graph->set_composite(composite);

	const QSize shape(440, 190);
	const QString path = directory.filePath(QStringLiteral("widget.png"));

	QVERIFY2(bbq_render_widget_picture(window.m_graph, QStringLiteral("12"),
	                                   shape, path),
	         "the picture was not written");

	QImage picture(path);
	QVERIFY2(!picture.isNull(), "the file that landed is not an image");
	QCOMPARE(picture.size(), shape * window.m_graph->devicePixelRatioF());

	/*
	 * And the number as text beside it, for the widget to speak: an
	 * image's description cannot read the digits out of it (sec 16.126).
	 * With no reading -- the tray's "--" -- there is nothing to say and
	 * the file goes, so the widget falls back to describing the graph.
	 */
	{
		QFile spoken(bbq_widget_reading_path(path));
		QVERIFY2(spoken.open(QIODevice::ReadOnly), "no reading was written for the widget");
		QCOMPARE(spoken.readAll(), QByteArray("12"));
	}
	QVERIFY(bbq_render_widget_picture(window.m_graph, QStringLiteral("--"), shape, path));
	QVERIFY2(!QFile::exists(bbq_widget_reading_path(path)),
	         "a reading of nothing was left for the widget to say");
	QVERIFY(bbq_render_widget_picture(window.m_graph, QStringLiteral("12"), shape, path));
	QVERIFY(QFile::exists(bbq_widget_reading_path(path)));

	/*
	 * Drawn at the home screen's resolution when told it: the background
	 * fetch has no screen, and its pictures were a third of the pixels
	 * the open applet's had (sec 16.137).
	 */
	{
		const QString sharp = directory.filePath(QStringLiteral("sharp.png"));
		QVERIFY(bbq_render_widget_picture(window.m_graph, QStringLiteral("12"), shape,
		                                  sharp, 2.5));
		const QImage dense(sharp);
		QCOMPARE(dense.size(), QSize(1100, 475));
		const QImage enlarged = picture.scaled(dense.size(), Qt::IgnoreAspectRatio,
		                                       Qt::SmoothTransformation);
		QVERIFY2(dense.convertToFormat(QImage::Format_ARGB32) !=
		                 enlarged.convertToFormat(QImage::Format_ARGB32),
		         "the picture was enlarged and not drawn larger");
	}

	const QColor scrim =
	        bbq_widget_scrim(window.m_graph->palette_colours().background);

	/*
	 * Asked of the PICTURE, not of the colour the helper returns. The
	 * first version asserted scrim.alpha() < 255, which is a fact about
	 * bbq_widget_scrim and survives filling the image with anything at
	 * all -- proved by filling it opaque, which it passed.
	 */
	const QColor ground = bbq_widget_worst_ground(scrim);

	int translucent = 0;
	int opaque_not_reading = 0;

	for (int y = 0; y < picture.height(); ++y) {
		for (int x = 0; x < picture.width(); ++x) {
			const QColor here = picture.pixelColor(x, y);

			if (here.alpha() < 255) {
				++translucent;
			} else if (here.rgb() == ground.rgb()) {
				/* The curve's own ground, put there by the halo. */
				++opaque_not_reading;
			}
		}
	}

	QVERIFY2(translucent > picture.width() * picture.height() / 4,
	         qPrintable(QStringLiteral("only %1 translucent pixel(s) of %2: "
	                                   "no wallpaper could show through")
	                            .arg(translucent)
	                            .arg(picture.width() * picture.height())));

	/*
	 * And the curve's own ground is opaque where it was drawn: it is
	 * what the contrast clamp measured against, so a translucent one
	 * would put the curve on a colour nobody chose, which is the whole
	 * reason sec 16.32 draws a halo. Counted excluding the reading's
	 * halo, because that is opaque too and would otherwise answer this
	 * question for it -- as it did, until a picture with no curve in it
	 * passed this assertion.
	 */
	QVERIFY2(opaque_not_reading > 200,
	         qPrintable(QStringLiteral("only %1 pixel(s) of the ground "
	                                   "colour %2: the curve was drawn with "
	                                   "no ground of its own")
	                            .arg(opaque_not_reading)
	                            .arg(ground.name())));

	/*
	 * AND THE READING IS ON IT. That number is drawn after the render,
	 * over the top, and is the one thing in this file no other test can
	 * see -- the poser does not put it there and the graph knows nothing
	 * about it. Its halo is near-white and nothing else in the picture
	 * is, so counting that colour asks exactly this question.
	 */
	int reading_halo_pixels = 0;

	for (int y = 0; y < picture.height(); ++y) {
		for (int x = 0; x < picture.width(); ++x) {
			const QColor here = picture.pixelColor(x, y);

			if (here.red() > 0xe0 && here.green() > 0xe0 &&
			    here.blue() > 0xe0 && here.alpha() == 255) {
				++reading_halo_pixels;
			}
		}
	}

	QVERIFY2(reading_halo_pixels > 100,
	         qPrintable(QStringLiteral("only %1 near-white pixel(s): the "
	                                   "reading was not drawn onto the "
	                                   "picture")
	                            .arg(reading_halo_pixels)));
}

void test_window::a_pan_inside_the_loaded_range_keeps_the_window_cache() {
	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	window.watch_station(QStringLiteral("ITESTCACHE"));

	const qint64 base = 1700000000;
	bbq_composite composite;
	composite.set_series(bandful(bbq_band::hourly, base, 48));
	window.m_graph->set_composite(composite);

	window.m_graph->resize(900, 400);
	window.m_graph->grab();
	window.m_graph->set_view(base, 24 * 3600);

	/* Fill the cache, the way a paint would. */
	window.m_graph->grill_windows();
	QVERIFY2(window.m_graph->m_windows_valid,
	         "the cache did not fill, so the test below cannot tell a kept "
	         "cache from one that was never there");

	/*
	 * A drag's worth of view changes, each one small and well inside
	 * what the feed has in memory.
	 */
	for (int step = 1; step <= 12; ++step) {
		window.m_graph->set_view(base + step * 60, 24 * 3600);
		QVERIFY2(window.m_graph->m_windows_valid,
		         qPrintable(QStringLiteral("the grilling windows were "
		                                   "forgotten on pan %1 of 12, "
		                                   "inside the loaded range")
		                            .arg(step)));
	}

	/*
	 * AND THE OTHER HALF OF THE PARTITION, which is the half that keeps
	 * this test honest. Everything above passes just as well if the feed
	 * simply answers "nothing was read" for ever -- at which point the
	 * graph never loads anything again and shows a frozen picture, which
	 * is far worse than the cost this saves.
	 *
	 * So a pan OUT of the loaded range must still push a composite
	 * through, and forgetting the windows is how that is visible from
	 * here.
	 */
	window.m_graph->set_view(base + 90 * 24 * 3600, 24 * 3600);
	QVERIFY2(!window.m_graph->m_windows_valid,
	         "a pan far outside the loaded range did not reload, so the "
	         "graph would go on showing what it already had");
}

void test_window::the_view_still_pans_and_zooms_through_the_window() {
	/*
	 * Panning and zooming with the WHOLE window wired up.
	 *
	 * test_view drives the same gestures against a bare graph and has
	 * always passed, which says the arithmetic is right and nothing
	 * about what happens when the handlers are connected: every
	 * view_changed runs set_view_range, pushes a composite back into
	 * the graph and recomputes the corrected overlay, and any of those
	 * could undo the movement that caused them.
	 */
	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	window.watch_station(QStringLiteral("ITESTPAN"));

	const qint64 base = 1700000000;
	bbq_composite composite;
	composite.set_series(bandful(bbq_band::hourly, base, 48));
	window.m_graph->set_composite(composite);

	/* The handlers need a plot rectangle, which is decided while
	 * painting: grabbing forces one without a window manager. */
	window.m_graph->resize(900, 400);
	window.m_graph->grab();
	window.m_graph->set_view(base, 24 * 3600);

	const qint64 before_from = window.m_graph->view_from_utc();
	const qint64 before_span = window.m_graph->view_span_s();

	const double x = window.m_graph->width() / 2.0;
	QMouseEvent press(QEvent::MouseButtonPress, QPointF(x, 100.0),
	                  QPointF(x, 100.0), Qt::LeftButton, Qt::LeftButton,
	                  Qt::NoModifier);
	QApplication::sendEvent(window.m_graph, &press);

	QMouseEvent move(QEvent::MouseMove, QPointF(x + 150.0, 100.0),
	                 QPointF(x + 150.0, 100.0), Qt::NoButton, Qt::LeftButton,
	                 Qt::NoModifier);
	QApplication::sendEvent(window.m_graph, &move);

	QMouseEvent release(QEvent::MouseButtonRelease, QPointF(x + 150.0, 100.0),
	                    QPointF(x + 150.0, 100.0), Qt::LeftButton,
	                    Qt::NoButton, Qt::NoModifier);
	QApplication::sendEvent(window.m_graph, &release);

	QVERIFY2(window.m_graph->view_from_utc() != before_from,
	         "a drag through the wired window did not move the view");
	QCOMPARE(window.m_graph->view_span_s(), before_span);

	const qint64 dragged_from = window.m_graph->view_from_utc();

	QWheelEvent zoom(QPointF(x, 100.0), window.m_graph->mapToGlobal(
	                                            QPoint(int(x), 100)),
	                 QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
	                 Qt::NoModifier, Qt::NoScrollPhase, false);
	QApplication::sendEvent(window.m_graph, &zoom);

	QVERIFY2(window.m_graph->view_span_s() != before_span,
	         "a wheel through the wired window did not change the zoom");
	Q_UNUSED(dragged_from);
}

/*
 * TURNING THE PHONE AND OPENING THE FOLD ARE ONE EVENT, and neither may
 * cost anything that was on screen (project.md sec 10).
 *
 * AndroidManifest.xml declares orientation, screenSize, screenLayout,
 * smallestScreenSize and density in configChanges, so Android resizes
 * the window rather than destroying and recreating the activity. That
 * is what keeps the state safe, and it is also what makes this testable
 * by handing a desktop window the four sizes: a window that changed
 * shape is the whole of what the app ever sees.
 *
 * The risk is local and it is in set_layout, which deletes the
 * controls' LAYOUT and relies on the widgets being held separately in
 * m_control_items. A tidy-up that rebuilt them instead would pass every
 * other test in this binary and silently clear the drop-downs every
 * time somebody turned the phone -- so the assertion here is on the
 * widget POINTERS, and the values are only the reason for caring.
 *
 * The four sizes are a foldable's, in dp: 360x800 and 800x360 folded,
 * 674x841 and 841x674 open. 674 is wide by the 600dp rule even though
 * it is taller than it is wide, which is the case an aspect-ratio test
 * would get wrong.
 *
 * THIS TEST CANNOT PASS WITHOUT DOING SOMETHING: it asserts that the
 * control shape actually changes, so a resize that never reached the
 * window fails here rather than reporting that nothing was lost.
 */
void test_window::turning_and_unfolding_the_device_keeps_what_was_on_screen() {
	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	window.watch_station(QStringLiteral("ITESTROT"));

	/*
	 * Mobile, deliberately. The desktop shape is never stacked, so a
	 * desktop-layout run would turn the window through four sizes and
	 * assert that nothing changed, having changed nothing.
	 */
	window.set_layout(bbq_layout::mobile);

	const qint64 base = 1700000000;
	bbq_composite composite;
	composite.set_series(bandful(bbq_band::hourly, base, 48));
	window.m_graph->set_composite(composite);

	/*
	 * Android hands a window its size; it does not ask. A desktop Qt
	 * window refuses to go below its layout's minimum, and the WIDE
	 * row's minimum is about 1660 logical pixels -- so without this the
	 * window stays 1662 wide however small a phone it is pretending to
	 * be, and every assertion below would be about a desktop. Measured:
	 * the first version of this test failed with "the window is
	 * 1662x800".
	 */
	if (window.layout() != nullptr) {
		window.layout()->setSizeConstraint(QLayout::SetNoConstraint);
	}
	window.setMinimumSize(0, 0);

	window.resize(360, 800);
	window.show();
	QVERIFY(QTest::qWaitForWindowExposed(&window));
	QCoreApplication::processEvents();
	QCOMPARE(window.width(), 360);

	/* The plot rectangle is decided while painting; grab forces one. */
	window.m_graph->grab();
	window.m_graph->set_view(base, 24 * 3600);

	/* Two settings the user chose, each with a control that reports it. */
	window.set_smoothing(3600);
	window.set_interpolation(bbq_interpolation::linear);

	const QList<QWidget *> items = window.m_control_items;
	QVERIFY2(!items.isEmpty(), "no controls to lose");
	QVERIFY2(!window.m_wide_controls,
	         qPrintable(QStringLiteral("a folded portrait phone must stack its "
	                                   "controls; the window is %1x%2")
	                            .arg(window.width())
	                            .arg(window.height())));

	QComboBox *const smoothing = window.m_smoothing_box;
	QComboBox *const method = window.m_method_box;
	QComboBox *const station = window.m_station_box;

	const qint64 from = window.m_graph->view_from_utc();
	const qint64 span = window.m_graph->view_span_s();
	const QString named = station->currentText();

	struct shape {
		int width;
		int height;
		bool wide;
		const char *what;
	};
	const shape shapes[] = {
		{ 800, 360, true,  "folded, turned sideways" },
		{ 674, 841, true,  "unfolded, held upright" },
		{ 841, 674, true,  "unfolded, turned sideways" },
		{ 360, 800, false, "folded again, back upright" },
	};

	for (const shape &next : shapes) {
		window.resize(next.width, next.height);
		QTest::qWait(20);

		QVERIFY2(window.m_wide_controls == next.wide,
		         qPrintable(QStringLiteral("%1: asked for %2x%3, the window is "
		                                   "%4x%5, wide=%6 wanted %7")
		                            .arg(QString::fromUtf8(next.what))
		                            .arg(next.width)
		                            .arg(next.height)
		                            .arg(window.width())
		                            .arg(window.height())
		                            .arg(window.m_wide_controls)
		                            .arg(next.wide)));

		QVERIFY2(window.m_control_items == items,
		         qPrintable(QStringLiteral("the controls were rebuilt at %1")
		                            .arg(QString::fromUtf8(next.what))));
		QCOMPARE(window.m_smoothing_box, smoothing);
		QCOMPARE(window.m_method_box, method);
		QCOMPARE(window.m_station_box, station);

		QCOMPARE(window.m_graph->smoothing(), 3600);
		QVERIFY(window.m_graph->interpolation() == bbq_interpolation::linear);
		QCOMPARE(smoothing->currentData().toInt(), 3600);
		QCOMPARE(station->currentText(), named);

		QCOMPARE(window.m_graph->view_from_utc(), from);
		QCOMPARE(window.m_graph->view_span_s(), span);
	}
}

void test_window::the_record_line_reports_the_verdict_too() {
	/*
	 * A MEASUREMENT NOTHING DISPLAYS IS THE SAME FAULT AGAIN
	 * (sec 12.20).
	 *
	 * The verdict's record was added to the store in the same hour this
	 * test was written, and the readout showed temperature and rain and
	 * not it -- which is precisely the shape of defect this project has
	 * spent a session finding. Seeded, because the weather takes days
	 * to supply one and sec 14.11 is what happens when a display path
	 * is never exercised.
	 */
	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	const QString station = QStringLiteral("ITESTVERDICT");
	window.watch_station(station);

	const qint64 now = 1700000000;
	const qint64 when = now + 3600;

	bbq_composite composite;
	composite.set_series(bandful(bbq_band::hourly, now, 6));

	bbq_history &store = window.feed()->history();
	QVERIFY(store.set_verification(station, bbq_band::hourly,
	                               QStringLiteral("grill"),
	                               bbq_lead_bucket::hour, 12, -0.3, 0.42, 0.5));

	const QString note = window.verification_note(composite, when, now);

	QVERIFY2(note.contains(QStringLiteral("verdict")),
	         qPrintable(QStringLiteral("the verdict is measured and not "
	                                   "shown: %1").arg(note)));
	QVERIFY2(note.contains(QStringLiteral("0.42")),
	         qPrintable(QStringLiteral("the verdict's error is not in the "
	                                   "line: %1").arg(note)));
}

void test_window::a_fix_from_where_discovery_already_ran_is_not_sent_to_it() {
	/*
	 * THE WIRING OF THE GATE, WHICH NOTHING ELSE GUARDS (sec 15.7.4).
	 *
	 * The feed's own tests prove discover_stations_if_moved declines a
	 * fix that has not moved. They say nothing about whether the window
	 * ASKS it -- and the window is the only caller, so a revert to the
	 * ungated discover_stations_at would leave every one of them green
	 * while the defect came straight back. A correct function nothing
	 * calls is the shape this exists to refuse.
	 *
	 * The locator's signal is emitted directly rather than by asking for
	 * a real fix: what is under test is what the window does with an
	 * answer, and a headless run has no positioning source to give one.
	 */
	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	QVERIFY(window.feed()->history().set_discovery_origin(59.3293, 18.0686,
	                                                      QDateTime::currentSecsSinceEpoch()));

	QVERIFY2(!window.feed()->is_busy(),
	         "the fixture itself left a request outstanding");

	/* The same place discovery already ran from. */
	emit window.m_locator->located(59.3293, 18.0686);

	QVERIFY2(!window.feed()->is_busy(),
	         "the window sent an unmoved fix to discovery anyway");
}

void test_window::a_wrapping_row_asks_its_height_at_its_own_preferred_width() {
	/*
	 * THE DEFECT THIS LAYOUT SHIPPED WITH, FOR ABOUT AN HOUR
	 * (project.md sec 16.10).
	 *
	 * QWidget::sizeHint defers to QLayout::totalSizeHint, and for a
	 * height-for-width layout that asks heightForWidth(sizeHint().
	 * width()). The first version returned minimumSize() as its
	 * sizeHint -- the width of the widest single item -- so the height
	 * came back as every item on a line of its own, and the pane
	 * demanded that at EVERY width. It sat mostly empty with a
	 * scrollbar while the row inside it fitted comfortably on one line.
	 *
	 * Asserted as the relationship rather than as pixel counts: at its
	 * own preferred width a wrapping row is one row, and its minimum
	 * width is smaller than that or it could never wrap at all.
	 */
	QWidget host;
	qtkit_flow_layout *row = new qtkit_flow_layout(&host, 0, 6, 6);

	for (int i = 0; i < 8; ++i) {
		QLabel *item = new QLabel(QStringLiteral("control %1").arg(i), &host);
		item->setFixedSize(90, 24);
		row->addWidget(item);
	}

	const QSize preferred = row->sizeHint();

	QVERIFY2(row->heightForWidth(preferred.width()) <= 24 + 2,
	         "at its preferred width the row is taller than one row");

	QVERIFY2(row->minimumSize().width() < preferred.width(),
	         "the row cannot shrink, so it can never wrap");

	/*
	 * And it must actually wrap, or the whole exercise buys nothing:
	 * half the width is more than one row and less than eight.
	 */
	const int narrow = row->heightForWidth(preferred.width() / 2);
	QVERIFY2(narrow > 24 + 2, "the row did not wrap when halved");
	QVERIFY2(narrow < 8 * (24 + 6), "the row wrapped every item onto its own line");
}

void test_window::an_unscored_lead_does_not_claim_the_archive_is_empty() {
	/*
	 * TWO DIFFERENT STATES THAT READ THE SAME (project.md sec 16.14).
	 *
	 * The record describes the band and lead of the WINDOW being shown,
	 * so an empty answer means empty at that lead. It said "none yet",
	 * whose own comment justified it as "nothing has been checked yet"
	 * -- and on a phone with 500 samples banked at other leads that was
	 * simply false. A reader wondering whether the archive was doing
	 * anything was told it was not.
	 *
	 * A fresh install and a lead that has not come round yet are
	 * opposite answers to that question and must not share a sentence.
	 */
	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	const QString station = QStringLiteral("ITESTLEAD");
	window.watch_station(station);

	const qint64 now = 1700000000;
	const qint64 when = now + 3600;

	bbq_composite composite;
	composite.set_series(bandful(bbq_band::hourly, now, 6));

	/* Nothing scored at all: the fresh install, and it says so. */
	const QString fresh = window.verification_note(composite, when, now);
	QVERIFY2(fresh.contains(QStringLiteral("none yet")),
	         qPrintable(QStringLiteral("a fresh store should say none yet: "
	                                   "%1").arg(fresh)));

	/*
	 * Now score something at a DIFFERENT lead. The window still asks
	 * about the hour bucket and still finds nothing there, but the
	 * archive is plainly working and the line must not deny it.
	 */
	bbq_history &store = window.feed()->history();
	QVERIFY(store.set_verification(station, bbq_band::hourly,
	                               QStringLiteral("temperature"),
	                               bbq_lead_bucket::four_days,
	                               40, -0.2, 0.9, 1.1));

	const QString elsewhere = window.verification_note(composite, when, now);

	QVERIFY2(!elsewhere.contains(QStringLiteral("none yet")),
	         qPrintable(QStringLiteral("500 samples banked and the line "
	                                   "still claims none yet: %1")
	                            .arg(elsewhere)));
	QVERIFY2(elsewhere.contains(QStringLiteral("1h")),
	         qPrintable(QStringLiteral("the line does not name the lead it "
	                                   "has nothing for: %1").arg(elsewhere)));
}

/*
 * A phone's "Font size" goes to twice the usual (sec 11.21). The graph's rows
 * were 14 pixels whatever the font, which cut each label in half, and the
 * fields' own least widths took the controls past the screen.
 */
void test_window::text_twice_the_size_is_cut_nowhere() {
	const QFont usual = QApplication::font();
	const auto put_back = qScopeGuard([usual]() { QApplication::setFont(usual); });
	QFont large = usual;
	large.setPixelSize(28);
	QApplication::setFont(large);
	/* A phone's: its controls are a finger's height, and taller. */
	const auto no_devices = qScopeGuard([]() {
		qtkit_set_touch(false);
		qtkit_set_finger(-1);
	});
	qtkit_set_finger(1);

	bbq_main_window window;
	window.set_layout(bbq_layout::mobile);
	window.resize(360, 640);
	window.show();
	QVERIFY(QTest::qWaitForWindowExposed(&window));
	QCoreApplication::processEvents();

	bbq_forecast_graph *graph = window.graph();
	graph->grab();
	const int under = graph->height() - graph->plot_rect().bottom();
	const int needed = bbq_metrics_for(bbq_layout::mobile).ribbon_height +
	                   QFontMetrics(graph->font()).height();
	QVERIFY2(under >= needed, qPrintable(QStringLiteral("%1 px under the plot for %2")
	                                             .arg(under).arg(needed)));

	/* Waited for: the scroll bar's coming lays the controls out again. */
	QString past;
	const auto all_inside = [&window, &past]() {
		const int across = window.m_control_scroll->viewport()->width();
		past.clear();
		for (QWidget *item : window.m_control_items) {
			const int right = item->mapTo(window.m_controls, QPoint(item->width(), 0)).x();
			if (right > across) {
				past = QStringLiteral("a %1 ends at %2 of %3")
				               .arg(QString::fromLatin1(item->metaObject()->className()))
				               .arg(right).arg(across);
			}
		}
		return past.isEmpty();
	};
	QVERIFY2(QTest::qWaitFor(all_inside, 3000), qPrintable(past));

	/*
	 * The two lines between the graph and the controls wrap, and each is
	 * given the height of all its lines. A size policy set after the wrap
	 * dropped the flag that asks a label its height at its width, so at
	 * twice the size "Never updated   missing: ..." had a line and a half
	 * of three (hull API 36, 2026-12-24). As the window first made says
	 * them; the verdict need not wrap.
	 */
	QString short_line;
	const auto all_lines_shown = [&window, &short_line]() {
		short_line.clear();
		for (const QLabel *line : {window.m_freshness_label, window.m_verdict}) {
			const int wanted = line->heightForWidth(line->width());
			/* Asked something: more than one line, at a width it has. */
			if (wanted < 2 * line->fontMetrics().height()) {
				short_line = QStringLiteral("\"%1\" wants %2 px at %3, one line or none")
				                     .arg(line->text()).arg(wanted).arg(line->width());
			} else if (line->height() < wanted) {
				short_line = QStringLiteral("%1 px of %2 for \"%3\"")
				                     .arg(line->height()).arg(wanted).arg(line->text());
			}
		}
		return short_line.isEmpty();
	};
	QVERIFY2(QTest::qWaitFor(all_lines_shown, 3000), qPrintable(short_line));

	std::unique_ptr<QDialog> dialog(window.make_grill_dialog());
	dialog->show();
	QVERIFY(QTest::qWaitForWindowExposed(dialog.get()));
	QVERIFY2(dialog->width() <= 360 && dialog->height() <= 640,
	         qPrintable(QStringLiteral("the grilling dialog is %1 by %2")
	                            .arg(dialog->width()).arg(dialog->height())));
	for (const QPushButton *button : dialog->findChildren<QPushButton *>()) {
		const QRect at(button->mapTo(dialog.get(), QPoint()), button->size());
		QVERIFY2(dialog->rect().contains(at), qPrintable(button->text()));
	}
}

/*
 * The desktop's file is the choice and its only copy (sec 4.6): written with
 * no window asked for, and read again each time the menu opens.
 */
void test_window::the_tray_menu_starts_it_at_the_login() {
	QTemporaryDir home;
	QVERIFY(home.isValid());
	const QByteArray before = qgetenv("XDG_CONFIG_HOME");
	qputenv("XDG_CONFIG_HOME", home.path().toLocal8Bit());
	const auto put_back = qScopeGuard([before]() {
		if (before.isEmpty()) {
			qunsetenv("XDG_CONFIG_HOME");
		} else {
			qputenv("XDG_CONFIG_HOME", before);
		}
	});
	const QString path = home.path() + QStringLiteral("/autostart/se.vibes.bbq-predictor.desktop");

	bbq_tray_icon tray;
	QAction *login = nullptr;
	for (QAction *action : tray.contextMenu()->actions()) {
		if (action->isCheckable()) {
			login = action;
		}
	}
	QVERIFY(login != nullptr);
	QVERIFY(!login->isChecked());
	QVERIFY2(!QFile::exists(path), "nobody has chosen, and it was written");

	login->trigger();
	QVERIFY(login->isChecked());
	QFile file(path);
	QVERIFY(file.open(QIODevice::ReadWrite | QIODevice::Text));
	const QByteArray text = file.readAll();
	QVERIFY2(text.contains(" --in-tray\n"), text.constData());

	/* Off in the desktop's own dialog, with this menu made already. */
	file.write("Hidden=true\n");
	file.close();
	emit tray.contextMenu()->aboutToShow();
	QVERIFY(!login->isChecked());

	login->trigger();
	QVERIFY(login->isChecked());
	login->trigger();
	QVERIFY(!QFile::exists(path));
}

void test_window::the_tray_says_how_old_its_reading_is() {
	/*
	 * THE TRAY HAD NO TEST AT ALL (project.md sec 16.17).
	 *
	 * It is glanced at rather than read, which its own comment gives as
	 * the reason it is the likelier place for a stale number to be
	 * believed. Colour alone is a claim only somebody who already knows
	 * the convention can read, so staleness is said in words too -- and
	 * nothing checked that it was.
	 *
	 * Asserted on the tooltip rather than the icon: the words are what
	 * carry the meaning, and a rendered glyph would be pinned to a font.
	 */
	bbq_tray_icon tray;

	const qint64 now = QDateTime::currentSecsSinceEpoch();

	/* Never fetched: not old, unknown, and they must not read the same. */
	bbq_composite empty;
	tray.show_state(empty, QString());
	QVERIFY2(tray.toolTip().contains(QStringLiteral("Never updated")),
	         qPrintable(QStringLiteral("a tray that has never fetched should "
	                                   "say so: %1").arg(tray.toolTip())));

	/* Fetched a moment ago: an age, and no claim of staleness. */
	bbq_series fresh = bandful(bbq_band::observed, now - 3600, 4);
	fresh.set_fetched_utc(now - 300);

	bbq_composite recent;
	recent.set_series(fresh);
	tray.show_state(recent, QString());

	QVERIFY2(!tray.toolTip().contains(QStringLiteral("STALE")),
	         qPrintable(QStringLiteral("five minutes old is not stale: %1")
	                            .arg(tray.toolTip())));
	QVERIFY2(tray.toolTip().contains(QStringLiteral("min old")),
	         qPrintable(QStringLiteral("the tray does not say how old its "
	                                   "reading is: %1").arg(tray.toolTip())));

	/*
	 * And past the threshold it is said in words. Three hours against a
	 * two-hour floor: comfortably over, so the test is not measuring
	 * the boundary by accident.
	 */
	bbq_series old = bandful(bbq_band::observed, now - 3600, 4);
	old.set_fetched_utc(now - 3 * 3600);

	bbq_composite stale;
	stale.set_series(old);
	tray.show_state(stale, QString());

	QVERIFY2(tray.toolTip().contains(QStringLiteral("STALE")),
	         qPrintable(QStringLiteral("three hours old and the tray does not "
	                                   "say stale: %1").arg(tray.toolTip())));
}

/*
 * The tray's label is the home-screen widget's reading as well, and it
 * said "-0" a hair under freezing (bbq_format_temperature).
 */
/*
 * Each label sat beside its control and named nothing, so a screen reader
 * announced "combo box, Auto" with nothing to say what it chose (sec
 * 16.128). On Linux Qt gives a combo box its current text as its NAME and
 * carries the label as a LABELLED-BY relation, which is what AT-SPI hands
 * Orca -- so the relation is what is asked of the accessibility layer
 * here, not the buddy pointer Qt could ignore without this noticing.
 */
void test_window::every_labelled_control_is_named_by_its_label() {
	bbq_main_window window;

	QList<QPair<QWidget *, QString>> controls;
	controls.append({window.m_station_box, QStringLiteral("Station:")});
	controls.append({window.m_method_box, QStringLiteral("Interpolation:")});
	controls.append({window.m_smoothing_box, QStringLiteral("Rounding:")});
	controls.append({window.m_layout_box, QStringLiteral("Layout:")});
	controls.append({window.m_theme_box, QStringLiteral("Theme:")});
	for (const auto &[control, wanted] : controls) {
		QAccessibleInterface *spoken = QAccessible::queryAccessibleInterface(control);
		QVERIFY(spoken != nullptr);
		QStringList labels;
		for (const auto &relation : spoken->relations(QAccessible::Label)) {
			labels << relation.first->text(QAccessible::Name);
		}
		QVERIFY2(labels.contains(wanted),
		         qPrintable(QStringLiteral("%1 is labelled by [%2]")
		                            .arg(wanted, labels.join(QStringLiteral(", ")))));
	}

	/* Every label that names a control, slider or drop-down alike, has one. */
	int buddies = 0;
	for (QLabel *label : window.findChildren<QLabel *>()) {
		if (label->text().endsWith(QLatin1Char(':'))) {
			QVERIFY2(label->buddy() != nullptr, qPrintable(label->text()));
			++buddies;
		}
	}
	QCOMPARE(buddies, 6);

	/* The slider is not its label's sibling, so Qt alone leaves it nameless. */
	for (QSlider *slider : window.findChildren<QSlider *>()) {
		QAccessibleInterface *spoken = QAccessible::queryAccessibleInterface(slider);
		QVERIFY(spoken != nullptr);
		QCOMPARE(spoken->text(QAccessible::Name), QStringLiteral("Steady scale"));
	}
}

/*
 * Android's bridge speaks a node as its name, then ", " and its
 * description (Qt's descriptionForInterface), and Qt names a combo box by
 * its current text on every Unix. So TalkBack heard "Akima" and never
 * which setting it was (sec 16.133). Built here as the bridge builds it,
 * from the same accessible interface.
 */
void test_window::a_drop_down_says_its_label_where_android_reads_it() {
	const auto spoken = [](QWidget *widget) {
		QAccessibleInterface *iface = QAccessible::queryAccessibleInterface(widget);
		QString said = iface->text(QAccessible::Name);
		const QString description = iface->text(QAccessible::Description);
		if (!description.isEmpty()) {
			said += (said.isEmpty() ? QString() : QStringLiteral(", ")) + description;
		}
		return said;
	};

	QComboBox bare;
	bare.addItem(QStringLiteral("Akima"));
	QCOMPARE(spoken(&bare), QStringLiteral("Akima"));

	/* As on a phone, where qtkit_combo_box describes itself by its label
	 * as it is shown; on a desktop Orca reads the buddy, and would hear
	 * the label twice. */
	const bool was_in_window = qtkit_in_window();
	const auto as_before = qScopeGuard([was_in_window]() { qtkit_set_in_window(was_in_window); });
	qtkit_set_in_window(true);
	QWidget form;
	QLabel *named = new QLabel(QStringLiteral("Interpolation:"), &form);
	qtkit_combo_box *labelled = new qtkit_combo_box(&form);
	labelled->addItem(QStringLiteral("Akima"));
	named->setBuddy(labelled);
	form.show();
	QCOMPARE(spoken(labelled), QStringLiteral("Akima, Interpolation"));
}

void test_window::the_tray_says_nought_not_minus_nought() {
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	bbq_sample sample;
	sample.start_utc = now - 1800;
	sample.duration_s = 3600;
	sample.temperature = -0.3;
	bbq_series hourly(bbq_band::hourly, QStringLiteral("test"));
	hourly.set_samples({sample});
	bbq_composite composite;
	composite.set_series(std::move(hourly));

	QCOMPARE(bbq_tray_icon::reading_label(composite), QStringLiteral("0"));
}

void test_window::the_tray_reads_the_owner_of_now_not_the_finest_band() {
	/*
	 * WHICH BAND THE TRAY CREDITS (sec 3.18.1, sec 16.17).
	 *
	 * Radar carries no temperature after its first step. It outranks
	 * every FORECAST band at 250 but not the observed band at 300, so it
	 * wins `now` only once the observed band's last measurement has
	 * ended -- which depends on how long ago the station reported, and
	 * is why the original fault could not be reproduced on demand.
	 *
	 * WHAT IT COSTS TODAY IS THE ATTRIBUTION, not the reading. The
	 * temperature comes from resolved_at, which is band-agnostic, so it
	 * appears either way; what changes is the band named beside it. With
	 * radar owning the instant the tray says the reading came from a
	 * band that has no temperature in it, which is a false statement
	 * about where a number came from.
	 *
	 * TWO EARLIER FIXTURES DID NOT REACH THIS, and both passed against
	 * the broken code. The first gave observed samples covering now, so
	 * observed won at 300 either way. The second reached the right
	 * branch and asserted on the reading rather than the attribution,
	 * which is the half that does not change. Sabotage said so both
	 * times; reading owner_at and the priorities is what fixed it.
	 *
	 * So: observed STOPS half an hour ago, radar covers now with rain
	 * and no temperature, and an hourly band covers now with one.
	 */
	bbq_tray_icon tray;
	const qint64 now = QDateTime::currentSecsSinceEpoch();

	/* Observed, ended: the station reported and then stopped. */
	std::vector<bbq_sample> past;
	for (int i = 0; i < 4; ++i) {
		bbq_sample sample;
		sample.start_utc = now - 3600 + i * 300;
		sample.duration_s = 300;
		sample.temperature = 14.0;
		past.push_back(sample);
	}

	bbq_series measured(bbq_band::observed, QStringLiteral("wunderground"));
	measured.set_samples(past);
	measured.set_fetched_utc(now - 120);

	/* Radar over now, rain only, as the real band is past its first step. */
	std::vector<bbq_sample> drops;
	for (int i = 0; i < 6; ++i) {
		bbq_sample sample;
		sample.start_utc = now - 600 + i * 300;
		sample.duration_s = 300;
		sample.precip_rate = 0.4;
		drops.push_back(sample);
	}

	bbq_series radar(bbq_band::nowcast_fine, QStringLiteral("met.no"));
	radar.set_samples(drops);
	radar.set_fetched_utc(now - 120);

	/* And a forecast band over now that does have a temperature. */
	bbq_series hourly = bandful(bbq_band::hourly, now - 1800, 6);
	hourly.set_fetched_utc(now - 120);

	bbq_composite all;
	all.set_series(measured);
	all.set_series(radar);
	all.set_series(hourly);

	tray.show_state(all, QString());

	const QString tip = tray.toolTip();

	QVERIFY2(tip.contains(QStringLiteral(" C from ")),
	         qPrintable(QStringLiteral("the tray does not name the band its "
	                                   "reading came from: %1").arg(tip)));

	/*
	 * The discriminating assertion, and the only one here that separates
	 * the fixed code from the broken: radar has no temperature at this
	 * instant, so crediting it is a false statement about where the
	 * number came from.
	 */
	QVERIFY2(!tip.contains(QStringLiteral("from radar")),
	         qPrintable(QStringLiteral("the tray credits radar, which "
	                                   "carries no temperature here: %1")
	                            .arg(tip)));
	QVERIFY2(tip.contains(QStringLiteral("from hourly")),
	         qPrintable(QStringLiteral("the tray does not credit the band "
	                                   "that supplied the reading: %1")
	                            .arg(tip)));
}

void test_window::a_dry_spell_is_not_a_rain_forecast_with_no_skill() {
	/*
	 * A NUMBER THAT IS UNDEFINED MUST NOT PRINT AS A VERDICT
	 * (project.md sec 16.19).
	 *
	 * Brier skill is measured against always predicting the observed
	 * base rate. With no rain observed at all that baseline scores a
	 * perfect zero: there is nothing to be better than, and the
	 * quantity is undefined rather than bad. skill() answers 0.0 to
	 * avoid dividing by it, which printed as "rain skill 0.00" -- the
	 * sentence for a forecast no better than knowing nothing, earned by
	 * a band that correctly said it would stay dry every time.
	 *
	 * Rare until sec 16.12 began scoring rain through dry spells, and
	 * routine after it. This is a defect that the same evening's fix
	 * created, which is the reason it is tested rather than reasoned
	 * about.
	 */
	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	const QString station = QStringLiteral("ITESTDRY");
	window.watch_station(station);

	const qint64 now = 1700000000;
	const qint64 when = now + 3600;

	bbq_composite composite;
	composite.set_series(bandful(bbq_band::hourly, now, 6));

	bbq_history &store = window.feed()->history();

	/*
	 * Forty scored pairings and not a drop: base rate zero, so the
	 * baseline is zero and the skill is undefined.
	 */
	QVERIFY(store.set_reliability(station, bbq_band::hourly,
	                              bbq_lead_bucket::hour, 0, 40, 0, 1.2));

	const QString dry = window.verification_note(composite, when, now);

	QVERIFY2(!dry.contains(QStringLiteral("rain skill")),
	         qPrintable(QStringLiteral("an undefined skill is printed as a "
	                                   "verdict: %1").arg(dry)));
	QVERIFY2(dry.contains(QStringLiteral("no rain in 40")),
	         qPrintable(QStringLiteral("the dry spell is not said: %1")
	                            .arg(dry)));

	/*
	 * And with rain observed the skill is a real number again, so the
	 * fix does not simply suppress the quantity.
	 */
	QVERIFY(store.set_reliability(station, bbq_band::hourly,
	                              bbq_lead_bucket::hour, 0, 40, 10, 1.2));

	const QString wet = window.verification_note(composite, when, now);
	QVERIFY2(wet.contains(QStringLiteral("rain skill")),
	         qPrintable(QStringLiteral("rain was observed and the skill is "
	                                   "still not reported: %1").arg(wet)));
}

/*
 * Sec 10.4.1: "auto" was answered once, at the start. The device's answer
 * is stood in for by the terminal's, which outranks it, since the
 * offscreen platform has no scheme of its own to change.
 */
void test_window::the_window_follows_the_device_into_the_dark() {
	bbq_theme_set_terminal_scheme(Qt::ColorScheme::Light);
	bbq_main_window window;
	window.apply_theme(bbq_theme::automatic);
	const auto is_dark = [&window]() {
		const QPalette shown = QGuiApplication::palette();
		const bool controls = shown.color(QPalette::Window).lightness() <
		                      shown.color(QPalette::WindowText).lightness();
		const bool plot = window.graph()->palette_colours().background.lightness() < 128;
		return controls && plot;
	};
	QVERIFY(!is_dark());

	bbq_theme_set_terminal_scheme(Qt::ColorScheme::Dark);
	emit QGuiApplication::styleHints()->colorSchemeChanged(Qt::ColorScheme::Dark);
	QVERIFY2(is_dark(), "the device went dark and the window did not");

	/* A theme somebody chose is not the device's to change. */
	window.apply_theme(bbq_theme::dark);
	bbq_theme_set_terminal_scheme(Qt::ColorScheme::Light);
	emit QGuiApplication::styleHints()->colorSchemeChanged(Qt::ColorScheme::Light);
	QVERIFY(is_dark());

	/* And "auto" again takes the answer there is now. */
	window.apply_theme(bbq_theme::automatic);
	QVERIFY(!is_dark());
	bbq_theme_set_terminal_scheme(Qt::ColorScheme::Unknown);
}

void test_window::a_mouse_gets_controls_of_a_desktops_height() {
	/*
	 * In BOTH shapes (sec 10.9): the phone's is what somebody picks for a
	 * narrow window too, and gave every control there a finger's 44
	 * pixels. Beside a plain button of the same style, so the font here
	 * does not matter.
	 */
	const auto no_devices = qScopeGuard([]() {
		qtkit_set_touch(false);
		qtkit_set_finger(-1);
	});
	qtkit_set_finger(0);
	bbq_main_window window;
	QPushButton plain(QStringLiteral("Find..."));
	const int most = plain.sizeHint().height() + 4;
	QVERIFY2(most < 40, qPrintable(QString::number(most)));

	for (const bbq_layout shape : {bbq_layout::desktop, bbq_layout::mobile}) {
		window.set_layout(shape);
		window.resize(shape == bbq_layout::mobile ? 420 : 1000, 860);
		window.show();
		QCoreApplication::processEvents();
		int seen = 0;
		for (const QWidget *one : window.findChildren<QWidget *>()) {
			if (qobject_cast<const QComboBox *>(one) == nullptr &&
			    qobject_cast<const QPushButton *>(one) == nullptr) {
				continue;
			}
			if (!one->isVisible()) {
				continue;
			}
			++seen;
			QVERIFY2(one->height() <= most,
			         qPrintable(QStringLiteral("%1 is %2 tall, a button is %3")
			                            .arg(QLatin1String(one->metaObject()->className()))
			                            .arg(one->height())
			                            .arg(plain.sizeHint().height())));
		}
		QVERIFY2(seen >= 6, "too few controls were looked at");
		QCOMPARE(window.layout()->contentsMargins().top(), qtkit_style::k_gap);
	}
}

void test_window::a_list_on_a_phone_has_rows_a_finger_can_hit() {
	const auto no_devices = qScopeGuard([]() {
		qtkit_set_touch(false);
		qtkit_set_finger(-1);
	});
	qtkit_set_finger(1);
	bbq_main_window window;
	const auto shortest = [&window]() {
		int least = 1000;
		for (const QComboBox *box : window.findChildren<QComboBox *>()) {
			if (box->count() > 0) {
				least = qMin(least, box->view()->sizeHintForRow(0));
			}
		}
		return least;
	};
	window.set_layout(bbq_layout::desktop);
	const int before = shortest();
	QVERIFY2(before > 0 && before < 40, qPrintable(QString::number(before)));
	window.set_layout(bbq_layout::mobile);
	QCOMPARE(shortest(), qtkit_style::k_target);
	window.set_layout(bbq_layout::mobile);
	QCOMPARE(shortest(), qtkit_style::k_target);
	for (const QComboBox *box : window.findChildren<QComboBox *>()) {
		QVERIFY(box->sizeHint().height() >= qtkit_style::k_target);
	}
	window.set_layout(bbq_layout::desktop);
	QVERIFY(shortest() < 40);

	/* And the chosen one can be read, in both schemes. */
	for (const bbq_theme theme : {bbq_theme::light, bbq_theme::dark}) {
		bbq_theme_apply(theme);
		const QPalette shown = QGuiApplication::palette();
		QVERIFY(shown.color(QPalette::HighlightedText).lightness() -
		                shown.color(QPalette::Highlight).lightness() > 100);
		/* Ours, and not what the platform had: Android's were black
		 * on dark blue, and a desktop's are fine. */
		QVERIFY(shown.isBrushSet(QPalette::Active, QPalette::Highlight));
		QVERIFY(shown.isBrushSet(QPalette::Active, QPalette::HighlightedText));
		/* The hint in an empty box: near black on black it was. */
		QVERIFY(std::abs(shown.color(QPalette::PlaceholderText).lightness() -
		                 shown.color(QPalette::Base).lightness()) > 80);
	}
	bbq_theme_apply(bbq_theme::automatic);
}

void test_window::a_place_already_chosen_is_not_asked_for() {
	bbq_main_window window;
	window.begin(QStringLiteral("ITESTPLACE"), QString());
	QCOMPARE(window.m_verdict->text(), QStringLiteral("No forecast yet."));
}

/*
 * WHAT MAKES A GOOD AFTERNOON IS A SETTING (sec 7.6), stored as every
 * setting is: an untouched OK writes nothing, a value equal to today's
 * default is kept as a pin, Restore Defaults returns to following, and
 * the graph and the verdict are judged by what was chosen.
 */
void test_window::a_cook_says_what_makes_a_good_afternoon() {
	for (int i = 0; i < bbq_grill_choice_count; ++i) {
		bbq_settings::set_grill_choice(static_cast<bbq_grill_choice>(i), std::nullopt);
	}
	const auto written = []() {
		QSettings file(bbq_settings::location(), QSettings::IniFormat);
		file.beginGroup(QStringLiteral("grill"));
		QStringList keys = file.childKeys();
		keys.sort();
		return keys;
	};
	const bbq_grill_policy built_in;

	bbq_main_window window;
	QCOMPARE(window.m_graph->grill_policy().wind_ruins_kph, built_in.wind_ruins_kph);

	QPushButton *asked = nullptr;
	for (QPushButton *one : window.findChildren<QPushButton *>()) {
		asked = one->text() == QLatin1String("Grilling...") ? one : asked;
	}
	QVERIFY2(asked != nullptr, "no way to say it");

	const auto boxes_of = [](QDialog *dialog) {
		return dialog->findChildren<QComboBox *>();
	};
	const auto pick = [](QComboBox *box, const QString &text) {
		const int at = box->findText(text);
		QVERIFY2(at > 0, qPrintable(text));
		box->setCurrentIndex(at);
	};

	{
		std::unique_ptr<QDialog> dialog(window.make_grill_dialog());
		const QList<QComboBox *> boxes = boxes_of(dialog.get());
		QCOMPARE(boxes.size(), bbq_grill_choice_count);
		for (QComboBox *box : boxes) {
			QVERIFY2(box->currentText().startsWith(QLatin1String("Default (")),
			         qPrintable(box->currentText()));
			/* Named by its label, as the window's drop-downs are. */
			bool named = false;
			for (QLabel *label : dialog->findChildren<QLabel *>()) {
				named = named || label->buddy() == box;
			}
			QVERIFY2(named, "a drop-down nobody can name");
		}
		QCOMPARE(boxes[0]->currentText(), QStringLiteral("Default (25 C)"));
		QCOMPARE(boxes[5]->currentText(), QStringLiteral("Default (16:00)"));
		QCOMPARE(boxes[6]->currentText(), QStringLiteral("Default (21:59)"));
		dialog->accept();
		QCOMPARE(written(), QStringList());
	}

	{
		std::unique_ptr<QDialog> dialog(window.make_grill_dialog());
		const QList<QComboBox *> boxes = boxes_of(dialog.get());
		pick(boxes[0], QStringLiteral("25 C"));    /* today's default, chosen */
		pick(boxes[4], QStringLiteral("20 km/h"));
		dialog->accept();
		QCOMPARE(written(), (QStringList{QStringLiteral("warm_enough_c"),
		                                 QStringLiteral("wind_ruins_kph")}));
		QCOMPARE(window.m_graph->grill_policy().wind_ruins_kph, 20.0);
	}

	{
		/* The pin shows as a number, not as following. */
		std::unique_ptr<QDialog> dialog(window.make_grill_dialog());
		const QList<QComboBox *> boxes = boxes_of(dialog.get());
		QCOMPARE(boxes[0]->currentText(), QStringLiteral("25 C"));
		QCOMPARE(boxes[4]->currentText(), QStringLiteral("20 km/h"));

		/* Too cold above warm enough gives way to it, in the policy. */
		pick(boxes[0], QStringLiteral("15 C"));
		pick(boxes[1], QStringLiteral("20 C"));
		dialog->accept();
		QCOMPARE(window.m_graph->grill_policy().warm_enough_c, 15.0);
		QCOMPARE(window.m_graph->grill_policy().cold_zero_c, 14.0);
	}

	{
		/* A value the list does not offer, chosen elsewhere, is kept. */
		bbq_settings::set_grill_choice(bbq_grill_choice::wind_fine, 17);
		std::unique_ptr<QDialog> dialog(window.make_grill_dialog());
		QCOMPARE(boxes_of(dialog.get())[3]->currentText(), QStringLiteral("17 km/h"));
		dialog->accept();
		QCOMPARE(bbq_settings::grill_choice(bbq_grill_choice::wind_fine), std::optional<double>(17));
	}

	{
		std::unique_ptr<QDialog> dialog(window.make_grill_dialog());
		QDialogButtonBox *buttons = dialog->findChild<QDialogButtonBox *>();
		QVERIFY(buttons != nullptr);
		buttons->button(QDialogButtonBox::RestoreDefaults)->click();
		dialog->accept();
		QCOMPARE(written(), QStringList());
		QCOMPARE(window.m_graph->grill_policy().wind_ruins_kph, built_in.wind_ruins_kph);
		QCOMPARE(window.m_graph->grill_policy().cold_zero_c, built_in.cold_zero_c);
	}
}

/*
 * A FETCH THE PHONE STOPPED SAYS SO (sec 16.138). The Fold kept mobile
 * data from the app, and the line gave the request's error, as if there
 * were no network at all.
 */
void test_window::a_phone_that_keeps_the_network_from_the_app_is_named() {
	bbq_main_window window;
	window.m_last_error = QStringLiteral("Host vibes.se not found");

	window.m_network_blocked = [] { return bbq_network_block::none; };
	window.refresh_status();
	QVERIFY2(window.m_freshness_label->text().contains(QLatin1String("last error: Host")),
	         qPrintable(window.m_freshness_label->text()));

	window.m_network_blocked = [] { return bbq_network_block::mobile; };
	window.refresh_status();
	const QString said = window.m_freshness_label->text();
	QVERIFY2(said.contains(QLatin1String("does not let this app use mobile data")),
	         qPrintable(said));
	QVERIFY2(said.contains(QLatin1String("Mobile data.")), qPrintable(said));

	/* Never asked while nothing failed. */
	bool asked = false;
	window.m_network_blocked = [&asked] {
		asked = true;
		return bbq_network_block::mobile;
	};
	window.m_last_error.clear();
	window.refresh_status();
	QVERIFY(!asked);
	QVERIFY(!window.m_freshness_label->text().contains(QLatin1String("does not let")));
}

void test_window::the_graph_can_have_the_window_to_itself() {
	QVERIFY(!bbq_settings::graph_only());
	{
		bbq_main_window window;
		window.set_layout(bbq_layout::mobile);
		window.resize(420, 900);
		window.show();
		bbq_series fresh =
		        bandful(bbq_band::hourly, QDateTime::currentSecsSinceEpoch() - 3600, 90);
		fresh.set_fetched_utc(QDateTime::currentSecsSinceEpoch() - 60);
		window.feed()->m_composite.set_series(fresh);
		window.refresh_status();
		QVERIFY(window.m_verdict->isVisible());
		QVERIFY(window.m_control_scroll->isVisible());
		QVERIFY(!window.m_controls_back->isVisible());
		window.offer_controls();
		QVERIFY2(!window.m_controls_back->isVisible(), "a way back to what is not hidden");
		QTest::qWait(50);
		const int before = window.m_graph->height();

		QPushButton *chosen = nullptr;
		for (QPushButton *one : window.findChildren<QPushButton *>()) {
			chosen = one->text() == QLatin1String("Graph only") ? one : chosen;
		}
		QVERIFY(chosen != nullptr);
		/* Found without scrolling for it. */
		const QRect shown = window.m_control_scroll->viewport()->rect();
		QVERIFY(shown.contains(QRect(chosen->mapTo(window.m_control_scroll->viewport(),
		                                           QPoint(0, 0)),
		                             chosen->size())));
		chosen->click();
		QVERIFY(bbq_settings::graph_only());
		QTest::qWait(50);
		QVERIFY(!window.m_verdict->isVisible());
		QVERIFY(!window.m_control_scroll->isVisible());
		QVERIFY(!window.m_freshness_label->isVisible());
		QVERIFY2(window.m_graph->height() > before + 200,
		         qPrintable(QStringLiteral("%1 of 900").arg(window.m_graph->height())));

		/* The way back is there at first, over the graph, then goes. */
		QVERIFY(window.m_controls_back->isVisible());
		QVERIFY(window.m_graph->geometry().contains(window.m_controls_back->geometry()));
		window.m_controls_back_timer->setInterval(1);
		window.offer_controls();
		QTRY_VERIFY(!window.m_controls_back->isVisible());
		window.m_controls_back_timer->setInterval(60000);
		QTest::mouseClick(window.m_graph, Qt::LeftButton);
		QVERIFY2(window.m_controls_back->isVisible(), "a touch did not bring it up");

		/* Turning the phone changes none of it. */
		window.set_layout(bbq_layout::mobile);
		window.resize(900, 420);
		QTest::qWait(50);
		QVERIFY(!window.m_control_scroll->isVisible());
		QVERIFY(window.m_graph->geometry().contains(window.m_controls_back->geometry()));

		/* A graph nothing has refreshed does not look healthy here either. */
		window.m_last_error = QStringLiteral("offline");
		window.refresh_status();
		QVERIFY(window.m_freshness_label->isVisible());
		window.m_last_error.clear();
		window.refresh_status();
		QVERIFY(!window.m_freshness_label->isVisible());
		fresh.set_fetched_utc(QDateTime::currentSecsSinceEpoch() - 3 * 3600);
		window.feed()->m_composite.set_series(fresh);
		window.refresh_status();
		QVERIFY(window.m_freshness_label->isVisible());
	}

	/* Kept for the next start, and the button undoes it. */
	{
		bbq_main_window window;
		window.show();
		QVERIFY(!window.m_control_scroll->isVisible());
		QVERIFY(window.m_controls_back->isVisible());
		window.m_controls_back->click();
		QVERIFY(window.m_control_scroll->isVisible());
		QVERIFY(window.m_verdict->isVisible());
		QVERIFY(!window.m_controls_back->isVisible());
		QVERIFY(!bbq_settings::graph_only());

		/* And by keyboard; Esc only ever leaves. */
		QTest::keyClick(window.m_graph, Qt::Key_Escape);
		QVERIFY(!bbq_settings::graph_only());
		QTest::keyClick(window.m_graph, Qt::Key_F11);
		QVERIFY(bbq_settings::graph_only());
		QVERIFY(!window.m_control_scroll->isVisible());
		QTest::keyClick(window.m_graph, Qt::Key_Escape);
		QVERIFY(!bbq_settings::graph_only());
		QVERIFY(window.m_control_scroll->isVisible());
	}
}

void test_window::power_saving_is_mentioned_until_declined() {
	QVERIFY(!bbq_settings::power_note_declined());
	bbq_main_window window;
	window.show();
	QVERIFY(!window.m_power_note->isVisible());
	window.show_power_note(true);
	QVERIFY(window.m_power_note->isVisible());

	/* Between the verdict and the graph, and everything else where it was. */
	window.set_layout(bbq_layout::mobile);
	const QLayout *rows = window.layout();
	const int plot = rows->indexOf(window.m_graph);
	QCOMPARE(rows->indexOf(window.m_verdict), plot - 3);
	QCOMPARE(rows->indexOf(window.m_power_note), plot - 2);
	QCOMPARE(rows->indexOf(window.m_silent_note), plot - 1);
	QCOMPARE(rows->indexOf(window.m_freshness_label), plot + 1);

	/* Allowed in the settings meanwhile, it goes, and nothing is stored. */
	window.show_power_note(false);
	QVERIFY(!window.m_power_note->isVisible());
	QVERIFY(!bbq_settings::power_note_declined());

	window.show_power_note(true);
	const QList<QPushButton *> buttons = window.m_power_note->findChildren<QPushButton *>();
	QCOMPARE(buttons.size(), 2);
	buttons.last()->click();
	QVERIFY(!window.m_power_note->isVisible());
	window.show_power_note(true);
	QVERIFY2(!window.m_power_note->isVisible(), "it came back after being declined");
}

/*
 * A station silent for seven weeks left a whole-looking graph and an HTTP
 * status under it (sec 14.13).
 */
void test_window::a_station_gone_silent_is_said_and_another_offered() {
	bbq_settings::set_station(QString());
	QTemporaryDir directory;
	bbq_main_window window;
	QVERIFY(window.feed()->open_history(directory.filePath(QStringLiteral("h.sqlite"))));
	bbq_history &store = window.feed()->history();
	const auto remember = [&store](const char *id, double latitude, double longitude) {
		bbq_station one;
		one.id = QString::fromLatin1(id);
		one.latitude = latitude;
		one.longitude = longitude;
		return store.remember_station(one);
	};
	QVERIFY(remember("ITESTGONE", 59.330, 18.060));
	QVERIFY(remember("ITESTNEAR", 59.335, 18.060));
	window.refresh_station_list();
	window.show();

	const qint64 now = QDateTime::currentSecsSinceEpoch();
	const qint64 day = 24 * 3600;
	const auto arrives = [&window, now](bbq_band band) {
		window.feed()->m_composite.set_series(bandful(band, now, 6));
	};
	const auto settled = [&window]() { emit window.feed()->settled(); };
	const auto said = [&window]() { return window.m_silent_note->isVisible(); };
	const auto press = [&window](int which) {
		window.m_silent_note->findChildren<QPushButton *>().at(which)->click();
	};

	window.watch_station(QStringLiteral("ITESTGONE"));
	store.record_observations(QStringLiteral("ITESTGONE"),
	                          bandful(bbq_band::observed, now - 53 * day, 1));
	settled();
	QVERIFY2(!said(), "no network was blamed on the station");
	arrives(bbq_band::hourly);
	settled();
	QVERIFY(said());
	const QString when = QDateTime::fromSecsSinceEpoch(now - 53 * day)
	                             .toString(QStringLiteral("d MMM yyyy"));
	QVERIFY2(window.m_silent_text->text().contains(when),
	         qPrintable(window.m_silent_text->text()));

	/* The archived day in view is no sign of life; a reading now is. */
	window.feed()->m_composite.set_series(
	        bandful(bbq_band::observed, now - 53 * day, 6));
	settled();
	QVERIFY(said());
	arrives(bbq_band::current);
	settled();
	QVERIFY(!said());
	window.feed()->m_composite.set_series(bbq_series(bbq_band::current, QString()));
	window.feed()->m_composite.set_series(bbq_series(bbq_band::observed, QString()));
	settled();
	QVERIFY(said());

	/* The next nearest is tried, and is kept if it answers. */
	press(0);
	QVERIFY(window.m_place.has_value());
	settled();
	settled();
	QCOMPARE(window.feed()->station(), QStringLiteral("ITESTNEAR"));
	QVERIFY2(!said(), "said of a station not asked yet");
	arrives(bbq_band::hourly);
	arrives(bbq_band::current);
	settled();
	QCOMPARE(window.feed()->station(), QStringLiteral("ITESTNEAR"));
	QVERIFY(!said());

	/* Neither answers: back where it was, and that is said. */
	window.watch_station(QStringLiteral("ITESTGONE"));
	arrives(bbq_band::hourly);
	settled();
	press(0);
	settled();
	settled();
	arrives(bbq_band::hourly);
	settled();
	QCOMPARE(window.feed()->station(), QStringLiteral("ITESTGONE"));
	arrives(bbq_band::hourly);
	settled();
	QVERIFY(said());
	QVERIFY(window.m_silent_text->text().contains(QLatin1String("either")));

	/* Kept by choice, of this station alone. */
	press(1);
	QVERIFY(!said());
	settled();
	QVERIFY(!said());
	window.watch_station(QStringLiteral("ITESTNEAR"));
	arrives(bbq_band::hourly);
	settled();
	QVERIFY(said());
	QCOMPARE(window.m_silent_text->text().left(26), QStringLiteral("ITESTNEAR reports nothing."));

	/* A night's silence passes unremarked. */
	store.record_observations(QStringLiteral("ITESTNEAR"),
	                          bandful(bbq_band::observed, now - day / 2, 6));
	settled();
	QVERIFY(!said());
}

int main(int argc, char *argv[]) {
	qputenv("QT_QPA_PLATFORM", "offscreen");
	/*
	 * AND THE PLATFORM THEME, which `offscreen` does not cover. The
	 * platform-theme plugin is loaded separately from the QPA platform
	 * and opens a display of its OWN: with QT_QPA_PLATFORMTHEME=gtk3
	 * exported -- the default on a GTK desktop -- this binary exits 1
	 * with `Gtk-WARNING: cannot open display` while the line above is
	 * doing exactly what it says.
	 *
	 * Latent on a machine that exports neither XDG_CURRENT_DESKTOP nor
	 * QT_QPA_PLATFORMTHEME, which is why it had never been seen here;
	 * live for anybody on GNOME or XFCE, with a message naming GTK
	 * rather than their environment, which sends them at the wrong
	 * thing. Reported from hembygd via this tree's inbox 2026-10-08,
	 * confirmed here by running the suite with the variable set: of
	 * thirteen test binaries exactly this one and test_view failed,
	 * and both are the ones that set the line above.
	 *
	 * Unset rather than set to a value: there is no theme plugin worth
	 * loading when there is no display, and naming one would be a
	 * second thing to be wrong.
	 */
	qunsetenv("QT_QPA_PLATFORMTHEME");

	/*
	 * The configuration goes somewhere that does not outlive the run.
	 *
	 * Qt's test mode alone would be enough to protect the real file,
	 * and it is kept below for that, but it redirects into $HOME --
	 * which leaves a settings file behind on a machine whose owner did
	 * not ask for one. Both variables are set BEFORE QApplication,
	 * because Qt resolves and caches these paths on construction.
	 */
	QTemporaryDir scratch;
	qputenv("XDG_CONFIG_HOME", scratch.filePath("config").toLocal8Bit());
	qputenv("XDG_DATA_HOME", scratch.filePath("data").toLocal8Bit());

	QApplication app(argc, argv);
	qtkit_style::install(app);       /* as main.cpp does */
	test_window suite;
	return QTest::qExec(&suite, argc, argv);
}

#include "test_window.moc"

/*
 * THE PRECONDITION THE WORST-CASE GROUND IS ONLY THE WORST CASE UNDER.
 *
 * bbq_widget_worst_ground calls the scrim over white the worst ground,
 * and that holds while the scrim stays darker than every ink it
 * protects: contrast rises as a ground moves away from an ink, so the
 * nearest reachable ground is the one that fails first.
 *
 * Let a wallpaper push the composite PAST an ink's luminance and the
 * relationship inverts. The clamp walks away from the ground, so an ink
 * that was being lifted starts being darkened -- measured on the sweep
 * in sec 16.26, Weather Underground's red goes to #f3aeb2 at one alpha
 * and to #580d11 at the next, and nothing in the picture announces the
 * threshold.
 *
 * Asserted over the dark palette's real inks rather than a sample,
 * because the question is about this program's colours at this
 * program's alpha, and both move.
 */
void test_window::no_wallpaper_can_get_between_the_scrim_and_an_ink() {
	bbq_forecast_graph graph;
	graph.set_theme(bbq_theme::dark);
	const bbq_graph_palette dark = graph.palette_colours();

	const QColor scrim = bbq_widget_scrim(dark.background);

	const QColor must_read[] = {
		dark.axis_text,
		dark.temperature,
		dark.corrected,
		dark.day_divider,
		dark.stale_warning,
		dark.now_marker,
	};

	for (const QColor &ink : must_read) {
		QVERIFY2(bbq_widget_scrim_is_bounded(scrim, ink),
		         qPrintable(QStringLiteral(
		                 "%1 is not on one side of the scrim %2 and its "
		                 "worst ground %3")
		                            .arg(ink.name(), scrim.name(),
		                                 bbq_widget_worst_ground(scrim).name())));
	}

	graph.set_theme(bbq_theme::light);
	const bbq_graph_palette light = graph.palette_colours();
	const QColor pale = bbq_widget_scrim(light.background);

	const QColor light_inks[] = {
		light.axis_text,
		light.temperature,
		light.corrected,
		light.day_divider,
		light.stale_warning,
	};

	for (const QColor &ink : light_inks) {
		QVERIFY2(bbq_widget_scrim_is_bounded(pale, ink),
		         qPrintable(ink.name()));
	}
}

/*
 * And the control: the check must be able to say no.
 *
 * A scrim so thin that the composite passes the ink is exactly the
 * condition above, constructed. Without this the test would pass
 * against a bbq_widget_scrim_is_bounded that returned true always --
 * which is the shape a predicate written in a hurry takes, and it would
 * report every alpha safe including the ones the sweep showed are not.
 */
void test_window::a_scrim_light_enough_to_pass_an_ink_is_reported_unbounded() {
	const QColor red(0xd5, 0x20, 0x2a);

	QColor thin(0x16, 0x18, 0x1a);
	thin.setAlphaF(0.4);
	QVERIFY(!bbq_widget_scrim_is_bounded(thin, red));

	QColor thick(0x16, 0x18, 0x1a);
	thick.setAlphaF(0.75);
	QVERIFY(bbq_widget_scrim_is_bounded(thick, red));
}

/*
 * HOW FAR THE CLAMP HAS TO MOVE A COLOUR, WHICH IS THE COST NOTHING
 * ELSE MEASURES (project.md sec 16.27).
 *
 * The floor is always reachable -- the walk simply goes further -- so
 * "does it still clear 3:1" cannot say whether a scrim is too thin. It
 * answers yes at every alpha down to 0.5. What actually degrades is the
 * distance travelled, and past some distance the widget has stopped
 * showing the colours the window shows.
 *
 * Worst HSL lightness shift over the protected inks, measured across
 * both schemes:
 *
 *     alpha    dark     light
 *     0.85     0.125    0.071
 *     0.80     0.180    0.094
 *     0.75     0.235    0.122     <- the scrim in use
 *     0.70     0.286    0.145
 *     0.65     0.337    0.169
 *
 * A quarter is therefore not a round number picked to pass: it is the
 * value that separates the scrim in use from the next notch thinner.
 * The assertion means "0.75 is the thinnest scrim at which this is a
 * nudge", and thinning it further has to be a decision somebody takes
 * with this test in front of them rather than a constant they edit.
 *
 * The dark scheme is the binding one, which is not the intuition: it is
 * Weather Underground's red at 1.52:1 against the dark worst ground
 * that travels furthest, not the light scheme's amber at 1.61:1.
 */
void test_window::the_clamp_nudges_a_colour_rather_than_redesigning_it() {
	const double furthest_allowed = 0.25;

	bbq_forecast_graph graph;

	for (const bbq_theme scheme : {bbq_theme::dark, bbq_theme::light}) {
		graph.set_contrast_ground(QColor(), 3.0);
		graph.set_theme(scheme);
		const bbq_graph_palette plain = graph.palette_colours();

		const QColor scrim = bbq_widget_scrim(plain.background);
		graph.set_contrast_ground(bbq_widget_worst_ground(scrim), 3.0);
		const bbq_graph_palette clamped = graph.palette_colours();

		const QColor before[] = {
			plain.axis_text,     plain.temperature,
			plain.corrected,     plain.day_divider,
			plain.stale_warning, plain.now_marker,
		};
		const QColor after[] = {
			clamped.axis_text,     clamped.temperature,
			clamped.corrected,     clamped.day_divider,
			clamped.stale_warning, clamped.now_marker,
		};

		for (size_t at = 0; at < sizeof(before) / sizeof(before[0]); ++at) {
			const double moved = qAbs(after[at].lightnessF() -
			                          before[at].lightnessF());

			QVERIFY2(moved <= furthest_allowed,
			         qPrintable(QStringLiteral(
			                 "%1 became %2, a lightness shift of %3")
			                            .arg(before[at].name(),
			                                 after[at].name())
			                            .arg(moved, 0, 'f', 3)));

			/* And it is still the same colour, not a different one that
			 * happens to be legible. */
			if (before[at].hslSaturation() > 20) {
				QCOMPARE(after[at].hslHue(), before[at].hslHue());
			}
		}
	}
}

/*
 * THE STATE THE WIDGET RENDER BORROWS, PUT BACK (sec 16.35).
 *
 * A render changes four things about the graph -- its size, its ground,
 * its contrast clamp and the readout parked by whatever the user last
 * touched -- and it does that to the LIVE graph the user is looking at,
 * every five minutes. Leaving any of them changed is a defect in the
 * window rather than in the widget.
 *
 * The first draft of this test called bbq_write_widget_picture, which
 * off Android returns immediately: it asserted that a no-op changes
 * nothing and passed for that reason. The borrow is its own type now,
 * compiled on every platform, so this exercises the thing rather than
 * the platform.
 */
void test_window::the_widget_render_leaves_the_parked_readout_where_it_was() {
	bbq_forecast_graph graph;
	graph.resize(400, 300);
	graph.set_cursor_column(37);
	graph.set_theme(bbq_theme::dark);

	const QSize was = graph.size();
	const QColor ink = graph.palette_colours().temperature;

	/* Panned away from now, as a window somebody is reading would be. */
	graph.set_view(1600000000, 6 * 3600);
	QVERIFY(!graph.is_following_now());

	{
		const bbq_borrowed_graph borrowed(&graph);

		bbq_pose_graph_for_picture(&graph, QColor(0x39, 0x3b, 0x3c), 3.0,
		                           QSize(885, 546), QStringLiteral("17 C"));

		/* Really changed, or the restore below proves nothing. */
		QCOMPARE(graph.cursor_column(), -1);
		QVERIFY(!graph.opaque_background());
		QVERIFY(graph.size() != was);
		QVERIFY(graph.palette_colours().temperature != ink);
		QVERIFY(graph.is_following_now());

		/* Kept clear exactly where the reading will be painted: top centre. */
		const QRectF box = bbq_widget_reading_box(QSize(885, 546), QStringLiteral("17 C"));
		QCOMPARE(graph.kept_clear(), box);
		QVERIFY(!box.isEmpty());
		QVERIFY(qAbs(box.center().x() - 885 / 2.0) < 3.0);
		QVERIFY(box.top() >= 0.0 && box.bottom() < 546 / 2.0);
	}

	QCOMPARE(graph.cursor_column(), 37);
	QVERIFY(graph.kept_clear().isEmpty());
	QCOMPARE(graph.size(), was);
	QVERIFY(graph.opaque_background());
	QVERIFY(!graph.contrast_ground().isValid());
	QCOMPARE(graph.palette_colours().temperature, ink);

	/*
	 * THE VIEW, WHICH IS THE ONE THAT WOULD MOVE UNDER A HAND. A render
	 * every five minutes that left the graph following now would drag a
	 * reader back to the present while they were looking at last week.
	 */
	QVERIFY(!graph.is_following_now());
	QCOMPARE(graph.view_from_utc(), Q_INT64_C(1600000000));
	QCOMPARE(graph.view_span_s(), Q_INT64_C(6 * 3600));
}

/*
 * And the other side of it: a graph that WAS following must still be
 * following afterwards.
 *
 * Restoring by set_view() would look right in every assertion above and
 * pin the window at whatever second the render ran, so it would stop
 * tracking the clock -- a freeze that shows up minutes later as a graph
 * that has quietly stopped moving.
 */
void test_window::a_following_window_is_still_following_after_a_render() {
	bbq_forecast_graph graph;
	graph.set_theme(bbq_theme::dark);
	graph.resize(400, 300);

	QVERIFY(graph.is_following_now());

	{
		const bbq_borrowed_graph borrowed(&graph);
		bbq_pose_graph_for_picture(&graph, QColor(0x39, 0x3b, 0x3c), 3.0,
		                           QSize(885, 546), QStringLiteral("17 C"));
	}

	QVERIFY(graph.is_following_now());
}

/*
 * THE POSE A PICTURE IS DRAWN FROM (sec 16.36).
 *
 * Five differences between what a window is for and what a widget is
 * for, and until this was extracted only two of them were reachable by
 * any test: the render itself is Android-only, so the clearing of the
 * readout could be checked by screenshot and by nothing else.
 *
 * The view is the one that matters most and was missed longest. It
 * belongs to whoever last dragged the graph, and a window left panned
 * at last Tuesday put last Tuesday on the home screen -- under a
 * current temperature drawn from the composite at now, beside a
 * now-marker that had gone off the edge. Every part of that picture is
 * correct and the picture is a lie.
 */
void test_window::the_picture_is_posed_at_now_with_no_cursor() {
	bbq_forecast_graph graph;
	graph.set_theme(bbq_theme::dark);
	graph.resize(400, 300);

	/* A window somebody has been using: panned away from now, with a
	 * readout parked where their finger stopped. */
	graph.set_view(1600000000, 6 * 3600);
	graph.set_cursor_column(37);

	QVERIFY2(!graph.is_following_now(),
	         "the fixture is already at now, so it cannot show the view "
	         "being brought back");
	QCOMPARE(graph.cursor_column(), 37);

	const QSize shape(885, 546);
	const QColor ground(0x39, 0x3b, 0x3c);

	bbq_pose_graph_for_picture(&graph, ground, 3.0, shape, QStringLiteral("17 C"));

	QVERIFY2(graph.is_following_now(),
	         "the picture would show whatever range the window was left "
	         "panned to");
	QCOMPARE(graph.cursor_column(), -1);
	QCOMPARE(graph.size(), shape);
	QVERIFY(!graph.opaque_background());
	QCOMPARE(graph.contrast_ground(), ground);

	/* And a null graph is a no-op rather than a crash: the render calls
	 * this before it has checked much. */
	bbq_pose_graph_for_picture(nullptr, ground, 3.0, shape, QStringLiteral("17 C"));
}

/*
 * THE SERVER PLACEHOLDER (sec 16.38).
 *
 * There is no server, no socket and no wire format, so what can be
 * asserted is the one thing that IS a decision rather than a
 * placeholder: the order. A machine running the packaged timer has the
 * archive on disk, so a remote must never be tried before the local
 * one -- it is slower, needs a network, and tells a third party which
 * stations somebody watches.
 *
 * Pinned by POSITION rather than by value. Asserting the literal list
 * would fail the day somebody adds a second local candidate, which is a
 * change this test should welcome; asserting that local comes first
 * fails only when the property is lost.
 */
void test_window::the_server_default_tries_a_local_host_before_a_remote_one() {
	/*
	 * The binary's config location is already redirected into a
	 * temporary directory before QApplication is built -- see the note
	 * at the top of this file -- so this reads and writes a throwaway
	 * settings file rather than the one somebody is using.
	 */
	bbq_settings::set_server_hosts(QStringList());
	const QStringList fresh = bbq_settings::server_hosts();

	QVERIFY2(!fresh.isEmpty(), "an empty default leaves a caller nothing "
	                           "to try and no way to say so");

	const auto is_local = [](const QString &host) {
		return host.startsWith(QStringLiteral("localhost")) ||
		       host.startsWith(QStringLiteral("127.")) ||
		       host.startsWith(QStringLiteral("[::1]"));
	};

	QVERIFY2(is_local(fresh.first()),
	         qPrintable(QStringLiteral("the first candidate is %1, which "
	                                   "is not local")
	                            .arg(fresh.first())));

	int remote_before_local = 0;
	bool seen_remote = false;
	for (const QString &host : fresh) {
		if (is_local(host)) {
			if (seen_remote) {
				++remote_before_local;
			}
		} else {
			seen_remote = true;
		}
	}

	QCOMPARE(remote_before_local, 0);

	/* Somebody else's list is kept as given, in their order. */
	const QStringList mine{QStringLiteral("box.lan:7373"),
	                       QStringLiteral("elsewhere:7373")};
	bbq_settings::set_server_hosts(mine);
	QCOMPARE(bbq_settings::server_hosts(), mine);

	/*
	 * And clearing it comes back to the default rather than to nothing.
	 *
	 * This assertion holds whether or not set_server_hosts removes the
	 * key, because the READER is what supplies the default -- checked
	 * by deleting that branch and watching this pass. Recorded so the
	 * next reader does not mistake it for cover the writer does not
	 * have.
	 */
	bbq_settings::set_server_hosts(QStringList());
	QCOMPARE(bbq_settings::server_hosts(), fresh);
}

/*
 * A SETTING FOLLOWS THE BUILD UNTIL SOMEBODY CHOOSES (sec 3.11.7).
 *
 * Interpolation, rounding and scale steadiness each have a "Default"
 * that is stored as the key's absence, so a later build's better
 * default reaches whoever never picked one. Tested by what an untouched
 * window WRITES, which must be nothing: a round trip of values passes
 * with the store doing nothing at all. Then by a pin equal to today's
 * default, which must survive as a pin, and by Default removing it.
 */
void test_window::a_graph_setting_follows_the_default_until_somebody_chooses() {
	bbq_settings::set_interpolation(std::nullopt);
	bbq_settings::set_smoothing(std::nullopt);
	bbq_settings::set_scale_steadiness(std::nullopt);

	const QStringList keys{QStringLiteral("graph/interpolation"),
	                       QStringLiteral("graph/rounding_seconds"),
	                       QStringLiteral("graph/scale_steadiness")};
	const auto written = [&keys]() {
		QSettings file(bbq_settings::location(), QSettings::IniFormat);
		QStringList present;
		for (const QString &key : keys) {
			if (file.contains(key)) {
				present << key;
			}
		}
		return present;
	};

	{
		bbq_main_window window;
		QCOMPARE(window.m_graph->interpolation(), bbq_default_interpolation);
		QCOMPARE(window.m_graph->smoothing(), bbq_default_smoothing_s);
		QCOMPARE(window.m_graph->scale_steadiness(), bbq_default_scale_steadiness);
		QCOMPARE(window.m_method_box->currentIndex(), 0);
		QCOMPARE(window.m_smoothing_box->currentIndex(), 0);
		QCOMPARE(written(), QStringList());

		/* The command line is for one run, not a choice to keep. */
		window.set_interpolation(bbq_interpolation::linear);
		window.set_smoothing(3600);
		QCOMPARE(window.m_graph->interpolation(), bbq_interpolation::linear);
		QCOMPARE(written(), QStringList());

		/* Picking the default's own value by name is a pin. */
		const int by_name = window.m_method_box->findData(
		        static_cast<int>(bbq_default_interpolation));
		QVERIFY(by_name > 0);
		window.m_method_box->setCurrentIndex(by_name);
		QCOMPARE(bbq_settings::interpolation(),
		         std::optional<int>(static_cast<int>(bbq_default_interpolation)));
	}

	{
		/* The pin held, and shows as the value rather than as Default. */
		bbq_main_window window;
		QVERIFY(window.m_method_box->currentIndex() > 0);

		window.m_method_box->setCurrentIndex(0);
		QCOMPARE(bbq_settings::interpolation(), std::optional<int>());

		window.m_smoothing_box->setCurrentIndex(
		        window.m_smoothing_box->findData(0));
		QCOMPARE(bbq_settings::smoothing(), std::optional<int>(0));
		QCOMPARE(window.m_graph->smoothing(), 0);
		window.m_smoothing_box->setCurrentIndex(0);
		QCOMPARE(bbq_settings::smoothing(), std::optional<int>());
		QCOMPARE(window.m_graph->smoothing(), bbq_default_smoothing_s);

		/* The slider's Default button; absent only where a slider aborts. */
		QToolButton *follow = window.m_steadiness_default;
		QVERIFY(follow);
		QSlider *slider = follow->parentWidget()->findChild<QSlider *>();
		QVERIFY(slider);
		QVERIFY(!follow->isEnabled());

		slider->setValue(30);
		QCOMPARE(bbq_settings::scale_steadiness(), std::optional<int>(30));
		QVERIFY(follow->isEnabled());

		follow->click();
		QCOMPARE(bbq_settings::scale_steadiness(), std::optional<int>());
		QCOMPARE(window.m_graph->scale_steadiness(), bbq_default_scale_steadiness);
		QCOMPARE(slider->value(), bbq_default_scale_steadiness);
		QVERIFY(!follow->isEnabled());
	}

	QCOMPARE(written(), QStringList());
}

/*
 * "+N MORE" HAS TO BE ABOUT SOMETHING (sec 16.42).
 *
 * The verdict names the best window and counts the rest. Until the
 * tooltip existed, the rest were reachable only by panning the plot
 * until a shaded band happened into view -- a count with nothing behind
 * it, which tells a reader there is more and not where.
 *
 * The assertion is the RELATIONSHIP between the two, not either one.
 * The label says `windows.size() - 1` more; the tooltip must carry
 * `windows.size()` lines. Pinning the text of either would go stale on
 * any wording change and would still allow the two to disagree, which
 * is the only way this can actually be wrong.
 */
void test_window::the_tooltip_lists_every_window_the_count_promises() {
	const QTimeZone utc = bbq_utc();

	std::vector<bbq_window> windows;
	for (int at = 0; at < 3; ++at) {
		bbq_window window;
		window.start_utc = 1700000000 + at * 86400;
		window.end_utc = window.start_utc + 2 * 3600;
		window.score = 0.6 + at * 0.1;
		windows.push_back(window);
	}

	const QString listed = bbq_grill_window_list(windows, utc);
	const QStringList lines = listed.split(QLatin1Char('\n'));

	/* One line per window, INCLUDING the best -- the tooltip is a list
	 * rather than a remainder, so a reader comparing them is not asked
	 * to hold the label in their head. */
	QCOMPARE(lines.size(), int(windows.size()));

	/* And the count the label would print is the rest of them. */
	const int promised = int(windows.size()) - 1;
	QCOMPARE(lines.size() - 1, promised);

	/* Each window is really described, not padded with blank lines. */
	for (const QString &line : lines) {
		QVERIFY2(line.contains(QStringLiteral("score")),
		         qPrintable(QStringLiteral("a line with no score: %1")
		                            .arg(line)));
	}

	/* One window means no "+N more" and a single line, not an empty
	 * tooltip: the best one is still worth naming. */
	const QString alone = bbq_grill_window_list({windows.front()}, utc);
	QCOMPARE(alone.split(QLatin1Char('\n')).size(), 1);

	/* And no windows is empty rather than a blank line. */
	QVERIFY(bbq_grill_window_list({}, utc).isEmpty());
}

/*
 * AND SOMETHING HAS TO CALL IT (sec 16.42.1).
 *
 * The test above proves the list is built correctly. It passed with the
 * setToolTip line deleted, because a correct function is not a working
 * feature -- this project's own rule, met by a test written an hour
 * after quoting it.
 *
 * This one drives the private refresh the feed's signal drives, and
 * asserts the label ends up holding what the builder produces. It is
 * the only assertion here that fails when the two are disconnected.
 */
void test_window::refreshing_the_status_actually_hands_the_label_that_list() {
	QTemporaryDir directory;
	QVERIFY(directory.isValid());

	bbq_main_window window;
	QVERIFY(window.feed()->open_history(
	        directory.filePath(QStringLiteral("h.sqlite"))));

	/*
	 * Warm, dry and still through the usable hours, so the policy finds
	 * windows at all -- a fixture that scores nothing would take the
	 * "no grilling window" branch and assert about the empty case while
	 * looking like it covered the full one.
	 */
	/*
	 * FROM NOW, not from a fixed epoch. refresh_status searches
	 * `now .. now + 3 days`, so a fixture pinned to 2023 describes
	 * weather the code never looks at -- the search found nothing, the
	 * label took its "no window" branch, and the assertion failed
	 * against perfectly correct code. The first draft did exactly that.
	 */
	const qint64 begins = QDateTime::currentSecsSinceEpoch() - 3600;

	std::vector<bbq_sample> samples;
	for (int at = 0; at < 3 * 24; ++at) {
		bbq_sample sample;
		sample.start_utc = begins + at * 3600;
		sample.duration_s = 3600;
		sample.temperature = 25.0;
		sample.precip_rate = 0.0;
		sample.precip_chance = 0.0;
		sample.wind_kph = 0.0;
		samples.push_back(sample);
	}

	bbq_series band(bbq_band::hourly, QStringLiteral("test"));
	band.set_zone(bbq_utc());
	band.set_samples(std::move(samples));

	bbq_composite composite;
	composite.set_series(std::move(band));
	window.feed()->m_composite = composite;

	window.refresh_status();

	const QString shown = window.m_verdict->toolTip();

	QVERIFY2(!shown.isEmpty(),
	         "the verdict names a window and its tooltip lists none, so "
	         "nothing hands the label the list");

	const std::vector<bbq_window> windows = bbq_grill_windows(
	        composite, composite.zone(), QDateTime::currentSecsSinceEpoch(),
	        QDateTime::currentSecsSinceEpoch() + 3 * 24 * 3600,
	        bbq_grill_policy());

	/*
	 * Compared against the builder rather than against a literal: what
	 * must hold is that the label shows what the builder produces, and
	 * a pinned string would fail on any wording change while still
	 * allowing the two to diverge.
	 */
	if (!windows.empty()) {
		QCOMPARE(shown,
		         bbq_grill_window_list(windows, composite.zone()));
	}
}

/*
 * THE DIP, WHICH WAS COMPUTED AND READ BY NOTHING (sec 16.43).
 *
 * `bbq_window::worst` came from the scorer with the mean and had no
 * consumer anywhere -- the same shape as the palette colour no painter
 * used. Two windows with one mean are not one afternoon: 0.70 steady
 * and 0.70 with a shower through it are different plans.
 *
 * Asserted in both directions, because a line that always says "dips
 * to" says nothing, and one that never does hides the thing this
 * exists to show.
 */
void test_window::a_window_that_dips_says_so_and_a_steady_one_does_not() {
	const QTimeZone utc = bbq_utc();

	bbq_window steady;
	steady.start_utc = 1700000000;
	steady.end_utc = steady.start_utc + 3 * 3600;
	steady.score = 0.70;
	steady.worst = 0.70;

	bbq_window dips = steady;
	dips.worst = 0.31;

	const QString steady_line = bbq_grill_window_list({steady}, utc);
	const QString dips_line = bbq_grill_window_list({dips}, utc);

	QVERIFY2(!steady_line.contains(QStringLiteral("dips")),
	         qPrintable(QStringLiteral("a steady window claims a dip: %1")
	                            .arg(steady_line)));

	QVERIFY2(dips_line.contains(QStringLiteral("dips")),
	         qPrintable(QStringLiteral("a window that halves mid-way says "
	                                   "nothing about it: %1")
	                            .arg(dips_line)));
	QVERIFY2(dips_line.contains(QStringLiteral("0.31")),
	         qPrintable(dips_line));

	/*
	 * A dip too small to print differently is not a dip. The rule is
	 * "it reads as a different number", which needs no threshold to
	 * justify -- and this is the case that would break if somebody
	 * swapped it for one.
	 */
	bbq_window barely = steady;
	barely.worst = 0.7004;
	QVERIFY2(!bbq_grill_window_list({barely}, utc)
	                  .contains(QStringLiteral("dips")),
	         "a dip invisible at the printed precision is still printed");
}

/*
 * A TOOLTIP IS NOT AN ANSWER ON A TOUCH SCREEN (sec 16.44).
 *
 * Measured on the device: a 2.6-second hold on the verdict changes not
 * one pixel outside the clock. So the list from sec 16.42 was reachable
 * on a desktop and nowhere else -- and the phone is where this program
 * mostly runs.
 *
 * Asserted as the DIFFERENCE between the two layouts rather than as the
 * text of either, because what must hold is that the phone shows more
 * than the desktop does, whatever either happens to say.
 */
void test_window::a_phone_gets_the_extra_windows_on_the_surface() {
	QTemporaryDir directory;
	QVERIFY(directory.isValid());

	const qint64 begins = QDateTime::currentSecsSinceEpoch() - 3600;

	std::vector<bbq_sample> samples;
	for (int at = 0; at < 3 * 24; ++at) {
		bbq_sample sample;
		sample.start_utc = begins + at * 3600;
		sample.duration_s = 3600;
		sample.temperature = 25.0;
		sample.precip_rate = 0.0;
		sample.precip_chance = 0.0;
		sample.wind_kph = 0.0;
		samples.push_back(sample);
	}

	bbq_series band(bbq_band::hourly, QStringLiteral("test"));
	band.set_zone(bbq_utc());
	band.set_samples(std::move(samples));

	bbq_composite composite;
	composite.set_series(std::move(band));

	const auto shown_under = [&](bbq_layout shape) {
		bbq_main_window window;
		window.feed()->open_history(
		        directory.filePath(QStringLiteral("h.sqlite")));
		window.set_layout(shape);
		window.feed()->m_composite = composite;
		window.refresh_status();
		return window.m_verdict->text();
	};

	const QString desktop = shown_under(bbq_layout::desktop);
	const QString phone = shown_under(bbq_layout::mobile);

	/*
	 * The fixture must actually produce more than one window, or both
	 * strings are the summary and the comparison below is between two
	 * identical things that would agree however this is wired.
	 */
	QVERIFY2(desktop.contains(QStringLiteral("more")),
	         qPrintable(QStringLiteral("the fixture scored one window at "
	                                   "most, so this measures nothing: %1")
	                            .arg(desktop)));

	QCOMPARE(desktop.count(QLatin1Char('\n')), 0);
	QVERIFY2(phone.count(QLatin1Char('\n')) > 0,
	         qPrintable(QStringLiteral("the phone shows one line and the "
	                                   "rest only in a tooltip it cannot "
	                                   "open: %1").arg(phone)));

	/*
	 * THE FIRST LINE IS THE SAME SENTENCE, and that is all that can be
	 * said now.
	 *
	 * This asserted `phone.startsWith(desktop)` and passed -- for the
	 * wrong reason. The extras are inserted beside the count they
	 * answer, BEFORE the verification note, so once that note is
	 * present the phone's text is no longer the desktop's with
	 * something appended. It held only because this fixture stores no
	 * verification, which makes the note empty: a true assertion about
	 * a case the running program does not have.
	 */
	QCOMPARE(phone.section(QLatin1Char('\n'), 0, 0),
	         desktop.section(QLatin1Char('\n'), 0, 0));
}

/*
 * A BOX SIZED AGAINST WHAT IT HELD BEFORE IT HELD ANYTHING
 * (sec 16.48).
 *
 * A combo's default policy is AdjustToContentsOnFirstShow, and this one
 * is empty at first show -- the stations arrive from discovery, seconds
 * or a fetch later. Its width was therefore decided against a
 * placeholder and never revisited, and on the desktop row it sat at its
 * floor showing ":K877  50 m": the station being watched, with the part
 * that names it cut off.
 *
 * The widget is SHOWN first, because that is the event the broken
 * policy keys on. Without the show this passes either way -- the
 * failure needs the first show to have happened while the box was
 * empty, which is exactly the running program's order.
 */
void test_window::the_station_box_asks_for_room_once_it_has_stations() {
	bbq_main_window window;
	window.show();
	QVERIFY(QTest::qWaitForWindowExposed(&window));

	QVERIFY2(window.m_station_box->count() == 0,
	         "the box already has stations, so this cannot show a width "
	         "decided while it was empty");

	const int empty = window.m_station_box->sizeHint().width();

	window.m_station_box->addItem(
	        QStringLiteral("ISTOCK877  50 m"),
	        QStringLiteral("ISTOCK877"));

	const int filled = window.m_station_box->sizeHint().width();

	QVERIFY2(filled > empty,
	         qPrintable(QStringLiteral("the box asked for %1 px empty and "
	                                   "still asks for %2 with a station "
	                                   "in it")
	                            .arg(empty)
	                            .arg(filled)));
}

/*
 * THE THIRD PLACE THE UNIT FAULT LIVED (sec 16.50).
 *
 * The tray's tooltip said "%1 min old", so a station quiet overnight
 * read as "1332 min old" -- the same fault as the status line and the
 * hole report, found only by sweeping for the expression rather than
 * fixing where it was noticed.
 *
 * Asserted as what it must NOT be as well as what it must: a tooltip
 * containing "22 h" would satisfy a contains() check while still
 * carrying the raw minutes beside it.
 */
void test_window::the_tray_tip_says_an_age_in_units_a_reader_thinks_in() {
	bbq_tray_icon tray;

	bbq_composite composite;
	bbq_series band(bbq_band::hourly, QStringLiteral("test"));

	std::vector<bbq_sample> samples;
	bbq_sample sample;
	sample.start_utc = QDateTime::currentSecsSinceEpoch();
	sample.duration_s = 3600;
	sample.temperature = 15.0;
	samples.push_back(sample);
	band.set_samples(std::move(samples));

	/* Fetched twenty-two hours ago, which is the case that read as
	 * 1332 minutes. */
	band.set_fetched_utc(QDateTime::currentSecsSinceEpoch() - 22 * 3600);
	composite.set_series(std::move(band));

	tray.show_state(composite, QStringLiteral("verdict"));

	const QString tip = tray.toolTip();

	QVERIFY2(tip.contains(QStringLiteral("22 h")),
	         qPrintable(QStringLiteral("the age is not in hours: %1")
	                            .arg(tip)));
	QVERIFY2(!tip.contains(QStringLiteral("1320 min")) &&
	                 !tip.contains(QStringLiteral("1332 min")),
	         qPrintable(QStringLiteral("the raw minutes are still there: %1")
	                            .arg(tip)));
}

/*
 * One question, one answer.
 *
 * `bbq_locator`'s header promises that a caller "never has to guard
 * against being told twice", and until now nothing checked it: the file
 * measured 1.8% executed across the whole suite (sec 16.73). Every
 * failure it can meet -- no source compiled in, none on the machine,
 * permission refused, no fix before the deadline -- ends in the same
 * pair of signals, so the COUNT is the property whatever this machine
 * happens to have, and the reason is only printed when it goes wrong.
 *
 * A SHORT DEADLINE, so the case where nothing answers is reached in
 * milliseconds rather than twenty seconds.
 *
 * WHAT THIS DOES NOT CATCH, measured rather than assumed. Deleting the
 * answered-once guard in `answer_unavailable` leaves this test GREEN.
 * On this machine the positioning plugins exist, so a source is made,
 * nothing produces a fix in fifty milliseconds, and the deadline is the
 * only thing that ever answers -- one answer either way. Discriminating
 * the guard needs two things to answer the same request, which needs a
 * source that fails fast, and a test conditioned on geoclue's mood
 * would report the environment rather than the code.
 *
 * So this asserts the count on the path this machine takes, and the
 * guard itself is argued rather than tested. Said here because a test
 * whose limits are unwritten gets quoted for guarantees it never made.
 */
void test_window::a_fix_is_answered_exactly_once() {
	bbq_locator locator;

	int located = 0;
	int unavailable = 0;
	QString said;

	connect(&locator, &bbq_locator::located, &locator,
	        [&located](double, double) { ++located; });
	connect(&locator, &bbq_locator::unavailable, &locator,
	        [&unavailable, &said](const QString &reason) {
		++unavailable;
		said = reason;
	});

	locator.locate_once(50);

	QTRY_VERIFY_WITH_TIMEOUT(located + unavailable >= 1, 4000);
	QCOMPARE(located + unavailable, 1);

	/*
	 * And it STAYS at one. The deadline is still outstanding when an
	 * answer arrives early, and nothing cancels it -- so this waits
	 * past it deliberately.
	 */
	QTest::qWait(300);
	QVERIFY2(located + unavailable == 1,
	         qPrintable(QStringLiteral("%1 located and %2 unavailable "
	                                   "answers for one request (%3)")
	                            .arg(located)
	                            .arg(unavailable)
	                            .arg(said)));

	/* A second question is a second answer, and exactly one of them. */
	locator.locate_once(50);

	QTRY_VERIFY_WITH_TIMEOUT(located + unavailable >= 2, 4000);
	QTest::qWait(300);
	QCOMPARE(located + unavailable, 2);
}

/*
 * A fetch stamp from the future is not a fresh one.
 *
 * The tray's staleness is `(now - oldest) > threshold`, and that goes
 * negative when the clock has moved back under a stored stamp --
 * negative is not greater than the threshold, so the tray called old
 * data fresh.
 *
 * THE WORSE POLARITY of the pair found together. The band stall of sec
 * 16.81 merely stopped working; this one reassures, on the surface its
 * own comment calls the likelier place for a stale number to be
 * believed because it is glanced at rather than read.
 *
 * Android restores the RTC at boot and the network corrects it after,
 * so a stamp written in between is ahead of the clock that follows it.
 */
void test_window::the_tray_does_not_call_a_future_stamp_fresh() {
	bbq_tray_icon tray;

	const qint64 now = QDateTime::currentSecsSinceEpoch();
	bbq_series ahead = bandful(bbq_band::observed, now - 3600, 4);
	ahead.set_fetched_utc(now + 3 * 3600);

	bbq_composite future;
	future.set_series(ahead);
	tray.show_state(future, QString());

	QVERIFY2(tray.toolTip().contains(QStringLiteral("STALE")),
	         qPrintable(QStringLiteral("a stamp three hours in the future "
	                                   "reads as fresh: %1")
	                            .arg(tray.toolTip())));

	/*
	 * AND IT DOES NOT CONTRADICT ITSELF. The age comes from the same
	 * subtraction, and bbq_describe_duration answers "no time at all"
	 * for a negative span -- correct in isolation, and in this sentence
	 * it reads as freshly fetched, right beside the word STALE.
	 */
	QVERIFY2(!tray.toolTip().contains(QStringLiteral("no time at all")),
	         qPrintable(QStringLiteral("the tooltip says STALE and no time "
	                                   "at all old together: %1")
	                            .arg(tray.toolTip())));

	/*
	 * And a stamp from a moment ago still reads fresh, or this is a
	 * guard that calls everything stale.
	 */
	bbq_series just_now = bandful(bbq_band::observed, now - 3600, 4);
	just_now.set_fetched_utc(now - 60);

	bbq_composite recent;
	recent.set_series(just_now);
	tray.show_state(recent, QString());
	QVERIFY2(!tray.toolTip().contains(QStringLiteral("STALE")),
	         qPrintable(QStringLiteral("a fetch a minute ago reads as stale: "
	                                   "%1").arg(tray.toolTip())));
}

/*
 * The widget render is checked for its SETTINGS and never for its
 * result (project.md sec 16.109.3).
 *
 * bbq_write_widget_picture is entirely inside #ifdef Q_OS_ANDROID, so
 * nothing on a desktop can call it, and the tests around it check what
 * bbq_pose_graph_for_picture changes and puts back. None of them looks
 * at the picture -- and the posing can be perfect while the picture is
 * wrong, which is how sec 16.109 went unseen.
 *
 * This renders the posed graph over the scrim the widget uses and asks
 * two things of it: that the temperature curve is THERE, and that its
 * colour clears the floor against the ground it lands on. That second
 * is the whole point of the contrast clamp, and it is the reason the
 * poser takes a ground at all.
 */
void test_window::the_posed_picture_draws_a_curve_that_clears_its_ground() {
	bbq_forecast_graph graph;
	graph.set_theme(bbq_theme::dark);

	/*
	 * Anchored to now, because the poser follows the present for the
	 * duration of a render -- a fixture in 2020 draws an empty plot and
	 * looks like a defect (sec 16.105 is the same trap with a clock).
	 */
	const qint64 begin = QDateTime::currentSecsSinceEpoch() - 12 * 3600;

	std::vector<bbq_sample> samples;
	for (int at = 0; at < 3 * 24; ++at) {
		bbq_sample sample;
		sample.start_utc = begin + at * 3600;
		sample.duration_s = 3600;
		sample.temperature = 12.0 + 9.0 * std::sin(at / 6.0);
		sample.precip_rate = 0.0;
		sample.wind_kph = 7.0;
		samples.push_back(sample);
	}

	bbq_series band(bbq_band::hourly, QStringLiteral("test"));
	band.set_zone(bbq_utc());
	band.set_samples(std::move(samples));

	bbq_composite composite;
	composite.set_series(std::move(band));
	graph.set_composite(composite);

	/*
	 * A MID-LUMINANCE wallpaper, which is the hard one and not the
	 * obvious one. A pale ground was tried first and the control
	 * refused it: Weather Underground's red already clears #d8dce0 at
	 * 3.74, so the clamp would have had nothing to do and this test
	 * would have passed whether or not it ran.
	 *
	 * #636464 is LXQt's "Silver", which harmonization.md names as the
	 * measured worst case for exactly this reason -- a colour tuned to
	 * sit on near-black or near-white has nowhere to go in the middle.
	 * The red is at 1.15 against it.
	 */
	const QColor ground(0x63, 0x64, 0x64);
	const QSize shape(480, 260);

	const QColor unclamped = graph.palette_colours().temperature;

	bbq_pose_graph_for_picture(&graph, ground, 3.0, shape, QStringLiteral("17 C"));
	const QColor clamped = graph.palette_colours().temperature;

	/*
	 * THE CONTROL, and without it this test means nothing: the clamp
	 * has to have had something to do. If the unposed colour already
	 * cleared the ground then the assertion below would hold whether or
	 * not the clamp ran at all.
	 */
	QVERIFY2(bbq_contrast_ratio(unclamped, ground) < 3.0,
	         qPrintable(QStringLiteral("the fixture's ground is not hard "
	                                   "enough: %1 already clears it at %2")
	                            .arg(unclamped.name())
	                            .arg(bbq_contrast_ratio(unclamped, ground))));

	QVERIFY2(bbq_contrast_ratio(clamped, ground) >= 3.0,
	         qPrintable(QStringLiteral("the posed curve colour %1 is at %2 "
	                                   "against its ground")
	                            .arg(clamped.name())
	                            .arg(bbq_contrast_ratio(clamped, ground))));

	/* And it is actually drawn: the picture must carry that colour. */
	QImage picture(shape, QImage::Format_ARGB32_Premultiplied);
	picture.fill(bbq_widget_scrim(ground));
	graph.render(&picture, QPoint(), QRegion(), QWidget::DrawChildren);

	/*
	 * NEAR the colour rather than equal to it. The curve is a two-pixel
	 * antialiased line at a fractional position, so it need never cover
	 * a whole pixel and an exact match can be nought while the curve is
	 * plainly drawn -- which is what the first version of this
	 * asserted, and it failed on a picture that was correct.
	 */
	int curve_pixels = 0;
	for (int y = 0; y < picture.height(); ++y) {
		for (int x = 0; x < picture.width(); ++x) {
			const QColor at = picture.pixelColor(x, y);
			const int away = qMax(qMax(qAbs(at.red() - clamped.red()),
			                           qAbs(at.green() - clamped.green())),
			                      qAbs(at.blue() - clamped.blue()));
			if (away < 24) {
				++curve_pixels;
			}
		}
	}

	QVERIFY2(curve_pixels > 50,
	         qPrintable(QStringLiteral("only %1 pixel(s) of the posed curve "
	                                   "colour are in the picture, so the "
	                                   "widget would show no weather")
	                            .arg(curve_pixels)));
}

/*
 * A halo and a sample dot's ring are drawn in the ground they sit on,
 * and in a widget render that is not the palette's background
 * (project.md sec 16.109).
 *
 * The widget draws over a scrim that is the wallpaper's own colour, so
 * on a light wallpaper the dark theme's background -- used for both --
 * put a black outline round the curve and black bumps where the sample
 * dots were. Both exist to SEPARATE what they are under from what it
 * crosses, and a colour that is not the ground cannot do that.
 *
 * Asserted on the picture rather than on the rule alone: the dark
 * background must not appear in a render posed against a pale ground.
 * The axis text is a different colour and is clamped against the same
 * ground, so it cannot supply a false pass.
 */
void test_window::a_widget_render_halos_in_the_ground_it_lands_on() {
	bbq_forecast_graph graph;
	graph.set_theme(bbq_theme::dark);

	const QColor dark_background = graph.palette_colours().background;

	const qint64 begin = QDateTime::currentSecsSinceEpoch() - 12 * 3600;
	std::vector<bbq_sample> samples;
	for (int at = 0; at < 3 * 24; ++at) {
		bbq_sample sample;
		sample.start_utc = begin + at * 3600;
		sample.duration_s = 3600;
		sample.temperature = 12.0 + 9.0 * std::sin(at / 6.0);
		sample.precip_rate = 0.0;
		sample.wind_kph = 7.0;
		samples.push_back(sample);
	}

	bbq_series band(bbq_band::hourly, QStringLiteral("test"));
	band.set_zone(bbq_utc());
	band.set_samples(std::move(samples));

	bbq_composite composite;
	composite.set_series(std::move(band));
	graph.set_composite(composite);

	/*
	 * The control comes first: unposed, the graph must USE that dark
	 * background, or the assertion below would hold against a render
	 * that had simply stopped drawing.
	 */
	graph.resize(480, 260);
	const QImage plain = graph.grab().toImage();

	int dark_on_screen = 0;
	for (int y = 0; y < plain.height(); ++y) {
		for (int x = 0; x < plain.width(); ++x) {
			if (plain.pixelColor(x, y) == dark_background) {
				++dark_on_screen;
			}
		}
	}

	QVERIFY2(dark_on_screen > 1000,
	         qPrintable(QStringLiteral("the on-screen graph shows only %1 "
	                                   "pixel(s) of its own background, so "
	                                   "this test cannot tell it apart")
	                            .arg(dark_on_screen)));

	/* Posed for a pale wallpaper, it must not appear at all. */
	const QColor ground(0xd8, 0xdc, 0xe0);
	const QSize shape(480, 260);
	bbq_pose_graph_for_picture(&graph, ground, 3.0, shape, QStringLiteral("17 C"));

	QImage picture(shape, QImage::Format_ARGB32_Premultiplied);
	picture.fill(bbq_widget_scrim(ground));
	graph.render(&picture, QPoint(), QRegion(), QWidget::DrawChildren);

	int warts = 0;
	for (int y = 0; y < picture.height(); ++y) {
		for (int x = 0; x < picture.width(); ++x) {
			if (picture.pixelColor(x, y) == dark_background) {
				++warts;
			}
		}
	}

	if (warts > 0) {
		QFAIL(qPrintable(QStringLiteral(
		        "%1 pixel(s) of the dark plot background are in a render over "
		        "a pale wallpaper: the halo and the dot rings are not using "
		        "the ground they land on").arg(warts)));
	}
}

