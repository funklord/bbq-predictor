#include <QApplication>
#include <QFile>
#include <QGestureEvent>
#include <QImage>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <QPainter>
#include <QSet>
#include <QTemporaryDir>
#include <QTest>
#include <QWheelEvent>

#include <QGuiApplication>
#include <QPalette>
#include <QStyleHints>

#include <QAccessible>
#include <QLabel>
#include <QScrollBar>
#include <QSlider>

#include "graph/forecast_graph.h"
#include "graph/simplify.h"
#include "graph/sweep.h"
#include "model/band_file.h"
#include "model/composite.h"
#include "model/grill.h"
#include <QTimeZone>
#include "ui/accessibility.h"
#include "ui/theme.h"

/*
 * Panning and zooming (project.md sec 13).
 *
 * This is the only widget test in the suite, and it exists because the
 * gesture handlers are the most interaction-heavy code in the project
 * and were verified by rendering pictures and reasoning about them.
 * Rendering shows that a view was honoured; it does not show that the
 * arithmetic behind the gesture is right, and the anchor invariant
 * below is exactly the kind of thing that looks correct in a screenshot
 * while being subtly wrong.
 *
 * The handlers are protected, so they are reached through a subclass
 * rather than by faking events through the window system -- there is no
 * window manager here and a synthetic click would be testing Qt rather
 * than this code.
 */
class probe : public bbq_forecast_graph {
public:
	using bbq_forecast_graph::mouseMoveEvent;
	using bbq_forecast_graph::mousePressEvent;
	using bbq_forecast_graph::mouseReleaseEvent;
	using bbq_forecast_graph::wheelEvent;
	using bbq_forecast_graph::event;
};

/*
 * Counts the repaints update() actually causes, which grab() cannot show
 * -- it paints on demand whether or not anything asked for one. So this
 * one is shown and driven through the event loop instead.
 */
class counting_probe : public probe {
public:
	int paints = 0;

protected:
	void paintEvent(QPaintEvent *event) override {
		++paints;
		bbq_forecast_graph::paintEvent(event);
	}
};

class test_view : public QObject {
	Q_OBJECT

private slots:
	void bbq_flatten_matches_qt();
	void the_sample_dots_follow_a_theme_change();
	void a_sample_dot_lands_on_its_reading_at_any_ratio();
	void a_pointer_move_inside_one_column_repaints_nothing();
	void the_readout_sits_under_the_pointer_on_both_layouts();
	void the_filled_halo_covers_every_pixel_the_ink_touches();
	void the_filled_halo_coalesces_a_flat_run();
	void the_filled_halo_is_the_shape_of_the_stroke_it_replaces();
	void the_filled_halo_keeps_its_shape_on_a_scaled_display();
	void a_dot_stamp_carries_the_ratio_it_was_rendered_at();
	void a_caption_box_knows_when_a_line_crosses_it();
	void a_rain_overlay_that_repeats_the_forecast_is_not_drawn();
	void bbq_simplify_keeps_every_point_within_tolerance();
	void bbq_simplify_keeps_what_a_curve_needs();
	void a_fresh_graph_follows_the_clock();
	void the_span_is_bounded_at_both_ends();
	void zooming_holds_the_moment_under_the_cursor();
	void pinching_holds_the_moment_under_the_fingers();
	void a_pinch_moving_sideways_carries_the_moment_along();
	void a_finger_left_down_after_a_pinch_does_not_drag();
	void dragging_moves_time_with_the_hand();
	void double_click_comes_back_to_now();
	void a_theme_setting_lands_somewhere_defined();
	void automatic_never_answers_unknown();
	void automatic_releases_the_override();

	/*
	 * The home-screen widget's ground (sec 16.23).
	 */
	void the_ground_is_painted_unless_it_is_turned_off();
	void no_day_name_is_drawn_where_the_reading_goes();
	void no_day_name_is_drawn_under_an_axis_label();
	void the_wind_scale_has_a_row_of_its_own();
	void a_parked_readout_does_not_cross_the_scale_labels();
	void a_screen_reader_is_told_the_reading();
	void the_keys_step_the_readout_between_samples();
	void the_keys_carry_the_view_past_its_edge();

	/*
	 * A grilling window's edge rules, and the clipping (sec 16.30.1).
	 */
	void a_window_boundary_in_view_is_drawn();
	void a_window_running_off_the_edge_draws_no_rule_there();
	void a_window_lands_where_it_lands_whatever_range_was_asked();
	void the_curve_clears_the_floor_against_whatever_it_crosses();
	void a_readout_too_wide_to_fit_keeps_its_left_edge();
	void a_column_holding_several_samples_reads_as_a_range();
	void day_furniture_goes_away_once_the_days_would_crowd();
	void the_window_scan_is_kept_and_forgotten_with_the_composite();

	/*
	 * The contrast clamp the home-screen picture draws through
	 * (sec 16.25).
	 */
	void the_contrast_ratio_agrees_with_a_published_pair();
	void an_ink_is_walked_until_it_clears_the_floor();
	void a_clamped_palette_lifts_the_curve_and_leaves_furniture();
	void naming_no_ground_leaves_every_colour_where_it_was();

	/*
	 * Tier 4: the scheme a TDE or KDE 3 desktop writes to kdeglobals,
	 * which is the only place it says so. The parser takes its sources
	 * as an argument precisely so this runs without such a desktop.
	 */
	void the_desktops_own_colours_are_read_when_qt_says_nothing();
	void a_light_scheme_in_the_same_format_reads_light();
	void the_colours_decide_and_the_scheme_name_does_not();
	void the_keys_are_taken_from_general_and_not_another_section();
	void a_file_that_cannot_be_read_abstains_rather_than_guessing();
	void a_half_written_scheme_abstains_and_the_next_file_answers();

	/* The second dialect: LXQt states the same thing another way. */
	void an_lxqt_palette_is_read_though_it_spells_it_differently();
	void an_lxqt_light_palette_reads_light();
	void an_lxqt_file_named_light_holding_dark_colours_reads_dark();
	void the_applied_lxqt_palette_is_read_from_lxqt_conf_itself();
	void every_day_boundary_is_local_midnight();
	void the_short_night_is_twenty_three_hours();
	void the_long_night_is_twenty_five_hours();
	void a_boundary_on_the_left_edge_is_kept();
	void the_count_is_bounded();
	void a_slider_reports_no_value_to_accessibility();
	void the_temperature_line_survives_a_certain_downpour();
	void showing_the_wind_does_not_touch_the_temperature_line();
	void zoomed_out_the_day_s_range_is_drawn_behind_the_mean();
	void a_day_view_draws_no_range_band();
	void radar_s_rain_is_the_rain_at_every_zoom();
	void an_observation_keeps_its_rain_under_radar();
	void radar_s_last_step_does_not_erase_the_next_hour();
	void the_curve_does_not_shimmer_as_the_view_moves();
	void the_band_owning_an_instant_gives_its_knot();
	void a_band_file_reads_back_what_was_written();
	void a_band_file_that_is_not_one_is_refused();
	void the_sweep_finds_the_flicker_it_was_written_for();
	void panning_does_not_change_what_is_drawn_at_an_edge();
	void a_pixel_sized_font_is_scaled_rather_than_refused();

private:
	static void paint_once(probe &graph);
	static double seconds_per_pixel(const probe &graph);
	static double time_under(const probe &graph, double x);
	static void pinch(probe &graph, double last_x, double x, double scale);
};

/*
 * One pinch update, as Qt delivers it: centre points in SCREEN
 * coordinates, and a scale that is the change since the last update.
 * The widget is moved off the screen's origin first by each caller, so
 * a handler reading the points as its own coordinates is caught.
 */
void test_view::pinch(probe &graph, double last_x, double x, double scale) {
	QPinchGesture gesture;
	gesture.setLastCenterPoint(graph.mapToGlobal(QPointF(last_x, 150.0)));
	gesture.setCenterPoint(graph.mapToGlobal(QPointF(x, 150.0)));
	gesture.setLastScaleFactor(1.0);
	gesture.setScaleFactor(scale);
	QGestureEvent event(QList<QGesture *>{&gesture});
	QVERIFY(graph.event(&event));
}

void test_view::paint_once(probe &graph) {
	/*
	 * The handlers need the plot rectangle, and it is decided during
	 * painting because the right margin is measured from the gutter
	 * text. Grabbing is how a paint is forced without a window manager.
	 */
	graph.resize(900, 400);
	graph.grab();
}

double test_view::seconds_per_pixel(const probe &graph) {
	return static_cast<double>(graph.view_span_s()) / graph.plot_rect().width();
}

double test_view::time_under(const probe &graph, double x) {
	const double offset = x - graph.plot_rect().left();
	return graph.view_from_utc() + offset * seconds_per_pixel(graph);
}

void test_view::a_fresh_graph_follows_the_clock() {
	probe graph;
	paint_once(graph);

	QVERIFY(graph.is_following_now());

	/*
	 * The layout supplies the span a fresh window opens at, and the
	 * window tracks the clock until somebody touches it (sec 13).
	 */
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	QVERIFY(qAbs(graph.view_from_utc() - (now - 3 * 3600)) <= 2);
	QCOMPARE(graph.view_span_s(), static_cast<qint64>(24 * 3600));
}

void test_view::the_span_is_bounded_at_both_ends() {
	probe graph;
	paint_once(graph);

	graph.set_view(1000000, 1);
	QVERIFY2(graph.view_span_s() >= 15 * 60,
	         "the span was allowed below the floor, where a pixel is less "
	         "than a second and there is nothing finer to look at");

	graph.set_view(1000000, 500LL * 365 * 24 * 3600);
	QVERIFY2(graph.view_span_s() <= 10LL * 365 * 24 * 3600,
	         "the span was allowed past the ceiling, where the whole "
	         "history is one column of ink");

	/* Touching the view stops it following the clock. */
	QVERIFY(!graph.is_following_now());
}

void test_view::zooming_holds_the_moment_under_the_cursor() {
	probe graph;
	paint_once(graph);

	graph.set_view(1000000, 24 * 3600);

	/*
	 * The invariant that makes zooming feel right: whatever is under the
	 * pointer stays under it. Zooming about the centre instead slides
	 * the thing being examined away exactly while it is examined -- and
	 * a screenshot of the result looks perfectly reasonable either way,
	 * which is why this is asserted rather than looked at.
	 */
	const double cursor = graph.plot_rect().left() + 300.0;
	const double before = time_under(graph, cursor);

	for (int step = 0; step < 4; ++step) {
		QWheelEvent zoom_in(QPointF(cursor, 100.0), QPointF(cursor, 100.0),
		                    QPoint(0, 0), QPoint(0, 120), Qt::NoButton,
		                    Qt::NoModifier, Qt::NoScrollPhase, false);
		graph.wheelEvent(&zoom_in);
	}

	const double zoomed = time_under(graph, cursor);
	QVERIFY(graph.view_span_s() < 24 * 3600);

	/* Within a second of a pixel's worth of time. */
	QVERIFY2(qAbs(zoomed - before) < seconds_per_pixel(graph) + 1.0,
	         "the moment under the cursor moved while zooming about it");

	/* And back out again, to the same moment. */
	for (int step = 0; step < 4; ++step) {
		QWheelEvent zoom_out(QPointF(cursor, 100.0), QPointF(cursor, 100.0),
		                     QPoint(0, 0), QPoint(0, -120), Qt::NoButton,
		                     Qt::NoModifier, Qt::NoScrollPhase, false);
		graph.wheelEvent(&zoom_out);
	}

	QVERIFY(qAbs(time_under(graph, cursor) - before) <
	        seconds_per_pixel(graph) + 1.0);
}

void test_view::pinching_holds_the_moment_under_the_fingers() {
	/*
	 * Sec 13.1.2. On the Fold the plot slid away from the fingers; this
	 * is the wheel's invariant asked of a pinch, at a centre the widget
	 * and the screen disagree about.
	 */
	probe graph;
	graph.move(240, 130);
	paint_once(graph);
	QVERIFY(graph.mapToGlobal(QPointF(0, 0)).x() > 100.0);

	const double fingers = graph.plot_rect().left() + 300.0;
	const double before = time_under(graph, fingers);

	for (int step = 0; step < 4; ++step) {
		pinch(graph, fingers, fingers, 1.25);
	}
	QVERIFY(graph.view_span_s() < 24 * 3600 * 0.5);
	QVERIFY2(qAbs(time_under(graph, fingers) - before) < seconds_per_pixel(graph) + 1.0,
	         "the moment under the fingers moved while pinching about it");

	for (int step = 0; step < 4; ++step) {
		pinch(graph, fingers, fingers, 0.8);
	}
	QVERIFY(qAbs(time_under(graph, fingers) - before) < seconds_per_pixel(graph) + 1.0);
}

void test_view::a_pinch_moving_sideways_carries_the_moment_along() {
	/*
	 * Two fingers moving together while they spread: the moment that
	 * was under them is under them where they have got to.
	 */
	probe graph;
	graph.move(240, 130);
	paint_once(graph);

	const double was = graph.plot_rect().left() + 300.0;
	const double now = was + 80.0;
	const double before = time_under(graph, was);

	pinch(graph, was, now, 1.5);
	QVERIFY2(qAbs(time_under(graph, now) - before) < seconds_per_pixel(graph) + 1.0,
	         "the moment under the fingers stayed behind when they moved");
}

void test_view::a_finger_left_down_after_a_pinch_does_not_drag() {
	/*
	 * The first finger of a pinch is a mouse press too. Its drag kept
	 * the view's start from before the pinch, so moving that finger
	 * afterwards panned from the old start at the new scale.
	 */
	probe graph;
	graph.move(240, 130);
	paint_once(graph);

	const double x = graph.plot_rect().left() + 300.0;
	QMouseEvent press(QEvent::MouseButtonPress, QPointF(x, 150.0), QPointF(x, 150.0),
	                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	graph.mousePressEvent(&press);

	pinch(graph, x, x, 2.0);
	const qint64 from = graph.view_from_utc();

	QMouseEvent move(QEvent::MouseMove, QPointF(x + 40.0, 150.0), QPointF(x + 40.0, 150.0),
	                 Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
	graph.mouseMoveEvent(&move);
	QCOMPARE(graph.view_from_utc(), from);
}

void test_view::dragging_moves_time_with_the_hand() {
	probe graph;
	paint_once(graph);

	graph.set_view(1000000, 24 * 3600);

	const double grab_x = graph.plot_rect().left() + 400.0;
	const double grabbed = time_under(graph, grab_x);
	const double per_pixel = seconds_per_pixel(graph);

	QMouseEvent press(QEvent::MouseButtonPress, QPointF(grab_x, 100.0),
	                  QPointF(grab_x, 100.0), Qt::LeftButton, Qt::LeftButton,
	                  Qt::NoModifier);
	graph.mousePressEvent(&press);

	/* Thrown 150 pixels to the right: time under the hand goes with it. */
	const double moved_x = grab_x + 150.0;
	QMouseEvent move(QEvent::MouseMove, QPointF(moved_x, 100.0),
	                 QPointF(moved_x, 100.0), Qt::NoButton, Qt::LeftButton,
	                 Qt::NoModifier);
	graph.mouseMoveEvent(&move);

	QCOMPARE(graph.view_span_s(), static_cast<qint64>(24 * 3600));
	QVERIFY2(qAbs(time_under(graph, moved_x) - grabbed) < per_pixel + 1.0,
	         "the plot did not track the hand: the moment grabbed is no "
	         "longer under the pointer that grabbed it");

	QMouseEvent release(QEvent::MouseButtonRelease, QPointF(moved_x, 100.0),
	                    QPointF(moved_x, 100.0), Qt::LeftButton, Qt::NoButton,
	                    Qt::NoModifier);
	graph.mouseReleaseEvent(&release);

	/* Released, so further movement is a hover and not a pan. */
	const qint64 settled = graph.view_from_utc();
	QMouseEvent hover(QEvent::MouseMove, QPointF(moved_x + 200.0, 100.0),
	                  QPointF(moved_x + 200.0, 100.0), Qt::NoButton,
	                  Qt::NoButton, Qt::NoModifier);
	graph.mouseMoveEvent(&hover);
	QCOMPARE(graph.view_from_utc(), settled);
}

void test_view::double_click_comes_back_to_now() {
	probe graph;
	paint_once(graph);

	graph.set_view(1000000, 3600);
	QVERIFY(!graph.is_following_now());

	graph.follow_now();

	QVERIFY(graph.is_following_now());
	QCOMPARE(graph.view_span_s(), static_cast<qint64>(24 * 3600));

	const qint64 now = QDateTime::currentSecsSinceEpoch();
	QVERIFY(qAbs(graph.view_from_utc() - (now - 3 * 3600)) <= 2);
}

void test_view::a_theme_setting_lands_somewhere_defined() {
	QCOMPARE(bbq_theme_resolve(QStringLiteral("light")), bbq_theme::light);
	QCOMPARE(bbq_theme_resolve(QStringLiteral("dark")), bbq_theme::dark);
	QCOMPARE(bbq_theme_resolve(QStringLiteral("auto")), bbq_theme::automatic);

	/*
	 * A config file is edited by hand. "Dark ", "DARK" and a typo must
	 * all land somewhere defined rather than somewhere undefined -- the
	 * same rule the layout setting follows, and the reason both read
	 * through a resolver instead of comparing strings at the call site.
	 */
	QCOMPARE(bbq_theme_resolve(QStringLiteral("  DARK ")), bbq_theme::dark);
	QCOMPARE(bbq_theme_resolve(QStringLiteral("Light")), bbq_theme::light);
	QCOMPARE(bbq_theme_resolve(QString()), bbq_theme::automatic);
	QCOMPARE(bbq_theme_resolve(QStringLiteral("midnight")), bbq_theme::automatic);
}

void test_view::automatic_never_answers_unknown() {
	QCOMPARE(bbq_theme_scheme(bbq_theme::light), Qt::ColorScheme::Light);
	QCOMPARE(bbq_theme_scheme(bbq_theme::dark), Qt::ColorScheme::Dark);

	/*
	 * Qt returns Unknown where the platform has no opinion, and a caller
	 * choosing a palette has to pick something. Leaving three cases for
	 * a two-valued question would push the same decision out to every
	 * call site, differently each time.
	 */
	const Qt::ColorScheme resolved = bbq_theme_scheme(bbq_theme::automatic);
	QVERIFY(resolved == Qt::ColorScheme::Light ||
	        resolved == Qt::ColorScheme::Dark);
}

void test_view::automatic_releases_the_override() {
	/*
	 * Asserted on the PALETTE, not on the colour-scheme hint.
	 *
	 * The hint is advisory and a platform may ignore it: offscreen does,
	 * reporting Unknown straight after setColorScheme(Dark). That is not
	 * a fault to work around -- it is the reason bbq_theme_apply sets a
	 * palette explicitly rather than asking and hoping, which the first
	 * rendering had already shown when the graph went dark and the
	 * controls stayed light.
	 *
	 * So the test checks the thing that carries the theme. Asserting on
	 * the hint would have passed on a platform that honours it and
	 * failed on one that does not, while telling us nothing about what
	 * the user sees on either.
	 */
	bbq_theme_apply(bbq_theme::dark);
	const QColor dark_window = QGuiApplication::palette().color(QPalette::Window);

	bbq_theme_apply(bbq_theme::light);
	const QColor light_window = QGuiApplication::palette().color(QPalette::Window);

	QVERIFY2(dark_window != light_window,
	         "light and dark produced the same window colour");
	QVERIFY2(dark_window.lightness() < light_window.lightness(),
	         "the dark scheme is not darker than the light one");

	/*
	 * Automatic resolves to one of the two rather than to a third thing,
	 * so whatever the device says, the applet has a palette.
	 */
	bbq_theme_apply(bbq_theme::automatic);
	const QColor automatic_window =
	        QGuiApplication::palette().color(QPalette::Window);

	QVERIFY(automatic_window == dark_window || automatic_window == light_window);
}

/*
 * The day boundaries, and the reason these exist at all.
 *
 * Stockholm is the location this project was written for and it keeps
 * summer time, so both changeover nights are real here: the clocks go
 * forward on the last Sunday of March and back on the last Sunday of
 * October. A stride of 86400 seconds walks off the boundary on the
 * first of those and stays off it, which is a fault that appears twice
 * a year in a build nobody touched.
 *
 * The zone is NAMED rather than taken from the machine. A test that
 * asked the system for its timezone would pass in Stockholm, pass
 * uselessly in UTC where there is no transition to get wrong, and be
 * unreproducible everywhere else.
 */
namespace {

const QTimeZone stockholm(QByteArrayLiteral("Europe/Stockholm"));

qint64 at_local(int year, int month, int day, int hour = 0) {
	const QDateTime when(QDate(year, month, day), QTime(hour, 0), stockholm);
	return when.toSecsSinceEpoch();
}

} // namespace

void test_view::every_day_boundary_is_local_midnight() {
	QVERIFY(stockholm.isValid());

	const qint64 from = at_local(2026, 3, 26, 9);
	const qint64 to = at_local(2026, 4, 2, 9);

	const std::vector<qint64> found = bbq_day_boundaries(from, to, stockholm);

	QCOMPARE(static_cast<int>(found.size()), 7);

	for (qint64 when : found) {
		const QDateTime local = QDateTime::fromSecsSinceEpoch(when, stockholm);
		QCOMPARE(local.time(), QTime(0, 0));
	}
}

void test_view::the_short_night_is_twenty_three_hours() {
	/*
	 * 29 March 2026, the spring transition: 02:00 becomes 03:00, so the
	 * gap from that midnight to the next is 23 hours. The assertion is
	 * on the GAP rather than on the timestamp, because that is what a
	 * fixed stride would get wrong.
	 */
	const std::vector<qint64> found =
	        bbq_day_boundaries(at_local(2026, 3, 28, 12),
	                           at_local(2026, 3, 31, 12), stockholm);

	QCOMPARE(static_cast<int>(found.size()), 3);
	QCOMPARE(found.at(1) - found.at(0), 23 * 3600);
	QCOMPARE(found.at(2) - found.at(1), 24 * 3600);
}

void test_view::the_long_night_is_twenty_five_hours() {
	/* 25 October 2026, the autumn transition: 03:00 becomes 02:00. */
	const std::vector<qint64> found =
	        bbq_day_boundaries(at_local(2026, 10, 24, 12),
	                           at_local(2026, 10, 27, 12), stockholm);

	QCOMPARE(static_cast<int>(found.size()), 3);
	QCOMPARE(found.at(1) - found.at(0), 25 * 3600);
	QCOMPARE(found.at(2) - found.at(1), 24 * 3600);
}

void test_view::a_boundary_on_the_left_edge_is_kept() {
	/*
	 * A view starting exactly at midnight has a boundary there, and
	 * dropping it would leave the leftmost day unnamed. The right edge
	 * is the other way round: the range is half open, so a boundary
	 * exactly at `to` belongs to the next view rather than this one.
	 */
	const qint64 midnight = at_local(2026, 6, 1);

	const std::vector<qint64> inclusive =
	        bbq_day_boundaries(midnight, at_local(2026, 6, 2), stockholm);
	QCOMPARE(static_cast<int>(inclusive.size()), 1);
	QCOMPARE(inclusive.at(0), midnight);

	const std::vector<qint64> empty =
	        bbq_day_boundaries(midnight, midnight, stockholm);
	QVERIFY(empty.empty());
}

void test_view::the_count_is_bounded() {
	/* Ten years asked for, and the cap is what comes back. */
	const std::vector<qint64> found =
	        bbq_day_boundaries(at_local(2026, 1, 1), at_local(2036, 1, 1),
	                           stockholm, 400);

	QCOMPARE(static_cast<int>(found.size()), 400);
}


void test_view::a_slider_reports_no_value_to_accessibility() {
	/*
	 * Sec 10.6. Qt's Android bridge builds an AccessibilityNodeInfo
	 * RangeInfo for any widget whose accessible interface offers a
	 * VALUE, using a constructor that does not exist before API 33, and
	 * aborts the process when it fails. The workaround hands those
	 * widgets an interface with no value interface at all.
	 *
	 * That property is what this checks. It cannot check the Android
	 * half -- there is no Android here -- but it checks the half that
	 * was written, and the half that would silently stop working if a
	 * later Qt returned something else from QAccessibleWidget.
	 */
	QSlider slider;
	QScrollBar bar;
	QLabel label;

	QAccessibleInterface *from_slider =
	        bbq_accessible_without_value(QString(), &slider);
	QVERIFY2(from_slider != nullptr, "the factory declined a slider");
	QVERIFY2(from_slider->valueInterface() == nullptr,
	         "a slider still offers a value, which is what crashes Android");

	/*
	 * The scrollbar matters more than the slider: Qt creates those
	 * itself inside every scrollable view, so no application choice
	 * avoids them.
	 */
	QAccessibleInterface *from_bar = bbq_accessible_without_value(QString(), &bar);
	QVERIFY2(from_bar != nullptr, "the factory declined a scrollbar");
	QVERIFY2(from_bar->valueInterface() == nullptr,
	         "a scrollbar still offers a value");

	/*
	 * Everything else is left to Qt. Declining is how the workaround
	 * stays narrow: a factory that answered for every object would
	 * replace accessibility wholesale rather than withhold one field.
	 */
	QVERIFY2(bbq_accessible_without_value(QString(), &label) == nullptr,
	         "the factory answered for a widget it has no business with");

	/*
	 * HANDED TO THEIR OWNER, which is not the same as deleted.
	 *
	 * In the running program Qt's accessibility cache owns whatever a
	 * factory returns. This test calls the factory directly and
	 * registered nothing, so the two interfaces were nobody's -- leaked
	 * until a sanitizer run said so: 240 bytes in 8 allocations, the
	 * two objects and what QAccessibleWidget hangs off them.
	 *
	 * `delete` does not compile here, and that is Qt being explicit
	 * rather than awkward: `~QAccessibleInterface` is PROTECTED, which
	 * says the cache destroys these and a caller does not. So they are
	 * registered and released through the same door they would take in
	 * the application.
	 */
	QAccessible::deleteAccessibleInterface(
	        QAccessible::registerAccessibleInterface(from_slider));
	QAccessible::deleteAccessibleInterface(
	        QAccessible::registerAccessibleInterface(from_bar));
}

/*
 * Its own main, so the platform is chosen here rather than depending on
 * whatever ran it. Widgets need a QApplication; offscreen needs no
 * display.
 */
void test_view::the_temperature_line_survives_a_certain_downpour() {
	/*
	 * Red on top of blue, asserted in pixels (project.md sec 3.19).
	 *
	 * Rain chance used to have a panel of its own, where nothing could
	 * hide behind it, and it was drawn last. Sharing the plot at full
	 * height it would cover the temperature line on any hour the chance
	 * was high -- which is to say on exactly the hours somebody is
	 * looking at the chart to decide about.
	 *
	 * A dry forecast cannot ask this question: with no rain the area is
	 * flat against the bottom and the line is untouched however the
	 * painting is ordered. So the fixture is certain rain, which is the
	 * case where the wrong order and the right one differ.
	 */
	probe graph;

	std::vector<bbq_sample> samples;
	for (int i = 0; i < 24; ++i) {
		bbq_sample sample;
		sample.start_utc = 1600000000 + i * 3600;
		sample.duration_s = 3600;
		sample.temperature = 15.0 + (i % 6);
		sample.precip_chance = 100.0;
		sample.precip_rate = 8.0;
		samples.push_back(sample);
	}

	bbq_series band(bbq_band::hourly, QStringLiteral("test"));
	band.set_samples(std::move(samples));

	bbq_composite composite;
	composite.set_series(std::move(band));
	graph.set_composite(composite);

	graph.resize(900, 400);
	graph.set_view(1600000000, 12 * 3600);

	const QImage shot = graph.grab().toImage();

	/*
	 * The temperature red, exactly. A wash drawn over it would blend
	 * rather than cover, so the test is for the colour ARRIVING
	 * unmixed -- which is what "on top" means and what a blend would
	 * quietly fail.
	 */
	const QRgb wanted = qRgb(0xd5, 0x20, 0x2a);
	int found = 0;
	for (int y = 0; y < shot.height(); ++y) {
		for (int x = 0; x < shot.width(); ++x) {
			if (shot.pixel(x, y) == wanted) {
				++found;
			}
		}
	}

	QVERIFY2(found > 100,
	         qPrintable(QStringLiteral("the temperature line is not drawn over "
	                                   "the rain: %1 unmixed red pixels")
	                            .arg(found)));
}

/*
 * Pixels in one plot column that the temperature ink or its range band
 * reached: red well above green and blue. The light scheme's ground and
 * grid are grey, and these fixtures are dry, so nothing else is red.
 */
static int reddish_in_column(const QImage &shot, int x, const QRect &plot) {
	int found = 0;
	for (int y = plot.top(); y <= plot.bottom(); ++y) {
		const QColor c = QColor::fromRgb(shot.pixel(x, y));
		if (c.red() - c.green() > 30 && c.red() - c.blue() > 30) {
			++found;
		}
	}
	return found;
}

/*
 * A daily cycle from -18 C to -2 C, hourly unless asked, for as many days,
 * with no rain. Cold on purpose: a warm dry fixture is a grilling
 * window every evening, and its wash is orange, which counts as red.
 */
static void set_daily_cycle(probe &graph, int days, int step_s = 3600) {
	const int per_day = 24 * 3600 / step_s;
	std::vector<bbq_sample> samples;
	for (int i = 0; i < days * per_day; ++i) {
		bbq_sample sample;
		sample.start_utc = 1600000000 + qint64(i) * step_s;
		sample.duration_s = step_s;
		sample.temperature = -10.0 + 8.0 * std::sin(2.0 * M_PI * (i % per_day) / per_day);
		sample.precip_chance = 0.0;
		sample.precip_rate = 0.0;
		samples.push_back(sample);
	}

	bbq_series band(bbq_band::hourly, QStringLiteral("test"));
	band.set_samples(std::move(samples));

	bbq_composite composite;
	composite.set_series(std::move(band));
	graph.set_composite(composite);
}

void test_view::zoomed_out_the_day_s_range_is_drawn_behind_the_mean() {
	/*
	 * Sec 13.2.1. Exactly one day per column: every column then holds
	 * 24 hourly samples of a whole cycle, whose mean is -10 C wherever
	 * the day starts, so the line alone is flat and a few pixels tall.
	 * The -18 to -2 C each column actually held is what the band adds.
	 * At half a day per column the means swing and the line itself
	 * runs up and down every column, which is why the span is set from
	 * the plot's own width.
	 */
	probe graph;
	graph.resize(520, 400);
	set_daily_cycle(graph, 1);
	graph.grab();
	const int width = graph.plot_rect().width();

	set_daily_cycle(graph, width + 2);
	graph.set_view(1600000000, qint64(width) * 24 * 3600);

	const QImage shot = graph.grab().toImage();
	const QRect plot = graph.plot_rect();
	QCOMPARE(plot.width(), width);
	const int x = plot.left() + plot.width() / 2;
	const int found = reddish_in_column(shot, x, plot);

	QVERIFY2(found > plot.height() / 3,
	         qPrintable(QStringLiteral("a column holding a whole day's swing "
	                                   "shows only %1 of %2 pixels of it")
	                            .arg(found)
	                            .arg(plot.height())));

	/*
	 * And the readout says the same range as the band, rather than the
	 * mean alone. The description is built from the readout's fields.
	 */
	graph.set_cursor_column(plot.width() / 2);
	graph.grab();
	const QString told = graph.accessibleDescription();
	QVERIFY2(told.contains(QStringLiteral("-10.0 C (-18.0 to -2.0)")), qPrintable(told));
}

void test_view::a_day_view_draws_no_range_band() {
	/*
	 * And where the samples only climb or fall through a column, the
	 * range is what the line already crosses there and its halo covers
	 * it. Five-minute samples at five days across the window put two or
	 * three in every column, on a cycle steep enough to spread them
	 * over pixels: none of it may reach past the line.
	 */
	probe graph;
	set_daily_cycle(graph, 7, 300);
	graph.resize(900, 400);
	graph.set_view(1600000000 + 24 * 3600, 5 * 24 * 3600);

	const QImage shot = graph.grab().toImage();
	const QRect plot = graph.plot_rect();
	int most = 0;
	for (int x = plot.left() + 10; x < plot.right() - 10; x += 7) {
		most = std::max(most, reddish_in_column(shot, x, plot));
	}

	QVERIFY2(most <= 12,
	         qPrintable(QStringLiteral("a five-day view drew %1 red pixels in "
	                                   "one column, more than a line")
	                            .arg(most)));
}

void test_view::radar_s_rain_is_the_rain_at_every_zoom() {
	/*
	 * Sec 3.18.2. A fifteen-minute nowcast saying 4 mm/h under a radar
	 * band saying 1. Within radar's reach a column's rain is radar's,
	 * replaced rather than maxed with the nowcast's: maxing let the
	 * columns holding a nowcast start say 4 and their neighbours 1, a
	 * pattern that moved with every zoom step and flickered on the Fold
	 * while pinching. The readout lands on those nowcast starts, so it
	 * is where the 4 showed.
	 */
	const qint64 start = 1600000000;
	std::vector<bbq_sample> coarse;
	for (int i = 0; i < 16; ++i) {
		bbq_sample sample;
		sample.start_utc = start + i * 900;
		sample.duration_s = 900;
		sample.temperature = 12.0;
		sample.precip_rate = 4.0;
		coarse.push_back(sample);
	}
	std::vector<bbq_sample> fine;
	for (int i = 0; i < 48; ++i) {
		bbq_sample sample;
		sample.start_utc = start + i * 300;
		sample.duration_s = 300;
		sample.precip_rate = 1.0;
		fine.push_back(sample);
	}
	bbq_series nowcast(bbq_band::nowcast, QStringLiteral("test"));
	nowcast.set_samples(std::move(coarse));
	bbq_series radar(bbq_band::nowcast_fine, QStringLiteral("test"));
	radar.set_samples(std::move(fine));
	bbq_composite composite;
	composite.set_series(std::move(nowcast));
	composite.set_series(std::move(radar));

	probe graph;
	graph.set_composite(composite);
	graph.resize(900, 400);

	const qint64 spans[] = {3600, 2 * 3600, 3 * 3600 + 600};
	for (qint64 span : spans) {
		graph.set_view(start + 1800, span);
		graph.grab();
		graph.set_cursor_column(graph.plot_rect().width() / 2);
		graph.grab();

		const QString told = graph.accessibleDescription();
		QVERIFY2(told.contains(QStringLiteral(" 1.0 mm/h")) &&
		                 !told.contains(QStringLiteral("4.0 mm/h")),
		         qPrintable(QStringLiteral("at a %1 s span: %2").arg(span).arg(told)));
	}
}

void test_view::an_observation_keeps_its_rain_under_radar() {
	/*
	 * Sec 3.18.3, the flicker left by the now marker. Radar begins
	 * before the last observations end; there the measured 3 mm/h is the
	 * rain, at every zoom, and radar's 0.5 is not.
	 */
	const qint64 start = 1600000000;
	std::vector<bbq_sample> measured;
	for (int i = 0; i < 12; ++i) {
		bbq_sample sample;
		sample.start_utc = start + i * 300;
		sample.duration_s = 300;
		sample.temperature = 12.0;
		sample.precip_rate = 3.0;
		measured.push_back(sample);
	}
	std::vector<bbq_sample> fine;
	for (int i = 0; i < 36; ++i) {
		bbq_sample sample;
		sample.start_utc = start + 40 + i * 300;
		sample.duration_s = 300;
		sample.precip_rate = 0.5;
		fine.push_back(sample);
	}
	bbq_series observed(bbq_band::observed, QStringLiteral("test"));
	observed.set_samples(std::move(measured));
	bbq_series radar(bbq_band::nowcast_fine, QStringLiteral("test"));
	radar.set_samples(std::move(fine));
	bbq_composite composite;
	composite.set_series(std::move(observed));
	composite.set_series(std::move(radar));

	probe graph;
	graph.set_composite(composite);
	graph.resize(900, 400);

	const qint64 spans[] = {1800, 3600, 2 * 3600};
	for (qint64 span : spans) {
		graph.set_view(start, span);
		graph.grab();
		/* A quarter of an hour in, well inside the observations. */
		graph.set_cursor_column(int(900.0 / span * graph.plot_rect().width()));
		graph.grab();

		const QString told = graph.accessibleDescription();
		QVERIFY2(told.contains(QStringLiteral(" 3.0 mm/h")),
		         qPrintable(QStringLiteral("at a %1 s span: %2").arg(span).arg(told)));
	}
}

void test_view::radar_s_last_step_does_not_erase_the_next_hour() {
	/*
	 * Sec 3.18.4, the shape on the Fold on 2026-10-29: an hourly band
	 * with rain from 14:00, under radar that says dry and ends at 13:50.
	 * At twenty minutes a column, wherever the column edges fall, the
	 * hour starting at 14:00 keeps its 4 mm/h. Radar used to speak for
	 * any column it touched, so the column holding its last step and
	 * the 14:00 start lost the hour's knot, and the rain hump came and
	 * went as the view moved.
	 */
	const qint64 noon = 1600000000 - 1600000000 % 3600;
	std::vector<bbq_sample> hours;
	for (int i = -2; i < 12; ++i) {
		bbq_sample sample;
		sample.start_utc = noon + i * 3600;
		sample.duration_s = 3600;
		sample.temperature = 9.0;
		sample.precip_rate = i >= 2 ? 4.0 : 0.0;
		hours.push_back(sample);
	}
	std::vector<bbq_sample> fine;
	for (int i = -1; i < 23; ++i) {
		bbq_sample sample;
		sample.start_utc = noon + i * 300;
		sample.duration_s = 300;
		sample.precip_rate = 0.0;
		fine.push_back(sample);
	}
	bbq_series hourly(bbq_band::hourly, QStringLiteral("test"));
	hourly.set_samples(std::move(hours));
	bbq_series radar(bbq_band::nowcast_fine, QStringLiteral("test"));
	radar.set_samples(std::move(fine));
	bbq_composite composite;
	composite.set_series(std::move(hourly));
	composite.set_series(std::move(radar));

	probe graph;
	graph.set_composite(composite);
	graph.resize(900, 400);
	graph.grab();
	const int width = graph.plot_rect().width();
	const qint64 per_column = 1200;

	for (qint64 shift = 0; shift < per_column; shift += 60) {
		const qint64 from = noon - 2 * 3600 + shift;
		graph.set_view(from, per_column * width);
		graph.grab();
		const int column = int((noon + 2 * 3600 - from) / per_column);
		graph.set_cursor_column(column);
		graph.grab();

		const QString told = graph.accessibleDescription();
		QVERIFY2(told.contains(QStringLiteral(" 4.0 mm/h")),
		         qPrintable(QStringLiteral("shifted %1 s: %2").arg(shift).arg(told)));
	}
}

/*
 * The temperature line's centre in one column: the mean height of its
 * strongly red pixels, or -1 where it has none.
 */
static double line_centre(const QImage &shot, int x, const QRect &plot) {
	double total = 0.0;
	double weight = 0.0;
	for (int y = plot.top(); y <= plot.bottom(); ++y) {
		const QColor c = QColor::fromRgb(shot.pixel(x, y));
		const double red = c.red() - std::max(c.green(), c.blue());
		if (red > 60) {
			total += y * red;
			weight += red;
		}
	}
	return weight > 0 ? total / weight : -1.0;
}

void test_view::the_curve_does_not_shimmer_as_the_view_moves() {
	/*
	 * Sec 3.11.6. A knot used to sit at its column's index, up to a
	 * column from its sample's time, and the column edges move with
	 * every pan and zoom step -- so the curve shimmered while pinching.
	 * At its own time, the curve is the same function of time however
	 * the columns fall: shifting the view by part of a column moves the
	 * line under the same instants by less than a pixel.
	 *
	 * Hourly samples at about five minutes a column put a knot every
	 * eleven columns, on a cycle steep enough that a column's error is
	 * pixels. Cold, so no grilling wash is painted red.
	 */
	probe graph;
	graph.resize(900, 400);
	set_daily_cycle(graph, 1);
	graph.grab();
	const int width = graph.plot_rect().width();
	const double per = 330.0;
	const qint64 from = 1600000000 + 6 * 3600;
	const qint64 span = qint64(per * width);

	set_daily_cycle(graph, 6);
	graph.set_view(from, span);
	const QImage base = graph.grab().toImage();
	const QRect plot = graph.plot_rect();
	QCOMPARE(plot.width(), width);

	double worst = 0.0;
	for (qint64 shift = 60; shift < qint64(per); shift += 60) {
		graph.set_view(from + shift, span);
		const QImage shot = graph.grab().toImage();
		for (int x = 40; x < width - 40; ++x) {
			/* This column's instant, found in the unshifted render. */
			const double at = (x * per + shift) / per;
			const int left = int(at);
			const double a = line_centre(base, plot.left() + left, plot);
			const double b = line_centre(base, plot.left() + left + 1, plot);
			const double here = line_centre(shot, plot.left() + x, plot);
			if (a < 0 || b < 0 || here < 0) {
				continue;
			}
			const double expected = a + (b - a) * (at - left);
			worst = std::max(worst, std::abs(here - expected));
		}
	}

	QVERIFY2(worst < 1.0,
	         qPrintable(QStringLiteral("the line moved %1 px under the same "
	                                   "instant when the view shifted")
	                            .arg(worst)));
}

void test_view::the_band_owning_an_instant_gives_its_knot() {
	/*
	 * Sec 3.18.5, the hump after now on the Fold, 2026-10-29: Open-Meteo
	 * hourly and the WU nowcast both start a sample at 13:00Z, at 9.2 C
	 * and 10.0 C. The nowcast owns that instant. The knot came from
	 * whichever band owned the column's MIDDLE, which flipped between
	 * the two as the view moved; the readout landing on it shows which.
	 */
	const qint64 hour = 1600000000 - 1600000000 % 3600;
	std::vector<bbq_sample> hours;
	for (int i = -3; i < 6; ++i) {
		bbq_sample sample;
		sample.start_utc = hour + i * 3600;
		sample.duration_s = 3600;
		sample.temperature = 9.2;
		sample.precip_chance = 0.0;
		hours.push_back(sample);
	}
	std::vector<bbq_sample> quarters;
	for (int i = 0; i < 16; ++i) {
		bbq_sample sample;
		sample.start_utc = hour + i * 900;
		sample.duration_s = 900;
		sample.temperature = 10.0;
		sample.precip_chance = 2.0;
		quarters.push_back(sample);
	}
	bbq_series extended(bbq_band::extended, QStringLiteral("test"));
	extended.set_samples(std::move(hours));
	bbq_series nowcast(bbq_band::nowcast, QStringLiteral("test"));
	nowcast.set_samples(std::move(quarters));
	bbq_composite composite;
	composite.set_series(std::move(extended));
	composite.set_series(std::move(nowcast));
	QCOMPARE(*composite.owner_at(hour).sample->temperature, 10.0);

	probe graph;
	graph.set_composite(composite);
	graph.resize(900, 400);
	graph.grab();
	const int width = graph.plot_rect().width();
	const qint64 per_column = 120;

	for (qint64 shift = 0; shift < per_column; shift += 10) {
		const qint64 from = hour - 2 * 3600 + shift;
		graph.set_view(from, per_column * width);
		graph.grab();
		graph.set_cursor_column(int((hour - from) / per_column));
		graph.grab();

		const QString told = graph.accessibleDescription();
		QVERIFY2(told.contains(QStringLiteral("10.0 C")),
		         qPrintable(QStringLiteral("shifted %1 s: %2").arg(shift).arg(told)));
	}
}

/*
 * The shape of sec 3.18.5: an hourly band at 9.2 C and 0%, and a nowcast
 * at 10.0 C and 2% from `hour` on, both starting a sample at `hour`.
 */
static bbq_composite shared_instant(qint64 hour) {
	std::vector<bbq_sample> hours;
	for (int i = -3; i < 6; ++i) {
		bbq_sample sample;
		sample.start_utc = hour + i * 3600;
		sample.duration_s = 3600;
		sample.temperature = 9.2;
		sample.precip_chance = 0.0;
		hours.push_back(sample);
	}
	std::vector<bbq_sample> quarters;
	for (int i = 0; i < 16; ++i) {
		bbq_sample sample;
		sample.start_utc = hour + i * 900;
		sample.duration_s = 900;
		sample.temperature = 10.0;
		sample.precip_chance = 2.0;
		quarters.push_back(sample);
	}
	bbq_series extended(bbq_band::extended, QStringLiteral("open-meteo"));
	extended.set_samples(std::move(hours));
	extended.set_fetched_utc(hour - 600);
	extended.set_zone(QTimeZone("Europe/Stockholm"));
	bbq_series nowcast(bbq_band::nowcast, QStringLiteral("wunderground"));
	nowcast.set_samples(std::move(quarters));
	nowcast.set_fetched_utc(hour - 300);
	nowcast.set_zone(QTimeZone("Europe/Stockholm"));
	bbq_composite composite;
	composite.set_series(std::move(extended));
	composite.set_series(std::move(nowcast));
	return composite;
}

void test_view::a_band_file_reads_back_what_was_written() {
	/*
	 * Sec 3.18.6. Every field, an absent one kept absent rather than
	 * read back as zero, the provider, the fetch time, the zone and the
	 * moment the bands are for.
	 */
	const qint64 hour = 1600000000 - 1600000000 % 3600;
	const bbq_composite written = shared_instant(hour);
	QTemporaryDir dir;
	const QString path = dir.filePath(QStringLiteral("bands.txt"));
	QString why;
	QVERIFY2(bbq_write_band_file(path, written, hour - 120, &why), qPrintable(why));

	bbq_composite read;
	qint64 about = 0;
	QVERIFY2(bbq_read_band_file(path, &read, &about, &why), qPrintable(why));
	QCOMPARE(about, hour - 120);
	QCOMPARE(read.zone().id(), QByteArray("Europe/Stockholm"));
	QCOMPARE(read.all().size(), written.all().size());

	for (std::size_t i = 0; i < written.all().size(); ++i) {
		const bbq_series &a = written.all()[i];
		const bbq_series &b = read.all()[i];
		QCOMPARE(b.band(), a.band());
		QCOMPARE(b.provider(), a.provider());
		QCOMPARE(b.fetched_utc(), a.fetched_utc());
		QCOMPARE(b.samples().size(), a.samples().size());
		for (std::size_t j = 0; j < a.samples().size(); ++j) {
			const bbq_sample &x = a.samples()[j];
			const bbq_sample &y = b.samples()[j];
			QCOMPARE(y.start_utc, x.start_utc);
			QCOMPARE(y.duration_s, x.duration_s);
			QCOMPARE(y.temperature, x.temperature);
			QCOMPARE(y.precip_rate, x.precip_rate);
			QCOMPARE(y.precip_chance, x.precip_chance);
			QCOMPARE(y.wind_kph, x.wind_kph);
		}
	}
	QVERIFY(!read.all()[0].samples()[0].precip_rate.has_value());
}

void test_view::a_band_file_that_is_not_one_is_refused() {
	QTemporaryDir dir;
	const QString path = dir.filePath(QStringLiteral("bands.txt"));
	QFile file(path);
	QVERIFY(file.open(QIODevice::WriteOnly));
	file.write("bbq-bands 1\nabout\t1600000000\nband\tsideways\t0\tnobody\n");
	file.close();

	bbq_composite read;
	qint64 about = 0;
	QString why;
	QVERIFY(!bbq_read_band_file(path, &read, &about, &why));
	QVERIFY2(why.contains(QStringLiteral("sideways")), qPrintable(why));

	QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
	file.write("1600000000\t300\t1\t2\t3\t4\n");
	file.close();
	QVERIFY(!bbq_read_band_file(path, &read, &about, &why));
	QVERIFY2(why.contains(QStringLiteral("not a band file")), qPrintable(why));
}

void test_view::the_sweep_finds_the_flicker_it_was_written_for() {
	/*
	 * Sec 3.18.6, held against sec 3.18.5's shape. With the knot taken
	 * from the band owning its instant the sweep scores 46 for the
	 * temperature and 122 for the chance -- about a hundredth of a
	 * degree a frame, the curve settling onto columns as they narrow.
	 * With the owner taken at the column's middle, as at 54f41ad, it
	 * scores 569 and 1423, nearly all of it just after the hour. The
	 * bounds sit between.
	 */
	const qint64 hour = 1600000000 - 1600000000 % 3600;
	const bbq_sweep_result result = bbq_sweep(shared_instant(hour), hour - 120, 800,
	                                          bbq_default_interpolation,
	                                          bbq_default_smoothing_s);
	QVERIFY(result.frames > 100);
	QCOMPARE(result.quantities.size(), std::size_t(3));
	const bbq_sweep_quantity &temperature = result.quantities[0];
	const QString report = bbq_sweep_report(result, hour - 120);
	QVERIFY2(temperature.total < 150.0, qPrintable(report));
	QVERIFY2(result.quantities[2].total < 400.0, qPrintable(report));
}

void test_view::panning_does_not_change_what_is_drawn_at_an_edge() {
	/*
	 * Sec 3.11.4.3. Two views a whole number of columns apart share one
	 * grid of moments, so every moment both show must be drawn the same
	 * in both -- right up to either edge. The rounding and the curve
	 * used to see only the knots in view, so near an edge a value
	 * depended on where the edge was: the line moved while panning.
	 * Hourly samples whose rain chance steps from 40 to 5, at a hundred
	 * and eight seconds a column.
	 */
	const qint64 hour = 1600000000 - 1600000000 % 3600;
	std::vector<bbq_sample> hours;
	for (int i = -30; i < 30; ++i) {
		bbq_sample sample;
		sample.start_utc = hour + i * 3600;
		sample.duration_s = 3600;
		sample.temperature = 10.0 + 4.0 * std::sin(i / 3.0);
		sample.precip_chance = (i / 2) % 2 == 0 ? 40.0 : 5.0;
		hours.push_back(sample);
	}
	bbq_series hourly(bbq_band::hourly, QStringLiteral("test"));
	hourly.set_samples(std::move(hours));
	bbq_composite composite;
	composite.set_series(std::move(hourly));

	const int width = 800;
	const qint64 per = 108;
	const int moved = 150;
	const qint64 from = hour - 12 * 3600;
	const auto a = bbq_graph_columns(composite, from, from + per * width, width,
	                                 bbq_default_interpolation, bbq_default_smoothing_s);
	const qint64 later = from + per * moved;
	const auto b = bbq_graph_columns(composite, later, later + per * width, width,
	                                 bbq_default_interpolation, bbq_default_smoothing_s);

	double worst_temperature = 0.0;
	double worst_chance = 0.0;
	for (int x = 0; x + moved < width; ++x) {
		const bbq_graph_column &here = a[std::size_t(x + moved)];
		const bbq_graph_column &there = b[std::size_t(x)];
		QCOMPARE(there.has_temperature, here.has_temperature);
		worst_temperature = std::max(worst_temperature,
		                             std::fabs(there.temperature - here.temperature));
		worst_chance = std::max(worst_chance, std::fabs(there.chance - here.chance));
	}

	QVERIFY2(worst_temperature < 1e-6 && worst_chance < 1e-6,
	         qPrintable(QStringLiteral("panned by %1 columns, a moment moved by "
	                                   "%2 C and %3%")
	                            .arg(moved)
	                            .arg(worst_temperature)
	                            .arg(worst_chance)));
}

void test_view::showing_the_wind_does_not_touch_the_temperature_line() {
	/*
	 * Wind is context, not a headline (project.md sec 3.19.1).
	 *
	 * Its comment says it is drawn under everything else, and it was
	 * painted after the temperature -- so wherever the two crossed, a
	 * dotted grey line put holes in the red one. Harmless-looking, and
	 * the same defect as the rain chance one directly above it: an
	 * ordering that was fine when the series had somewhere else to be.
	 *
	 * ASSERTED AS A RELATIONSHIP rather than a count, which is what
	 * makes it sharp. Contriving a fixture where wind and temperature
	 * coincide needs both scales solved simultaneously and they are
	 * derived from the data. But whether the wind is SHOWN cannot
	 * change the temperature line at all -- so the same render with the
	 * wind on and off must give pixel-identical red, and every crossing
	 * is a place where a wrong order breaks that.
	 */
	probe graph;

	std::vector<bbq_sample> samples;
	for (int i = 0; i < 24; ++i) {
		bbq_sample sample;
		sample.start_utc = 1600000000 + i * 3600;
		sample.duration_s = 3600;

		/* Opposed ramps, so they cross in the middle of the plot. */
		sample.temperature = 10.0 + i;
		sample.wind_kph = 40.0 - i;
		samples.push_back(sample);
	}

	bbq_series band(bbq_band::hourly, QStringLiteral("test"));
	band.set_samples(std::move(samples));

	bbq_composite composite;
	composite.set_series(std::move(band));
	graph.set_composite(composite);
	graph.resize(900, 400);
	graph.set_view(1600000000, 23 * 3600);

	const QRgb red = qRgb(0xd5, 0x20, 0x2a);

	const auto red_pixels = [&](bool wind) {
		graph.set_show_wind(wind);
		const QImage shot = graph.grab().toImage();

		QSet<QPair<int, int>> found;
		for (int y = 0; y < shot.height(); ++y) {
			for (int x = 0; x < shot.width(); ++x) {
				if (shot.pixel(x, y) == red) {
					found.insert(qMakePair(x, y));
				}
			}
		}
		return found;
	};

	const QSet<QPair<int, int>> without = red_pixels(false);
	const QSet<QPair<int, int>> with = red_pixels(true);

	QVERIFY2(!without.isEmpty(), "no temperature line was drawn at all");

	const QSet<QPair<int, int>> lost = without - with;
	QVERIFY2(lost.isEmpty(),
	         qPrintable(QStringLiteral("showing the wind erased %1 pixels of "
	                                   "the temperature line")
	                            .arg(lost.size())));
}

namespace {

/* Set while the next test paints, so the handler knows to watch. */
bool g_watching_fonts = false;
int g_font_complaints = 0;
QtMessageHandler g_previous_handler = nullptr;

void count_font_complaints(QtMsgType type, const QMessageLogContext &context,
                           const QString &text) {
	if (g_watching_fonts && text.contains(QStringLiteral("Point size"))) {
		++g_font_complaints;
	}

	if (g_previous_handler != nullptr) {
		g_previous_handler(type, context, text);
	}
}

} // namespace

void test_view::a_pixel_sized_font_is_scaled_rather_than_refused() {
	/*
	 * The gutter labels are scaled by a metric, and the scaling was
	 * written as setPointSizeF(pointSizeF() * k) (project.md sec 3.21).
	 *
	 * On Android the UI font is sized in PIXELS, so pointSizeF() is -1,
	 * the product is negative, Qt refuses it, and the label keeps the
	 * size it already had. The scaling did nothing on the one platform
	 * whose labels most needed it, and complained to a log nobody
	 * reads -- which is how it survived.
	 *
	 * Asserted by COUNTING the complaint rather than by measuring a
	 * font: what went wrong is that Qt was asked for something
	 * impossible, and the refusal is the evidence.
	 */
	probe graph;

	QFont pixel_sized = graph.font();
	pixel_sized.setPixelSize(16);
	QVERIFY2(pixel_sized.pointSizeF() < 0.0,
	         "a pixel-sized font still reports a point size, so this "
	         "fixture cannot ask its question");
	graph.setFont(pixel_sized);

	g_font_complaints = 0;
	g_previous_handler = qInstallMessageHandler(count_font_complaints);
	g_watching_fonts = true;

	graph.resize(900, 400);
	graph.grab();

	g_watching_fonts = false;
	qInstallMessageHandler(g_previous_handler);

	QCOMPARE(g_font_complaints, 0);
}

/*
 * A pointer move that changes nothing the drawing can see must not
 * repaint (sec 16.113).
 *
 * There is no partial repaint in this widget: update() redraws the whole
 * plot, of which the temperature curve is the largest phase. A pointer
 * reports far more often than the plot has columns, so most moves ask
 * for the entire picture and change none of it.
 *
 * Driven through the event loop rather than grab(), because grab() paints
 * on demand and would report a repaint nobody requested -- the vacuous
 * pass this test exists to avoid.
 */
void test_view::a_pointer_move_inside_one_column_repaints_nothing() {
	counting_probe graph;
	graph.resize(900, 400);
	graph.show();
	QApplication::processEvents();

	const double left = graph.plot_rect().left();
	QVERIFY2(graph.paints > 0, "the widget never painted, so the counter "
	                           "cannot tell a suppressed repaint from a "
	                           "platform that does not paint at all");

	const auto move_to = [&](double x, double y) {
		QMouseEvent event(QEvent::MouseMove, QPointF(x, y), QPointF(x, y),
		                  Qt::NoButton, Qt::NoButton, Qt::NoModifier);
		graph.mouseMoveEvent(&event);
		QApplication::processEvents();
	};

	/* Into a column: the readout moved, so the picture must be redrawn. */
	graph.paints = 0;
	move_to(left + 100.5, 100.0);
	QCOMPARE(graph.paints, 1);

	/*
	 * Straight up, inside the same column. Nothing drawn depends on the
	 * pointer's height, so this one is free.
	 */
	move_to(left + 100.5, 300.0);
	QCOMPARE(graph.paints, 1);

	/* And sideways within the same pixel column, which is the common case. */
	move_to(left + 100.9, 300.0);
	QCOMPARE(graph.paints, 1);

	/* The next column over is a change, and must cost a repaint. */
	move_to(left + 101.5, 300.0);
	QCOMPARE(graph.paints, 2);
}

/*
 * The pointer's column is counted from where the plot starts, which is
 * not where the margin metric says on a phone: there the axis labels are
 * drawn inside the plot and it starts at nought (sec 10.5), while the
 * metric still says 34. The readout sat 34 pixels left of the finger.
 */
void test_view::the_readout_sits_under_the_pointer_on_both_layouts() {
	for (bbq_layout layout : {bbq_layout::desktop, bbq_layout::mobile}) {
		counting_probe graph;
		graph.set_layout(layout);
		graph.resize(900, 400);
		graph.show();
		QApplication::processEvents();

		const double left = graph.plot_rect().left();
		const QPointF at(left + 100.5, 100.0);
		QMouseEvent event(QEvent::MouseMove, at, at, Qt::NoButton, Qt::NoButton,
		                  Qt::NoModifier);
		graph.mouseMoveEvent(&event);
		QCOMPARE(graph.cursor_column(), 100);
	}
}

/*
 * The halo is filled as spans now rather than stroked as a wide pen
 * (sec 16.114), and the property that has to survive that is the only
 * reason the halo exists: no part of the ink may sit on the ground the
 * halo was meant to cover.
 *
 * Asserted in pixels, over shapes chosen for where the two constructions
 * DISAGREE rather than where they agree. A vertical cut through a
 * perpendicular band is longer than the segment, so a steep limb is the
 * case a naive span fill gets wrong -- and a flat line is the case it
 * gets right whatever it does.
 */
void test_view::the_filled_halo_covers_every_pixel_the_ink_touches() {
	const double line_width = 2.6;
	const double half_width = line_width / 2.0 + 2.0;
	const QColor bare(255, 0, 255);

	struct shape {
		const char *name;
		QPolygonF line;
	};

	const auto build = [](const std::function<double(int)> &f) {
		QPolygonF line;
		for (int x = 0; x < 160; ++x) {
			line << QPointF(20.0 + x, f(x));
		}
		return line;
	};

	const auto weather = [](int x) {
		return 150.0 + 90.0 * std::sin(x / 9.0) * std::cos(x / 31.0);
	};

	const std::vector<shape> shapes = {
		{"flat", build([](int) { return 150.0; })},
		{"gentle", build([](int x) { return 60.0 + x * 0.3; })},
		{"forty-five", build([](int x) { return 40.0 + x; })},
		{"steep", build([](int x) { return 150.0 + (x % 20) * 8.0 - 80.0; })},
		{"spike", build([](int x) { return x == 80 ? 40.0 : 150.0; })},
		{"weather", build(weather)},
	};

	/*
	 * A SPARSE steep zigzag, which is the case the dense shapes above
	 * cannot test. Where the curve carries a point per column, a disc at
	 * every vertex already traces the stroke and the segment term hardly
	 * matters -- so those shapes pass whether or not the segment reach
	 * accounts for the slope. Twenty columns between vertices leaves the
	 * discs far apart and the segment term carrying the span alone,
	 * which is the only arrangement where getting it wrong shows.
	 */
	QPolygonF sparse;
	for (int i = 0; i <= 8; ++i) {
		sparse << QPointF(20.0 + i * 20.0, i % 2 == 0 ? 60.0 : 220.0);
	}

	std::vector<shape> all = shapes;
	all.push_back({"sparse-steep", sparse});

	for (const shape &s : all) {
		QImage halo(220, 300, QImage::Format_ARGB32_Premultiplied);
		QImage ink(220, 300, QImage::Format_ARGB32_Premultiplied);
		halo.fill(bare);
		ink.fill(bare);

		{
			QPainter p(&halo);
			p.setRenderHint(QPainter::Antialiasing, true);
			bbq_fill_halo(p, s.line, QColor(0, 0, 0), half_width);
		}
		{
			QPainter p(&ink);
			p.setRenderHint(QPainter::Antialiasing, true);
			p.setPen(QPen(QColor(255, 255, 255), line_width));
			p.drawPolyline(bbq_simplify_polyline(s.line, 0.02));
		}

		int uncovered = 0;
		int worst_x = -1;
		int worst_y = -1;

		for (int y = 0; y < ink.height(); ++y) {
			for (int x = 0; x < ink.width(); ++x) {
				if (ink.pixel(x, y) == bare.rgb()) {
					continue;                   /* no ink here */
				}
				if (halo.pixel(x, y) != bare.rgb()) {
					continue;                   /* the halo got there */
				}
				++uncovered;
				if (worst_x < 0) {
					worst_x = x;
					worst_y = y;
				}
			}
		}

		QVERIFY2(uncovered == 0,
		         qPrintable(QStringLiteral("%1: %2 ink pixel(s) sit on bare "
		                                   "ground, first at %3,%4")
		                            .arg(QString::fromLatin1(s.name))
		                            .arg(uncovered)
		                            .arg(worst_x)
		                            .arg(worst_y)));
	}
}

/*
 * And the reason for filling spans at all: a flat run must become ONE
 * fill rather than one per column. Without this the change trades a
 * stroked path for eight hundred calls and is not obviously a gain --
 * a performance property that would regress silently, since the picture
 * is identical either way.
 */
void test_view::the_filled_halo_coalesces_a_flat_run() {
	QPolygonF flat;
	for (int x = 0; x < 300; ++x) {
		flat << QPointF(10.0 + x, 100.0);
	}

	/*
	 * Not exactly one: the ends are round, so the few columns under each
	 * cap step. What matters is that the BODY is a single fill rather
	 * than three hundred.
	 */
	const std::vector<QRectF> spans = bbq_halo_spans(flat, 3.3);
	double widest = 0.0;
	for (const QRectF &span : spans) {
		widest = std::max(widest, span.width());
	}

	QVERIFY2(widest >= 280,
	         qPrintable(QStringLiteral("the flat body came out as fills of at "
	                                   "most %1 columns").arg(widest)));
	QVERIFY2(spans.size() < 20,
	         qPrintable(QStringLiteral("%1 fills for one flat line")
	                            .arg(spans.size())));

	/* A staircase cannot coalesce, and must not pretend to. */
	QPolygonF steps;
	for (int x = 0; x < 300; ++x) {
		steps << QPointF(10.0 + x, 100.0 + (x / 10) * 5.0);
	}

	QVERIFY(bbq_halo_spans(steps, 3.3).size() > 20);
}

/*
 * The filled halo must be the SHAPE of the wide stroke it replaced, not
 * merely wide enough to hide the ink (sec 16.114.2).
 *
 * This is the assertion that has teeth. The ink-coverage test above
 * passes with the segment reach set to a flat half_width, because the
 * graph hands this a point per column and a disc at every column already
 * traces the curve -- so that test cannot see the term that makes the
 * span match a perpendicular band. Comparing against the stroke can.
 */
void test_view::the_filled_halo_is_the_shape_of_the_stroke_it_replaces() {
	const double half_width = 2.6 / 2.0 + 2.0;
	const QColor bare(255, 0, 255);

	const auto build = [](const std::function<double(int)> &f) {
		QPolygonF line;
		for (int x = 0; x < 160; ++x) {
			line << QPointF(20.0 + x, f(x));
		}
		return line;
	};

	const std::vector<QPolygonF> shapes = {
		build([](int x) { return 150.0 + x * 4.0 - 160.0; }),
		build([](int x) { return 150.0 + (x % 20) * 8.0 - 80.0; }),
		build([](int x) {
			return 150.0 + 90.0 * std::sin(x / 9.0) * std::cos(x / 31.0);
		}),
	};

	for (const QPolygonF &line : shapes) {
		QImage stroked(220, 340, QImage::Format_ARGB32_Premultiplied);
		QImage filled(220, 340, QImage::Format_ARGB32_Premultiplied);
		stroked.fill(bare);
		filled.fill(bare);

		{
			QPainter p(&stroked);
			p.setRenderHint(QPainter::Antialiasing, true);
			p.setPen(QPen(QColor(0, 0, 0), half_width * 2.0, Qt::SolidLine,
			              Qt::RoundCap, Qt::RoundJoin));
			p.drawPolyline(line);
		}
		{
			QPainter p(&filled);
			p.setRenderHint(QPainter::Antialiasing, true);
			bbq_fill_halo(p, line, QColor(0, 0, 0), half_width);
		}

		int missing = 0;
		int extra = 0;
		int first_x = -1;
		int first_y = -1;

		for (int y = 0; y < stroked.height(); ++y) {
			for (int x = 0; x < stroked.width(); ++x) {
				const bool in_stroke = stroked.pixel(x, y) != bare.rgb();
				const bool in_fill = filled.pixel(x, y) != bare.rgb();

				if (in_stroke && !in_fill) {
					++missing;
					if (first_x < 0) {
						first_x = x;
						first_y = y;
					}
				} else if (in_fill && !in_stroke) {
					++extra;
				}
			}
		}

		/*
		 * Not zero: Qt rasterises a round cap about half a pixel past
		 * the ideal disc -- measured, the stroke covers 16,72 where the
		 * cap centre is 20,70 and its radius 3.3, which is 3.6 away.
		 * So a handful of fringe pixels at each end belong to the
		 * rasteriser rather than to this geometry, and they carry no
		 * ink: the test above already proves nothing inked sits on bare
		 * ground.
		 *
		 * Measured over these three shapes: 0, 0 and 18. Widening the
		 * reach until all three are zero costs 2810 excess pixels on
		 * the sawtooth against 64 -- seventeen a column of halo that
		 * the stroke never drew, which is a fatter line, so the
		 * fringe is the better error to keep.
		 */
		QVERIFY2(missing <= 32,
		         qPrintable(QStringLiteral("the fill leaves %1 pixel(s) the "
		                                   "stroke covered, first at %2,%3")
		                            .arg(missing)
		                            .arg(first_x)
		                            .arg(first_y)));

		/*
		 * Some excess is the price of whole pixels: each column is
		 * floored and ceiled, so it may gain a row at each end. Three a
		 * column is generous for that and nowhere near the doubling a
		 * wrong reach produces.
		 */
		QVERIFY2(extra <= 3 * line.size(),
		         qPrintable(QStringLiteral("the fill covers %1 pixel(s) the "
		                                   "stroke did not, over %2 columns")
		                            .arg(extra)
		                            .arg(line.size())));
	}
}

/*
 * And it must keep that shape on a SCALED display (sec 16.116).
 *
 * These fills are the only quantised rectangles in the paint; everything
 * else is a QRectF. Rounded to whole LOGICAL pixels the halo's edge can
 * only land on a 2.75 device-pixel grid on the phone, against a half
 * width of 9.1 device pixels -- coarser than anything drawn beside it,
 * and the same mistake sec 16.99 made in the sample dots.
 */
void test_view::the_filled_halo_keeps_its_shape_on_a_scaled_display() {
	const double half_width = 2.6 / 2.0 + 2.0;
	const QColor bare(255, 0, 255);

	QPolygonF line;
	for (int x = 0; x < 160; ++x) {
		line << QPointF(20.0 + x,
		                150.0 + 90.0 * std::sin(x / 9.0) * std::cos(x / 31.0));
	}

	for (double ratio : {1.0, 2.75}) {
		const int w = qRound(220.0 * ratio);
		const int h = qRound(340.0 * ratio);

		QImage stroked(w, h, QImage::Format_ARGB32_Premultiplied);
		QImage filled(w, h, QImage::Format_ARGB32_Premultiplied);
		stroked.setDevicePixelRatio(ratio);
		filled.setDevicePixelRatio(ratio);
		stroked.fill(bare);
		filled.fill(bare);

		{
			QPainter p(&stroked);
			p.setRenderHint(QPainter::Antialiasing, true);
			p.setPen(QPen(QColor(0, 0, 0), half_width * 2.0, Qt::SolidLine,
			              Qt::RoundCap, Qt::RoundJoin));
			p.drawPolyline(line);
		}
		{
			QPainter p(&filled);
			p.setRenderHint(QPainter::Antialiasing, true);
			bbq_fill_halo(p, line, QColor(0, 0, 0), half_width);
		}

		int missing = 0;
		int extra = 0;

		for (int y = 0; y < h; ++y) {
			for (int x = 0; x < w; ++x) {
				const bool in_stroke = stroked.pixel(x, y) != bare.rgb();
				const bool in_fill = filled.pixel(x, y) != bare.rgb();

				if (in_stroke && !in_fill) {
					++missing;
				} else if (in_fill && !in_stroke) {
					++extra;
				}
			}
		}

		QVERIFY2(missing <= 32,
		         qPrintable(QStringLiteral("at ratio %1 the fill leaves %2 "
		                                   "pixel(s) the stroke covered")
		                            .arg(ratio)
		                            .arg(missing)));

		/*
		 * Normalised by area, so the allowance is the same one the
		 * unscaled test uses per column rather than a second number to
		 * keep honest. Measured: 213 at a ratio of one and 1736 at
		 * 2.75, which is 213 and 230 once divided by the area -- the
		 * point being that the ratio no longer costs fidelity.
		 *
		 * Built a LOGICAL column at a time it was 5606, and the
		 * difference is a staircase rather than an arithmetic nicety.
		 */
		const double per_area = extra / (ratio * ratio);

		QVERIFY2(per_area <= 3.0 * line.size(),
		         qPrintable(QStringLiteral("at ratio %1 the fill covers %2 "
		                                   "pixel(s) the stroke did not, "
		                                   "%3 once divided by the area")
		                            .arg(ratio)
		                            .arg(extra)
		                            .arg(per_area, 0, 'f', 0)));
	}
}

/*
 * A dot must be CENTRED on the reading it marks, at any device pixel
 * ratio (sec 16.117).
 *
 * Sec 16.99 made the stamp a device-sized pixmap carrying its ratio, so
 * it draws at the right logical size. The blit kept centring it with
 * stamp.width() / 2 -- a count of DEVICE pixels, subtracted from a
 * LOGICAL coordinate. The error is side * (ratio - 1) / 2, up and to the
 * left, and it is exactly zero at a ratio of one, which is where every
 * check of this feature had been run.
 *
 * Asserted on the drawn pixels rather than on the arithmetic, so it
 * covers the sizing and the placement together.
 */
void test_view::a_sample_dot_lands_on_its_reading_at_any_ratio() {
	for (double ratio : {1.0, 2.0, 2.75}) {
		const std::vector<QPixmap> stamps = bbq_dot_stamps(
		        QColor(0, 0, 0), QColor(255, 255, 255), 3.0, ratio);
		QVERIFY2(!stamps.empty(), "no stamps were built");

		const QPixmap &stamp = stamps.front();
		const double px = 40.0;
		const double py = 30.0;

		QImage sheet(qRound(90 * ratio), qRound(70 * ratio),
		             QImage::Format_ARGB32_Premultiplied);
		sheet.setDevicePixelRatio(ratio);
		sheet.fill(QColor(255, 0, 255));

		{
			QPainter p(&sheet);
			p.drawPixmap(bbq_dot_origin(stamp, px, py), stamp);
		}

		/* Centroid of everything that is not the bare ground. */
		double sum_x = 0.0;
		double sum_y = 0.0;
		int seen = 0;

		for (int y = 0; y < sheet.height(); ++y) {
			for (int x = 0; x < sheet.width(); ++x) {
				if (sheet.pixel(x, y) == QColor(255, 0, 255).rgb()) {
					continue;
				}

				sum_x += x;
				sum_y += y;
				++seen;
			}
		}

		QVERIFY2(seen > 0, "the stamp drew nothing");

		/* Back into logical coordinates, where px and py live. */
		const double cx = (sum_x / seen + 0.5) / ratio;
		const double cy = (sum_y / seen + 0.5) / ratio;

		QVERIFY2(std::abs(cx - px) <= 1.0 && std::abs(cy - py) <= 1.0,
		         qPrintable(QStringLiteral("at ratio %1 the dot marking "
		                                   "%2,%3 is centred on %4,%5")
		                            .arg(ratio)
		                            .arg(px)
		                            .arg(py)
		                            .arg(cx, 0, 'f', 2)
		                            .arg(cy, 0, 'f', 2)));
	}
}

int main(int argc, char *argv[]) {
	qputenv("QT_QPA_PLATFORM", "offscreen");
	/*
	 * AND THE PLATFORM THEME, for the reason test_window.cpp gives at
	 * length: the theme plugin is loaded separately from the QPA
	 * platform and opens a display of its own, so `offscreen` above
	 * does not cover it and this binary exits 1 under
	 * QT_QPA_PLATFORMTHEME=gtk3.
	 */
	qunsetenv("QT_QPA_PLATFORMTHEME");
	QApplication app(argc, argv);
	test_view suite;
	return QTest::qExec(&suite, argc, argv);
}

#include "test_view.moc"

/*
 * Tier 4, and why the applet needs it.
 *
 * A Trinity or KDE 3 session exposes no Qt 6 platform theme, so the
 * hint answers Unknown and `automatic` falls to light -- a white
 * rectangle at night on a desktop that has said, in the only place it
 * says it, that it is dark. That is precisely what sec 10.4 added a
 * dark mode to stop: not a style choice somebody made, a torch.
 *
 * The values are the real ones, measured on the desktop that prompted
 * the rule: windowBackground=0,42,78 against windowForeground=220,220,220.
 */
namespace {

QString write_kdeglobals(const QTemporaryDir &dir, const QString &name,
                          const QString &body) {
	const QString path = dir.filePath(name);
	QFile file(path);
	file.open(QIODevice::WriteOnly | QIODevice::Text);
	file.write(body.toUtf8());
	file.close();
	return path;
}

}  // namespace

void test_view::the_desktops_own_colours_are_read_when_qt_says_nothing() {
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = write_kdeglobals(dir, QStringLiteral("dark"),
	    QStringLiteral("[General]\n"
	                    "colorScheme=DarkBlue.kcsrc\n"
	                    "windowBackground=0,42,78\n"
	                    "windowForeground=220,220,220\n"));
	QCOMPARE(bbq_scheme_from_desktop_files({path}), Qt::ColorScheme::Dark);
}

/* The control. Without it a parser hardcoded to dark would pass. */
void test_view::a_light_scheme_in_the_same_format_reads_light() {
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = write_kdeglobals(dir, QStringLiteral("light"),
	    QStringLiteral("[General]\n"
	                    "windowBackground=255,255,255\n"
	                    "windowForeground=0,0,0\n"));
	QCOMPARE(bbq_scheme_from_desktop_files({path}), Qt::ColorScheme::Light);
}

/*
 * The name is not a predicate. This desktop's scheme is called
 * DarkBlue.kcsrc and IS dark, which is luck. So a file whose name says
 * dark and whose colours say light must read light, or the parser is
 * reading the name and passing the case above by coincidence.
 */
void test_view::the_colours_decide_and_the_scheme_name_does_not() {
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = write_kdeglobals(dir, QStringLiteral("misnamed"),
	    QStringLiteral("[General]\n"
	                    "colorScheme=DarkBlue.kcsrc\n"
	                    "windowBackground=255,255,255\n"
	                    "windowForeground=0,0,0\n"));
	QCOMPARE(bbq_scheme_from_desktop_files({path}), Qt::ColorScheme::Light);
}

/*
 * kdeglobals carries per-application sections using the same key names.
 * Taking whichever came last would answer about some other program's
 * colours -- here a dark [General] followed by a light section.
 */
void test_view::the_keys_are_taken_from_general_and_not_another_section() {
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = write_kdeglobals(dir, QStringLiteral("sectioned"),
	    QStringLiteral("[General]\n"
	                    "windowBackground=0,42,78\n"
	                    "windowForeground=220,220,220\n"
	                    "[konsole]\n"
	                    "windowBackground=255,255,255\n"
	                    "windowForeground=0,0,0\n"));
	QCOMPARE(bbq_scheme_from_desktop_files({path}), Qt::ColorScheme::Dark);
}

/*
 * Abstain rather than guess. A wrong light answer is merely plain; a
 * wrong dark one is unreadable text on a pale ground. So no readable
 * file means Unknown -- NOT light dressed up as an answer, which is the
 * caller's default to apply and not this function's to invent.
 */
void test_view::a_file_that_cannot_be_read_abstains_rather_than_guessing() {
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString absent = dir.filePath(QStringLiteral("no-such-file"));
	QCOMPARE(bbq_scheme_from_desktop_files({absent}), Qt::ColorScheme::Unknown);
	QCOMPARE(bbq_scheme_from_desktop_files({}), Qt::ColorScheme::Unknown);
}

/*
 * A file missing one of the pair says nothing, and the list is an order
 * of authority rather than a set: the next file answers. Both halves in
 * one case, because a parser skipping the first file for the wrong
 * reason would still pass the second half alone.
 */
void test_view::a_half_written_scheme_abstains_and_the_next_file_answers() {
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString half = write_kdeglobals(dir, QStringLiteral("half"),
	    QStringLiteral("[General]\n"
	                    "windowBackground=0,42,78\n"));
	QCOMPARE(bbq_scheme_from_desktop_files({half}), Qt::ColorScheme::Unknown);

	const QString whole = write_kdeglobals(dir, QStringLiteral("whole"),
	    QStringLiteral("[General]\n"
	                    "windowBackground=0,42,78\n"
	                    "windowForeground=220,220,220\n"));
	QCOMPARE(bbq_scheme_from_desktop_files({half, whole}), Qt::ColorScheme::Dark);
}

/*
 * The second dialect. LXQt is the other session installed on the machine
 * this was written on, and before this the parser found NOTHING in its
 * config -- not a wrong answer, which would have been noticed, but
 * silence, which reads as no opinion and falls through to light. That is
 * the failure this rung exists to prevent, one desktop over.
 */
void test_view::an_lxqt_palette_is_read_though_it_spells_it_differently() {
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = write_kdeglobals(dir, QStringLiteral("pal-dark"),
	    QStringLiteral("[Palette]\n"
	                    "base_color=#282828\n"
	                    "window_color=#232323\n"
	                    "window_text_color=#e1e6e6\n"));
	QCOMPARE(bbq_scheme_from_desktop_files({path}), Qt::ColorScheme::Dark);
}

void test_view::an_lxqt_light_palette_reads_light() {
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = write_kdeglobals(dir, QStringLiteral("pal-light"),
	    QStringLiteral("[Palette]\n"
	                    "window_color=#efefef\n"
	                    "window_text_color=#000000\n"));
	QCOMPARE(bbq_scheme_from_desktop_files({path}), Qt::ColorScheme::Light);
}

/*
 * Of the twelve palettes LXQt ships, luminance classifies all twelve
 * correctly while EIGHT are named something that says nothing. Here the
 * file is called "Light" and holds Silver's colours, which are dark, so
 * a substring test gets it backwards.
 */
void test_view::an_lxqt_file_named_light_holding_dark_colours_reads_dark() {
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = write_kdeglobals(dir, QStringLiteral("Light"),
	    QStringLiteral("[Palette]\n"
	                    "window_color=#636464\n"
	                    "window_text_color=#f9f9f9\n"));
	QCOMPARE(bbq_scheme_from_desktop_files({path}), Qt::ColorScheme::Dark);
}

/*
 * **The applied palette lives in lxqt.conf, not in the library.** This
 * first read <data>/lxqt/palettes/<theme=>, wrong twice over: that file
 * is loaded only when palette_override is on, so it can describe a
 * palette nobody is using; and LXQt title-cases the name before building
 * the path, so seven of the twelve themes installed here -- ambiance,
 * dark, frost, kvantum, light, silver, system -- did not resolve at all.
 * The shipped /etc/xdg/lxqt/lxqt.conf says theme=frost, so a DEFAULT
 * install silently found nothing: the failure this rung removes.
 */
void test_view::the_applied_lxqt_palette_is_read_from_lxqt_conf_itself() {
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString conf = write_kdeglobals(dir, QStringLiteral("lxqt.conf"),
	    QStringLiteral("[General]\n"
	                    "theme=frost\n"
	                    "icon_theme=oxygen\n"
	                    "[Palette]\n"
	                    "window_color=#232323\n"
	                    "window_text_color=#e1e6e6\n"
	                    "[Qt]\n"
	                    "style=Fusion\n"));
	/* theme= is lowercase and names no palette file; the answer is in
	 * this file regardless. */
	QCOMPARE(bbq_scheme_from_desktop_files({conf}), Qt::ColorScheme::Dark);
}

/*
 * THE WIDGET'S TRANSPARENT GROUND, BOTH WAYS ROUND (sec 16.23).
 *
 * The home-screen picture is rendered into an image filled transparent
 * and relies on the graph declining to paint its own ground; the
 * wallpaper is then what shows through. A graph that painted regardless
 * would produce a picture with a black slab in it, and the widget would
 * look wrong rather than fail, which is the kind of fault a screenshot
 * catches and a suite does not.
 *
 * Asserted in both directions on purpose. Only checking the transparent
 * case would pass against a graph that had stopped painting a ground at
 * all -- which is the same defect seen from the window's side, where it
 * shows as the previous frame smeared under the curve.
 */
void test_view::the_ground_is_painted_unless_it_is_turned_off() {
	bbq_forecast_graph graph;
	graph.resize(200, 100);

	/* A corner the plot does not reach, so what is read there is the
	 * ground and nothing drawn over it. */
	const QPoint corner(1, 98);

	QImage opaque(graph.size(), QImage::Format_ARGB32_Premultiplied);
	opaque.fill(Qt::transparent);
	graph.render(&opaque, QPoint(), QRegion(), QWidget::DrawChildren);

	QVERIFY(graph.opaque_background());
	QCOMPARE(qAlpha(opaque.pixel(corner)), 255);

	graph.set_opaque_background(false);

	QImage clear(graph.size(), QImage::Format_ARGB32_Premultiplied);
	clear.fill(Qt::transparent);
	graph.render(&clear, QPoint(), QRegion(), QWidget::DrawChildren);

	QCOMPARE(qAlpha(clear.pixel(corner)), 0);
}

/*
 * The home-screen reading is painted over the top of the picture after
 * the graph, and a day name under it came out in fragments (project.md
 * sec 16.85). With an area kept clear across the top, the one name in
 * view must go -- the picture changes -- and nothing else may: every
 * pixel that differs from the control lies inside that area, so what
 * went was the name and not the divider, the curve or the axis.
 */
void test_view::no_day_name_is_drawn_where_the_reading_goes() {
	const qint64 midnight = 1600041600; /* 2020-09-14 00:00 UTC */
	std::vector<bbq_sample> samples;
	for (int i = -8; i < 8; ++i) {
		bbq_sample sample;
		sample.start_utc = midnight + i * 3600;
		sample.duration_s = 3600;
		sample.temperature = 15.0;
		samples.push_back(sample);
	}
	bbq_series band(bbq_band::hourly, QStringLiteral("test"));
	band.set_zone(bbq_utc());
	band.set_samples(std::move(samples));
	bbq_composite composite;
	composite.set_series(std::move(band));

	bbq_forecast_graph graph;
	graph.set_composite(composite);
	graph.resize(600, 300);
	graph.set_view(midnight - 6 * 3600, 12 * 3600);

	const auto shot = [&graph] {
		QImage image(graph.size(), QImage::Format_ARGB32_Premultiplied);
		image.fill(Qt::transparent);
		graph.render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
		return image;
	};

	const QImage named = shot();
	const QRectF clear(0, 0, graph.width(), 40);
	graph.set_kept_clear(clear);
	const QImage unnamed = shot();

	int differ = 0;
	int outside = 0;
	for (int y = 0; y < named.height(); ++y) {
		for (int x = 0; x < named.width(); ++x) {
			if (named.pixel(x, y) != unnamed.pixel(x, y)) {
				++differ;
				outside += clear.contains(QPointF(x + 0.5, y + 0.5)) ? 0 : 1;
			}
		}
	}
	QVERIFY2(differ > 20, "no name was left out, so the kept-clear area did nothing");
	QCOMPARE(outside, 0);

	/* And kept clear of nothing, the name comes back. */
	graph.set_kept_clear(QRectF());
	QCOMPARE(shot(), named);
}

namespace {

/* Flat weather around one midnight, so the scales are the same in every view. */
bbq_composite flat_day(qint64 midnight) {
	std::vector<bbq_sample> samples;
	for (int i = -48; i < 48; ++i) {
		bbq_sample sample;
		sample.start_utc = midnight + i * 3600;
		sample.duration_s = 3600;
		sample.temperature = 15.0;
		sample.precip_rate = 1.0;
		sample.precip_chance = 40.0;
		sample.wind_kph = 12.0;
		samples.push_back(sample);
	}
	bbq_series band(bbq_band::hourly, QStringLiteral("test"));
	band.set_zone(bbq_utc());
	band.set_samples(std::move(samples));
	bbq_composite composite;
	composite.set_series(std::move(band));
	return composite;
}

QImage render_of(bbq_forecast_graph &graph) {
	QImage image(graph.size(), QImage::Format_ARGB32_Premultiplied);
	image.fill(Qt::black);
	graph.render(&image, QPoint(), QRegion(), QWidget::DrawChildren);
	return image;
}

} // namespace

/*
 * On a phone the axis labels are drawn inside the plot (sec 10.5), at
 * the height the day names use, and a midnight near either edge put
 * "Mon 14" through "21 C" or "10 mm/h". Such a name is left out.
 *
 * Each view is compared with the same view twelve hours later: the hour
 * ticks fall in the same places, the flat weather draws the same, and no
 * midnight is in it -- so along the top the two differ by the divider
 * and by the name, if one was drawn. Under a label only the divider's
 * column may differ. In open plot the name must show as well, which is
 * what proves this can see a name at all.
 */
void test_view::no_day_name_is_drawn_under_an_axis_label() {
	const qint64 midnight = 1600041600; /* 2020-09-14 00:00 UTC */
	bbq_forecast_graph graph;
	graph.set_layout(bbq_layout::mobile);
	graph.set_composite(flat_day(midnight));
	graph.resize(400, 300);
	const qint64 span = 12 * 3600;
	graph.set_view(midnight - span / 2, span);
	render_of(graph);
	const QRect plot = graph.plot_rect();
	QVERIFY(plot.width() > 300);

	for (const int at : {6, plot.width() - 100, plot.width() / 4}) {
		const bool open_plot = at == plot.width() / 4;
		const qint64 from = midnight - qint64(at) * span / plot.width();

		graph.set_view(from, span);
		const QImage with_midnight = render_of(graph);
		graph.set_view(from + span, span);
		const QImage without = render_of(graph);

		int divider = 0;
		int elsewhere = 0;
		for (int y = qMax(0, plot.top() - 2); y < plot.top() + 16; ++y) {
			for (int x = 0; x < graph.width(); ++x) {
				if (with_midnight.pixel(x, y) != without.pixel(x, y)) {
					++(qAbs(x - (plot.left() + at)) <= 1 ? divider : elsewhere);
				}
			}
		}
		const QString where = QStringLiteral("midnight at column %1").arg(at);
		QVERIFY2(divider > 0, qPrintable(where + QStringLiteral(": no divider drawn")));
		if (open_plot) {
			QVERIFY2(elsewhere > 20, qPrintable(where + QStringLiteral(": no name drawn")));
		} else {
			QVERIFY2(elsewhere == 0,
			         qPrintable(where + QStringLiteral(": a name was drawn under a "
			                                           "label, %1 pixels")
			                                    .arg(elsewhere)));
		}
	}
}

/*
 * The wind's maximum was drawn into the rain label's own box: d2a90aa
 * moved rain to the top and left wind where it was, so ticking Wind
 * printed "12 km/h" over "10 mm/h" and neither could be read. With a row
 * of its own, turning wind on changes nothing in the gutter beside the
 * rain and chance labels, and adds a label below them.
 */
void test_view::the_wind_scale_has_a_row_of_its_own() {
	const qint64 midnight = 1600041600;
	bbq_forecast_graph graph;
	graph.set_layout(bbq_layout::desktop);
	graph.set_composite(flat_day(midnight));
	graph.resize(600, 300);
	graph.set_view(midnight + 3600, 12 * 3600);

	const QImage calm = render_of(graph);
	graph.set_show_wind(true);
	const QImage windy = render_of(graph);
	const QRect plot = graph.plot_rect();
	QVERIFY(plot.right() < graph.width() - 30);

	/* The two rows already there, found in the calm picture: the gutter's inked rows. */
	int labels_bottom = -1;
	for (int y = 0; y < plot.top() + plot.height() / 3; ++y) {
		for (int x = plot.right() + 2; x < graph.width(); ++x) {
			if (calm.pixel(x, y) != calm.pixel(graph.width() - 1, graph.height() / 2)) {
				labels_bottom = y;
			}
		}
	}
	QVERIFY(labels_bottom > plot.top());

	int beside = 0;
	int below = 0;
	for (int y = 0; y < plot.top() + plot.height() / 2; ++y) {
		for (int x = plot.right() + 2; x < graph.width(); ++x) {
			if (calm.pixel(x, y) != windy.pixel(x, y)) {
				++(y <= labels_bottom ? beside : below);
			}
		}
	}
	QCOMPARE(beside, 0);
	QVERIFY2(below > 20, "no wind label was drawn");

	/*
	 * And in the wind's colour on a phone, where the labels sit on
	 * plates inside the plot: edge_label set axis_text after drawing a
	 * plate, so the wind's label came out the colour of every other
	 * label. What the label adds there is wind-coloured, and none of it
	 * is the axis text's.
	 */
	bbq_forecast_graph phone;
	phone.set_layout(bbq_layout::mobile);
	phone.set_composite(flat_day(midnight));
	phone.resize(400, 300);
	phone.set_view(midnight + 3600, 12 * 3600);
	const QImage phone_calm = render_of(phone);
	phone.set_show_wind(true);
	const QImage phone_windy = render_of(phone);
	const QRect phone_plot = phone.plot_rect();
	const QRgb axis = phone.palette_colours().axis_text.rgb();
	const QRgb wind = phone.palette_colours().wind.rgb();

	/* Near rather than equal: the letters land a shade off their pen. */
	const auto near = [](QRgb a, QRgb b) {
		return qAbs(qRed(a) - qRed(b)) + qAbs(qGreen(a) - qGreen(b)) +
		               qAbs(qBlue(a) - qBlue(b)) <
		       16;
	};

	int text_rows_bottom = -1;
	for (int y = 0; y < phone_plot.top() + phone_plot.height() / 3; ++y) {
		for (int x = phone_plot.right() - 60; x <= phone_plot.right(); ++x) {
			if (near(phone_calm.pixel(x, y), axis)) {
				text_rows_bottom = y;
			}
		}
	}
	QVERIFY(text_rows_bottom > 0);

	int axis_coloured = 0;
	int wind_coloured = 0;
	for (int y = text_rows_bottom + 1; y < text_rows_bottom + 18; ++y) {
		for (int x = phone_plot.right() - 60; x <= phone_plot.right(); ++x) {
			if (phone_calm.pixel(x, y) == phone_windy.pixel(x, y)) {
				continue;
			}
			axis_coloured += near(phone_windy.pixel(x, y), axis) ? 1 : 0;
			wind_coloured += near(phone_windy.pixel(x, y), wind) ? 1 : 0;
		}
	}
	QCOMPARE(axis_coloured, 0);
	QVERIFY2(wind_coloured > 5, "the phone's wind label is not in the wind's colour");
}

/*
 * On a phone the scale labels are drawn inside the plot and after the
 * readout, so a readout parked near the right edge had "10 mm/h" and
 * "100% rain" printed through it, and a phone's readout stays parked
 * (sec 16.35). It moves down below the labels it would cross. So parking
 * it changes nothing where the labels are, except the cursor's own
 * column; the readout still appears, lower down.
 */
void test_view::a_parked_readout_does_not_cross_the_scale_labels() {
	const qint64 midnight = 1600041600;
	bbq_forecast_graph graph;
	graph.set_layout(bbq_layout::mobile);
	graph.set_composite(flat_day(midnight));
	graph.set_show_wind(true);
	graph.resize(400, 300);
	graph.set_view(midnight + 3600, 12 * 3600);

	const QImage free = render_of(graph);
	const QRect plot = graph.plot_rect();
	const int column = plot.width() - 6;
	graph.set_cursor_column(column);
	const QImage parked = render_of(graph);

	/* The labels' rows, from where the free picture has the axis text. */
	const QRgb axis = graph.palette_colours().axis_text.rgb();
	const auto near = [](QRgb a, QRgb b) {
		return qAbs(qRed(a) - qRed(b)) + qAbs(qGreen(a) - qGreen(b)) +
		               qAbs(qBlue(a) - qBlue(b)) <
		       16;
	};
	const int labels_left = plot.right() - 70;
	int labels_bottom = -1;
	for (int y = 0; y < plot.top() + plot.height() / 3; ++y) {
		for (int x = labels_left; x <= plot.right(); ++x) {
			if (near(free.pixel(x, y), axis)) {
				labels_bottom = y;
			}
		}
	}
	QVERIFY(labels_bottom > plot.top());

	/*
	 * The cursor's own line, which snaps to the nearest real sample
	 * rather than sitting on the column asked for: found as what differs
	 * near the bottom of the plot, where nothing but the line reaches.
	 */
	QSet<int> cursor_line;
	const int low = plot.bottom() - plot.height() / 8;
	for (int x = 0; x < graph.width(); ++x) {
		if (free.pixel(x, low) != parked.pixel(x, low) ||
		    free.pixel(x, low - 1) != parked.pixel(x, low - 1)) {
			cursor_line << x - 1 << x << x + 1;
		}
	}
	QVERIFY(!cursor_line.isEmpty());

	int crossed = 0;
	int readout = 0;
	for (int y = 0; y < plot.top() + plot.height() / 2; ++y) {
		for (int x = labels_left; x <= plot.right(); ++x) {
			if (cursor_line.contains(x) || free.pixel(x, y) == parked.pixel(x, y)) {
				continue;
			}
			++(y <= labels_bottom + 1 ? crossed : readout);
		}
	}
	QCOMPARE(crossed, 0);
	QVERIFY2(readout > 20, "no readout was drawn");
}

/*
 * The graph is painted, so to a screen reader it was an unnamed widget
 * with nothing in it (sec 16.127). It is named, and its description says
 * the reading nearest now -- and the readout's as well while one is
 * parked, in the same fields the row on screen uses.
 */
void test_view::a_screen_reader_is_told_the_reading() {
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	std::vector<bbq_sample> samples;
	for (int i = -6; i < 6; ++i) {
		bbq_sample sample;
		sample.start_utc = now - now % 3600 + i * 3600;
		sample.duration_s = 3600;
		sample.temperature = 15.0;
		sample.wind_kph = 8.0;
		samples.push_back(sample);
	}
	bbq_series band(bbq_band::hourly, QStringLiteral("test"));
	band.set_zone(bbq_utc());
	band.set_samples(std::move(samples));
	bbq_composite composite;
	composite.set_series(std::move(band));

	bbq_forecast_graph graph;
	graph.set_composite(composite);
	graph.resize(600, 300);
	graph.set_view(now - 3 * 3600, 6 * 3600);
	render_of(graph);

	QCOMPARE(graph.accessibleName(), QStringLiteral("Forecast graph"));
	const QString told = graph.accessibleDescription();
	QVERIFY2(told.startsWith(QStringLiteral("Now: ")), qPrintable(told));
	QVERIFY2(told.contains(QStringLiteral("15.0 C")), qPrintable(told));
	QVERIFY2(told.contains(QStringLiteral("8 km/h")), qPrintable(told));
	QVERIFY2(!told.contains(QStringLiteral("At the cursor")), qPrintable(told));

	graph.set_cursor_column(20);
	render_of(graph);
	QVERIFY2(graph.accessibleDescription().contains(QStringLiteral("At the cursor: ")),
	         qPrintable(graph.accessibleDescription()));

	/* Nothing near now in view: said, rather than an empty description. */
	graph.set_cursor_column(-1);
	graph.set_view(now - 40 * 86400, 6 * 3600);
	render_of(graph);
	QCOMPARE(graph.accessibleDescription(), QStringLiteral("No forecast near now in view"));
}

/*
 * Only a pointer could park the readout, so a keyboard reader -- most
 * readers with a screen reader -- heard now and nothing else (sec
 * 16.129). Left and Right step it between real samples, from now when
 * none is parked, and Escape puts it away; the description follows.
 */
void test_view::the_keys_step_the_readout_between_samples() {
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	const qint64 hour = now - now % 3600;
	std::vector<bbq_sample> samples;
	for (int i = -6; i < 6; ++i) {
		bbq_sample sample;
		sample.start_utc = hour + i * 3600;
		sample.duration_s = 3600;
		sample.temperature = 10.0 + i;
		samples.push_back(sample);
	}
	bbq_series band(bbq_band::hourly, QStringLiteral("test"));
	band.set_zone(bbq_utc());
	band.set_samples(std::move(samples));
	bbq_composite composite;
	composite.set_series(std::move(band));

	bbq_forecast_graph graph;
	graph.set_composite(composite);
	graph.resize(600, 300);
	graph.set_view(now - 3 * 3600, 6 * 3600);
	QCOMPARE(graph.focusPolicy(), Qt::StrongFocus);
	render_of(graph);
	QCOMPARE(graph.cursor_column(), -1);

	QTest::keyClick(&graph, Qt::Key_Right);
	const int first = graph.cursor_column();
	QVERIFY(first >= 0);
	render_of(graph);
	QVERIFY2(graph.accessibleDescription().contains(QStringLiteral("At the cursor: ")),
	         qPrintable(graph.accessibleDescription()));

	QTest::keyClick(&graph, Qt::Key_Right);
	const int second = graph.cursor_column();
	QVERIFY(second > first);

	QTest::keyClick(&graph, Qt::Key_Left);
	QCOMPARE(graph.cursor_column(), first);

	/* The first sample stepped to is at or after now, never one behind it. */
	const double per_pixel = 6.0 * 3600 / graph.plot_rect().width();
	QVERIFY2(first * per_pixel >= 3 * 3600 - per_pixel,
	         qPrintable(QStringLiteral("stepped to %1 s into the view, before now at %2")
	                            .arg(first * per_pixel)
	                            .arg(3 * 3600)));

	QTest::keyClick(&graph, Qt::Key_Escape);
	QCOMPARE(graph.cursor_column(), -1);
	render_of(graph);
	QVERIFY(!graph.accessibleDescription().contains(QStringLiteral("At the cursor")));
}

/*
 * Past the last sample in view the view moves on by half a span, and the
 * readout keeps the sample it had, so the next press steps on (sec
 * 16.129) -- else the rest of the forecast was the pointer's alone. And
 * a view with no data in it at all must not leave the keys dead.
 */
void test_view::the_keys_carry_the_view_past_its_edge() {
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	const qint64 hour = now - now % 3600;
	std::vector<bbq_sample> samples;
	for (int i = -24; i < 24; ++i) {
		bbq_sample sample;
		sample.start_utc = hour + i * 3600;
		sample.duration_s = 3600;
		sample.temperature = 10.0;
		samples.push_back(sample);
	}
	bbq_series band(bbq_band::hourly, QStringLiteral("test"));
	band.set_zone(bbq_utc());
	band.set_samples(std::move(samples));
	bbq_composite composite;
	composite.set_series(std::move(band));

	bbq_forecast_graph graph;
	graph.set_composite(composite);
	graph.resize(600, 300);
	const qint64 span = 6 * 3600;
	graph.set_view(now - 3 * 3600, span);
	render_of(graph);

	const qint64 start = graph.view_from_utc();
	int presses = 0;
	while (graph.view_from_utc() == start && presses < 20) {
		QTest::keyClick(&graph, Qt::Key_Right);
		render_of(graph);
		++presses;
	}
	QCOMPARE(graph.view_from_utc(), start + span / 2);
	const int kept = graph.cursor_column();
	QVERIFY2(kept >= 0 && kept < graph.plot_rect().width() / 2 + 5,
	         qPrintable(QStringLiteral("the readout sat at %1 after the move").arg(kept)));

	QTest::keyClick(&graph, Qt::Key_Right);
	QVERIFY(graph.cursor_column() > kept);

	/* A stretch with nothing in it: the keys still move the view. */
	graph.set_cursor_column(-1);
	graph.set_view(now + 30 * 86400, span);
	render_of(graph);
	const qint64 empty = graph.view_from_utc();
	QTest::keyClick(&graph, Qt::Key_Left);
	QCOMPARE(graph.view_from_utc(), empty - span / 2);
}

/*
 * THE ARITHMETIC, AGAINST SOMETHING THIS TREE DID NOT COMPUTE.
 *
 * Black on white is 21:1 and a colour on itself is 1:1 -- both are in
 * WCAG 2.1 itself rather than being this code's own output, which is
 * what makes them worth asserting. A ratio that came from running the
 * function under test would be one witness twice, and a clamp built on
 * wrong arithmetic walks colours confidently to the wrong place.
 *
 * The third is the one that would catch a missing gamma step: #767676
 * on white is the canonical 4.54:1 boundary colour, and a version of
 * this using a plain weighted sum instead of the sRGB transfer function
 * answers about 3.0 for it.
 */
void test_view::the_contrast_ratio_agrees_with_a_published_pair() {
	QVERIFY(qAbs(bbq_contrast_ratio(Qt::black, Qt::white) - 21.0) < 0.01);
	QVERIFY(qAbs(bbq_contrast_ratio(Qt::white, Qt::white) - 1.0) < 0.01);

	const double grey = bbq_contrast_ratio(QColor(0x76, 0x76, 0x76),
	                                       Qt::white);
	QVERIFY2(qAbs(grey - 4.54) < 0.02,
	         qPrintable(QStringLiteral("#767676 on white is %1:1")
	                            .arg(grey)));
}

/*
 * Walked far enough and no further, with its hue intact.
 *
 * The distance matters as much as the direction: a clamp that jumped
 * straight to white would clear every floor and would have thrown away
 * the colour somebody chose, which is the failure this is between.
 */
void test_view::an_ink_is_walked_until_it_clears_the_floor() {
	const QColor ground(0x39, 0x3b, 0x3c);
	const QColor red(0xd5, 0x20, 0x2a);

	QVERIFY(bbq_contrast_ratio(red, ground) < 3.0);

	const QColor lifted = bbq_ensure_contrast(red, ground, 3.0);
	QVERIFY(bbq_contrast_ratio(lifted, ground) >= 3.0);

	/* Only just: one step back down must fail, or it walked too far. */
	QVERIFY(bbq_contrast_ratio(lifted, ground) < 3.3);

	/* Still red. Interpolating towards white would have desaturated it. */
	QVERIFY(lifted.hslSaturation() > 100);
	QCOMPARE(lifted.hslHue(), red.hslHue());

	/* Already clear means untouched, not walked to a rounder number. */
	QCOMPARE(bbq_ensure_contrast(Qt::white, Qt::black, 3.0), QColor(Qt::white));
}

/*
 * The graph's own palette, before and after naming a foreign ground.
 *
 * This is the assertion the widget actually depends on, and it is a
 * RELATIONSHIP rather than a value: the curve must clear the floor
 * against the scrim's worst case, whatever colour that takes. Pinning
 * the lifted red instead would go stale the first time Weather
 * Underground's measured colour was re-measured, and would say nothing
 * about whether the clamp had run.
 *
 * Furniture is asserted unmoved in the same breath. A clamp that lifted
 * the grid to a text floor would have made the graph worse while
 * passing every check aimed at legibility.
 */
void test_view::a_clamped_palette_lifts_the_curve_and_leaves_furniture() {
	bbq_forecast_graph graph;
	graph.set_theme(bbq_theme::dark);

	const bbq_graph_palette plain = graph.palette_colours();

	/*
	 * The dark scrim over a white wallpaper: the palest ground the
	 * widget's picture can land on, and so the one its inks must clear.
	 *
	 * Written out rather than computed here on purpose. Deriving it with
	 * the same expression the widget uses would be that expression
	 * agreeing with itself, which is corroboration from one witness --
	 * and the test does not depend on the exact value in any case. What
	 * it needs is a ground the unclamped palette demonstrably fails
	 * against, which the line below asserts before relying on it.
	 */
	const QColor worst(0x39, 0x3b, 0x3c);
	QVERIFY(bbq_contrast_ratio(plain.temperature, worst) < 3.0);

	graph.set_contrast_ground(worst, 3.0);
	const bbq_graph_palette clamped = graph.palette_colours();

	QVERIFY(bbq_contrast_ratio(clamped.temperature, worst) >= 3.0);
	QVERIFY(bbq_contrast_ratio(clamped.axis_text, worst) >= 3.0);
	QVERIFY(bbq_contrast_ratio(clamped.corrected, worst) >= 3.0);
	QVERIFY(bbq_contrast_ratio(clamped.stale_warning, worst) >= 3.0);

	QCOMPARE(clamped.grid, plain.grid);
	QCOMPARE(clamped.band_shade, plain.band_shade);
	QCOMPARE(clamped.background, plain.background);
}

/*
 * And the off position, which is what the window on this machine uses.
 *
 * Weather Underground's red is a measurement of their chart rather than
 * a decoration (sec 3.8.2), and the on-screen graph draws it exactly.
 * A clamp that leaked into the default would change a documented colour
 * everywhere while looking like a widget change.
 */
void test_view::naming_no_ground_leaves_every_colour_where_it_was() {
	bbq_forecast_graph graph;
	graph.set_theme(bbq_theme::dark);
	const bbq_graph_palette plain = graph.palette_colours();

	graph.set_contrast_ground(QColor(0x39, 0x3b, 0x3c), 3.0);
	QVERIFY(graph.palette_colours().temperature != plain.temperature);

	/* An invalid ground is the way back, and it must go all the way
	 * back rather than to wherever the last clamp left things. */
	graph.set_contrast_ground(QColor(), 3.0);
	QCOMPARE(graph.palette_colours().temperature, plain.temperature);
	QCOMPARE(graph.palette_colours().now_marker, plain.now_marker);
}

namespace {

/*
 * Weather that scores a grilling window: warm, dry and still, in UTC so
 * the policy's local-hour rule lands somewhere the test can predict.
 *
 * COLD FOR THE FIRST FIVE HOURS, and that is the load-bearing part. A
 * fixture warm from its first sample opens a window at the first
 * instant anybody asks about, so the window's start is the QUESTION'S
 * boundary rather than the weather's -- and a test asking whether the
 * start moves with the question then measures clamping and calls it
 * phase. The first draft did exactly that and reported a failure the
 * code did not have.
 */
bbq_composite grillable_days(qint64 from_utc, int days) {
	std::vector<bbq_sample> samples;

	for (int at = 0; at < days * 24; ++at) {
		bbq_sample sample;
		sample.start_utc = from_utc + at * 3600;
		sample.duration_s = 3600;
		sample.temperature = at < 5 ? 0.0 : 25.0;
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
	return composite;
}

/*
 * How many pixels of the window-edge orange are in the shot.
 *
 * By colour and not by position, because the position is the thing
 * under test. #ff8b33 at full alpha is the edge rule; the wash is the
 * same hue at 22 and composites nowhere near it, the now-marker is
 * #ffd400 and the curve is #d5202a. The band is loose enough for the
 * antialiasing on a two-pixel line at a fractional column and tight
 * enough to admit none of those.
 */
int orange_pixels(const QImage &shot) {
	int seen = 0;

	for (int y = 0; y < shot.height(); ++y) {
		for (int x = 0; x < shot.width(); ++x) {
			const QColor at = shot.pixelColor(x, y);
			if (at.red() > 200 && at.green() > 100 && at.green() < 180 &&
			    at.blue() < 110) {
				++seen;
			}
		}
	}

	return seen;
}

} // namespace

/*
 * THE CONTROL, and it is not optional.
 *
 * The test below asserts an ABSENCE, and an absence proves nothing
 * until something has been seen to make the same detector speak. A
 * graph that had stopped drawing edge rules entirely -- or an
 * orange_pixels that matched nothing -- would pass it perfectly.
 */
void test_view::a_window_boundary_in_view_is_drawn() {
	bbq_forecast_graph graph;
	graph.set_theme(bbq_theme::dark);
	graph.set_composite(grillable_days(1600000000, 3));
	graph.resize(900, 400);

	const std::vector<bbq_window> windows = bbq_grill_windows(
	        graph.composite(), bbq_utc(), 1600000000,
	        1600000000 + 3 * 86400, bbq_grill_policy());
	QVERIFY2(!windows.empty(), "the fixture scored no grilling window");

	/* A view wider than the first window, so both its ends are in it. */
	const bbq_window &first = windows.front();
	const qint64 span = (first.end_utc - first.start_utc) * 3;
	graph.set_view(first.start_utc - span / 3, span);

	QVERIFY2(orange_pixels(graph.grab().toImage()) > 0,
	         "no edge rule was drawn for a window wholly in view");
}

/*
 * AND THE CLIPPING (sec 16.30.1).
 *
 * A window running off the side of the view has been cut by the screen,
 * not by the weather. A rule drawn at the cut would say the window
 * starts where the plot does -- a claim about the forecast made by the
 * scroll position, which is the worst kind of wrong a chart can be.
 *
 * The view sits strictly inside the window, so BOTH ends are off-screen
 * and no rule belongs anywhere in the shot.
 */
void test_view::a_window_running_off_the_edge_draws_no_rule_there() {
	bbq_forecast_graph graph;
	graph.set_theme(bbq_theme::dark);
	graph.set_composite(grillable_days(1600000000, 3));
	graph.resize(900, 400);

	const std::vector<bbq_window> windows = bbq_grill_windows(
	        graph.composite(), bbq_utc(), 1600000000,
	        1600000000 + 3 * 86400, bbq_grill_policy());
	QVERIFY(!windows.empty());

	const bbq_window &first = windows.front();
	const qint64 length = first.end_utc - first.start_utc;
	QVERIFY2(length > 3600, "the window is too short to look inside");

	/*
	 * Two ways for a boundary to be out of view, and only the second
	 * tests the guard.
	 *
	 * Far outside, the rule would be drawn at a coordinate thousands of
	 * pixels off the widget and the painter discards it -- so removing
	 * the guard entirely still passes. Measured: it does.
	 *
	 * Just outside is where the guard earns its place. A view starting
	 * a couple of minutes after the window does puts the boundary a few
	 * pixels left of the plot, which is IN THE GUTTER, on the widget,
	 * painted -- an orange rule beside the temperature axis, in the one
	 * place nothing else is drawn.
	 */
	const struct {
		const char *what;
		qint64 from;
		qint64 span;
	} views[] = {
		{ "the middle third, both ends far outside",
		  first.start_utc + length / 3, length / 3 },
		{ "starting two minutes in, the start just off the plot",
		  first.start_utc + 120, 3 * 3600 },
		{ "ending two minutes early, the end just off the plot",
		  first.end_utc - 3 * 3600, 3 * 3600 - 120 },
	};

	for (const auto &view : views) {
		graph.set_view(view.from, view.span);

		const int found = orange_pixels(graph.grab().toImage());
		QVERIFY2(found == 0,
		         qPrintable(QStringLiteral("%1 edge pixel(s) with %2")
		                            .arg(found)
		                            .arg(QString::fromLatin1(view.what))));
	}
}

/*
 * A WINDOW'S EDGES ARE THE WEATHER'S, NOT THE QUESTION'S (sec 16.30.2).
 *
 * Two callers ask this about overlapping ranges -- the header from now,
 * the plot over everything the composite covers -- and a scan that
 * began at whatever it was handed sampled different instants for each,
 * so the same afternoon could be reported ten minutes apart in two
 * places on one screen.
 *
 * Asked three ways here, none of them a multiple of the stride apart,
 * because a fixture whose offsets all happen to align proves the
 * property for the one case where it cannot fail.
 */
void test_view::a_window_lands_where_it_lands_whatever_range_was_asked() {
	const bbq_composite composite = grillable_days(1600000000, 3);
	const bbq_grill_policy policy;
	const qint64 last = 1600000000 + 3 * 86400;

	const auto first_window = [&](qint64 from) {
		const std::vector<bbq_window> found = bbq_grill_windows(
		        composite, bbq_utc(), from, last, policy);
		QTest::qVerify(!found.empty(), "found a window", "", __FILE__,
		               __LINE__);
		return found.front();
	};

	const bbq_window whole = first_window(1600000000);

	/*
	 * The window must open on the weather rather than on the range, or
	 * this measures clamping. Five cold hours are in the fixture for
	 * exactly that, and this asserts they did their job.
	 */
	QVERIFY2(whole.start_utc > 1600000000 + 4 * 3600,
	         "the window opens at the range start, so nothing below is "
	         "about the scan grid");

	/* 137 and 431 seconds: prime-ish, and nowhere near 600. */
	const bbq_window shifted = first_window(1600000000 + 137);
	const bbq_window shifted_again = first_window(1600000000 + 431);

	QCOMPARE(shifted.start_utc, whole.start_utc);
	QCOMPARE(shifted.end_utc, whole.end_utc);
	QCOMPARE(shifted_again.start_utc, whole.start_utc);
	QCOMPARE(shifted_again.end_utc, whole.end_utc);
}

/*
 * THE HALO, ASSERTED AS THE PROPERTY IT EXISTS FOR (sec 16.32).
 *
 * Not "is a halo drawn" -- that is a mechanism, and a test on it would
 * pass a halo one pixel wide, the wrong colour, or on the wrong side.
 * What the curve needs is to clear the contrast floor against WHATEVER
 * IS BESIDE IT, and beside it is a ground this drawing invents: the
 * rain area, the chance wash, a grilling window, or any two at once.
 *
 * So the fixture is certain rain at a rate, which puts both washes over
 * the plot, and the assertion samples what actually surrounds the ink.
 * Reverted, the same measurement reads about 1.4:1.
 */
void test_view::the_curve_clears_the_floor_against_whatever_it_crosses() {
	std::vector<bbq_sample> samples;
	for (int at = 0; at < 24; ++at) {
		bbq_sample sample;
		sample.start_utc = 1600000000 + at * 3600;
		sample.duration_s = 3600;
		sample.temperature = 15.0 + (at % 6);
		sample.precip_chance = 100.0;
		sample.precip_rate = 8.0;
		samples.push_back(sample);
	}

	bbq_series band(bbq_band::hourly, QStringLiteral("test"));
	band.set_samples(std::move(samples));

	bbq_composite composite;
	composite.set_series(std::move(band));

	/*
	 * BOTH LAYOUTS, because a halo is measured in pixels and the two
	 * disagree about how many a line has. The desktop draws at 2.0 wide
	 * with 2.0 sample dots, the phone at 2.6 and 3.0 -- and this was
	 * written, passed and committed against the desktop alone, then
	 * failed on the first run at the phone's numbers (sec 16.32.5).
	 *
	 * That is this project's own recurring fault: a value calibrated
	 * against the one configuration that had ever varied. Iterating
	 * over the pair is the cheapest possible guard against repeating
	 * it.
	 */
	for (const bbq_layout shape : {bbq_layout::desktop, bbq_layout::mobile}) {
		bbq_forecast_graph graph;
		graph.set_theme(bbq_theme::dark);
		graph.set_layout(shape);
		graph.set_composite(composite);
		/*
		 * Samples ON, and it matters. The first draft turned them off to
		 * keep the measurement clean, and the sample dots turned out to be
		 * the only thing that failed: the curve is smoothed, so a knot can
		 * sit well away from the line, and two of them landed on the rain
		 * wash with nothing under them (sec 16.32.1). Excluding them would
		 * have measured the easy half.
		 */
		graph.set_show_samples(true);
		graph.resize(900, 400);
		graph.set_view(1600000000, 12 * 3600);

		const QImage shot = graph.grab().toImage();
		const QColor ink = graph.palette_colours().temperature;

		/*
		 * WALK OUT AND SEE WHICH ARRIVES FIRST: the plot's own ground, or
		 * the wash.
		 *
		 * That ordering IS the property. A fixed sample distance was tried
		 * twice and is the wrong instrument, for two reasons the profiles
		 * showed and no amount of care would have predicted: the ink is
		 * antialiased, so three rows below the last pure #d5202a are still
		 * dark red and read 1.56:1 against it; and a sloped column stretches
		 * both the ink and its halo vertically, so the right distance is
		 * different in every column.
		 *
		 * Walking is immune to both. It does not care how thick the halo is
		 * or how steep the line -- only that the ink is bordered by a colour
		 * this program chose rather than by one the weather painted.
		 */
		/*
		 * CONTRAST, not colour identity, and the difference took three
		 * drafts to find. A 1.5-pixel halo under an antialiased 2.6-pixel
		 * line does not produce a pixel equal to the ground: the profile on
		 * the tighter side reads #d5202a, #33191c, #182128, then the wash.
		 * Nothing there IS the background, and asking for one failed on
		 * eight of seventeen columns while the halo was working perfectly.
		 *
		 * What the curve needs is not a pixel of a particular colour beside
		 * it. It is a border it can be read against -- so the question is
		 * whether contrast reaches the floor before the wash arrives.
		 */
		const auto legible_against = [&](const QColor &at) {
			return bbq_contrast_ratio(ink, at) >= 3.0;
		};

		/*
		 * Unambiguously the wash rather than a blend on the way to it. The
		 * washes are blue where the ground is neutral, so the test is
		 * "clearly bluer than the ink" -- which names no wash's colour and
		 * so does not go stale when an alpha moves.
		 */
		const auto is_wash = [&](const QColor &at) {
			return at.blue() - at.red() > 25;
		};

		/*
		 * The ink or its antialiasing, by hue rather than by equality.
		 *
		 * Finding the ink's extent with `== ink` finds only the pixels that
		 * came out exactly #d5202a, and on a steep segment that can be a
		 * single pixel with the real run twenty deep around it. The
		 * steepness filter below then reads span=1, decides the column is
		 * shallow, and walks ALONG the line -- which is the one direction
		 * the halo does not cover, and it blamed the drawing.
		 *
		 * Red-dominance separates the ink and every blend of it from both
		 * the ground and the washes, which are neutral and blue.
		 */
		const auto ink_like = [](const QColor &at) {
			return at.red() - at.green() > 20;
		};

		int checked = 0;
		int bare = 0;
		int bare_x = 0;

		/*
		 * ACROSS THE INK, WHICH IS NOT ALWAYS DOWN THE COLUMN.
		 *
		 * A halo is a border, so it is measured across the line -- and a
		 * near-vertical segment has no across in a column. Walking up from
		 * the top of one travels ALONG the line and out past its end, where
		 * a flat cap leaves no halo at all: measured at the phone's line
		 * width, x=450 spans thirty rows and reads #36191d then the wash,
		 * and the reading is 2.94:1 for a drawing that is perfectly correct
		 * to its left and right.
		 *
		 * So each axis measures only where it is the across: columns where
		 * the ink is shallow, rows where it is narrow. Together they cover
		 * the whole curve, and neither is asked a question it cannot
		 * answer.
		 */
		const auto sweep = [&](bool by_column) {
			const int outer = by_column ? shot.width() : shot.height();
			const int inner = by_column ? shot.height() : shot.width();

			/*
			 * EVERY line, not every twenty-fifth. A sample dot is about
			 * seven pixels across, so a coarse step hits one only by luck
			 * -- and the dots turned out to be the part that failed
			 * (sec 16.32.1). Stepping by 25 the dot-ring sabotage went
			 * undetected; stepping by one it does not.
			 */
			for (int at = 20; at < outer - 20; ++at) {
				int first = -1;
				int last = -1;


				for (int step = 1; step < inner - 1; ++step) {
					const QColor px = by_column ? shot.pixelColor(at, step)
					                            : shot.pixelColor(step, at);
					if (px != ink) {
						continue;
					}
					if (first < 0) {
						first = step;
					}
					last = step;
				}

				if (first < 0) {
					continue;
				}

				const auto pixel = [&](int step) {
					return by_column ? shot.pixelColor(at, step)
					                 : shot.pixelColor(step, at);
				};

				/*
				 * A coarse filter only. The exact-match extent understates
				 * a steep run badly -- a near-vertical segment can show one
				 * pixel of exactly #d5202a with twenty of blend around it
				 * -- so the real check for "running along this axis" is in
				 * the walk below, which notices that it is still in ink
				 * after four steps.
				 */
				if (last - first > 4) {
					continue;
				}

				if (first < 12 || last + 12 >= inner) {
					continue;
				}

				const std::pair<int, int> walks[] = {{first, -1}, {last, 1}};

				for (const std::pair<int, int> &walk : walks) {
					bool along = true;
					bool decided = false;

					for (int step = 1; step <= 10 && !decided; ++step) {
						const QColor px =
						        pixel(walk.first + walk.second * step);

						/*
						 * FOUR STEPS STILL IN INK MEANS THIS IS THE LINE'S
						 * OWN DIRECTION, not its border. Walking that way
						 * leaves the segment past its flat cap, where there
						 * is no halo by construction -- and the reading
						 * blames a drawing that is correct to either side.
						 */
						if (ink_like(px)) {
							if (step >= 4) {
								break;
							}
							continue;
						}

						along = false;

						if (legible_against(px)) {
							decided = true;
						} else if (is_wash(px)) {
							++bare;
							bare_x = at;
							decided = true;
						}
					}

					if (!along) {
						++checked;
					}
				}
			}
		};

		sweep(true);
		sweep(false);

		QVERIFY2(checked >= 16,
		         qPrintable(QStringLiteral("only %1 side(s) had the curve in "
		                                   "them, so this measured almost "
		                                   "nothing")
		                            .arg(checked)));

		QVERIFY2(bare == 0,
		         qPrintable(QStringLiteral("%1 of %2 side(s) put the curve "
		                                   "straight onto the wash with no "
		                                   "ground of its own, at x=%3, in "
		                                   "the %4 layout")
		                            .arg(bare)
		                            .arg(checked)
		                            .arg(bare_x)
		                            .arg(shape == bbq_layout::mobile
		                                         ? QStringLiteral("mobile")
		                                         : QStringLiteral("desktop"))));
	}
}

/*
 * The readout box, where it cannot fit.
 *
 * The shrinking loop drops fields while there are more than two, so a
 * plot narrower than the time and the temperature together leaves a box
 * wider than the space -- and then no position satisfies both edges.
 * Which edge loses is decided by the order the clamps run in, and it is
 * invisible from a desktop window, where the box always fits.
 *
 * ASSERT THE RELATIONSHIP: the box must start inside the plot in every
 * case, including the one where it cannot end inside it. Asserting the
 * fitting cases alone passes against either order.
 */
void test_view::a_readout_too_wide_to_fit_keeps_its_left_edge() {
	const double left = 40.0;
	const double right = 340.0;

	struct {
		const char *what;
		double centre;
		double box_w;
	} const cases[] = {
		{"room on both sides", 200.0, 120.0},
		{"hard against the right", 338.0, 120.0},
		{"hard against the left", 41.0, 120.0},
		{"exactly as wide as the plot", 200.0, 300.0},
		{"wider than the plot", 200.0, 400.0},
		{"far wider, cursor at the left", 45.0, 900.0},
	};

	for (const auto &c : cases) {
		const double x = bbq_readout_box_x(c.centre, c.box_w, left, right);

		QVERIFY2(x >= left,
		         qPrintable(QStringLiteral("%1: box starts at %2, left of "
		                                   "the plot at %3 -- the time and "
		                                   "the temperature are off the edge")
		                            .arg(QString::fromLatin1(c.what))
		                            .arg(x)
		                            .arg(left)));
	}

	/* And where it DOES fit, it is still centred and still inside. */
	const double fits = bbq_readout_box_x(200.0, 120.0, left, right);
	QCOMPARE(fits, 140.0);
	QVERIFY(fits + 120.0 <= right);
}

/*
 * The readout's time, where the column holds more than one sample.
 *
 * The value drawn is the mean over the column -- sec 3.7 requires the
 * trace and the readout to be replaced together -- so a single sample's
 * timestamp beside it claims a precision nobody measured. Sec 13.2
 * already refuses that claim for the sample marks; this is the same
 * refusal in text.
 *
 * The single-sample case is asserted too, because it is the one that
 * must NOT change: deriving the time from the cursor put 05:59 in the
 * readout for a sample stamped 06:00.
 */
void test_view::a_column_holding_several_samples_reads_as_a_range() {
	const QTimeZone utc = QTimeZone::utc();
	const qint64 noon = QDateTime(QDate(2026, 9, 7), QTime(12, 0), utc)
	                            .toSecsSinceEpoch();

	/*
	 * ASSERT THE RELATIONSHIP FIRST, because it is what survives a
	 * change of format -- and because QCOMPARE aborts the function, so
	 * whichever assertion runs first is the only one a sabotage run
	 * proves. Pinning the exact spellings below is worth having and is
	 * not what this test is for.
	 */
	const struct {
		int count;
		qint64 last;
		bool wide;
	} several[] = {
		{2, noon + 300, false},
		{2, noon + 300, true},
		{24, noon + 86400, false},
		{260, noon + 11 * 86400, true},
	};

	for (const auto &c : several) {
		const QString many =
		        bbq_readout_time_label(noon, c.last, c.count, c.wide, utc);
		const QString one =
		        bbq_readout_time_label(noon, noon, 1, c.wide, utc);

		QVERIFY2(many != one,
		         qPrintable(QStringLiteral("%1 sample(s) spanning %2 s read "
		                                   "as \"%3\", the same as a single "
		                                   "sample -- the mean is wearing one "
		                                   "sample's timestamp")
		                            .arg(c.count)
		                            .arg(c.last - noon)
		                            .arg(many)));
	}

	/* One sample: its own stamp, both spellings, unchanged. */
	QCOMPARE(bbq_readout_time_label(noon, noon, 1, false, utc),
	         QStringLiteral("12:00"));
	QCOMPARE(bbq_readout_time_label(noon, noon, 1, true, utc),
	         QStringLiteral("Mon 12:00"));

	/* Several within the day: a range, and it still starts where it did. */
	const QString within =
	        bbq_readout_time_label(noon, noon + 6 * 3600, 7, false, utc);
	QCOMPARE(within, QStringLiteral("12:00-18:00"));

	/* Across days the weekday is not enough, so both dates are named. */
	const QString across =
	        bbq_readout_time_label(noon, noon + 11 * 86400, 260, true, utc);
	QCOMPARE(across, QStringLiteral("7 Sep 12:00-18 Sep 12:00"));
	QCOMPARE(bbq_readout_time_label(noon, noon + 11 * 86400, 260, false, utc),
	         QStringLiteral("7 Sep-18 Sep"));

}

/*
 * The day dividers and their names, at a span nobody designed for.
 *
 * Sec 13.2 stops the sample marks once they would merge. The day
 * furniture had no such rule, and the span became the reader's to
 * choose: at a year it is 365 dividers across the plot, which draws it
 * as a barcode and the names as a smear -- structure claiming a
 * regularity that belongs to the calendar rather than to the data.
 *
 * ASKED OF THE FUNCTION, not of the pixels, and the first attempt here
 * was the other way. A divider is a one-pixel line at a fractional x,
 * so nearly all its ink is an antialiased blend and a colour-match
 * counter found none of it even at a three-day span -- the control
 * caught that, which is what a control is for. Loosening the tolerance
 * until it passed would have been fitting the instrument to the
 * answer. The end-to-end half is a screenshot at each span, which is
 * how this project checks drawing anyway.
 */
void test_view::day_furniture_goes_away_once_the_days_would_crowd() {
	const double name = 40.0;

	/* Fewer than two midnights: nothing to crowd against. */
	QVERIFY(bbq_day_furniture_fits(-1.0, name));

	/*
	 * The relationship, over spans that actually occur. A day is
	 * 86400 s, so the gap in pixels is 86400 / (span / plot width).
	 */
	const struct {
		const char *what;
		double span_s;
		double plot_px;
		bool wanted;
	} cases[] = {
		{"a day, on a desktop", 86400, 860, true},
		{"a day, on the Fold's cover screen", 86400, 300, true},
		{"the sixteen days of data, desktop", 16 * 86400.0, 860, true},
		{"a year, desktop", 365 * 86400.0, 860, false},
		{"a year, cover screen", 365 * 86400.0, 300, false},
		{"the ten-year ceiling", 3650 * 86400.0, 860, false},
	};

	for (const auto &c : cases) {
		const double gap = 86400.0 / (c.span_s / c.plot_px);
		const bool fits = bbq_day_furniture_fits(gap, name);

		QVERIFY2(fits == c.wanted,
		         qPrintable(QStringLiteral("%1: midnights %2 px apart with a "
		                                   "%3 px name -- drawn=%4, wanted=%5")
		                            .arg(QString::fromLatin1(c.what))
		                            .arg(gap, 0, 'f', 1)
		                            .arg(name)
		                            .arg(fits)
		                            .arg(c.wanted)));
	}

	/*
	 * And it is the NAME that decides, not a constant: the same
	 * spacing flips as the label grows, which is what makes the rule
	 * follow the font instead of assuming one.
	 */
	QVERIFY(bbq_day_furniture_fits(50.0, 40.0));
	QVERIFY(!bbq_day_furniture_fits(50.0, 60.0));
}

/*
 * The grill windows, cached against the composite.
 *
 * The scan ran inside paintEvent, so a drag paid for it on every mouse
 * move -- 2.2 ms for three days of span, 18.8 ms for thirty, 195 ms for
 * a year, measured over this fixture. It is linear in the composite's
 * span, and the composite grows as the archive fills, which is what
 * this program is for.
 *
 * ASSERT BOTH HALVES. That the cache agrees with a fresh scan is the
 * easy one and a cache that never invalidates passes it; the half that
 * catches that is the second composite, where the answer has to have
 * changed.
 */
void test_view::the_window_scan_is_kept_and_forgotten_with_the_composite() {
	const auto fresh = [](const bbq_composite &c) {
		return bbq_grill_windows(c, c.zone(), c.begin_utc(), c.end_utc(),
		                         bbq_grill_policy());
	};

	bbq_forecast_graph graph;

	const bbq_composite first = grillable_days(1600000000, 3);
	graph.set_composite(first);

	const std::vector<bbq_window> wanted_first = fresh(first);
	QVERIFY2(!wanted_first.empty(), "the fixture produced no windows, so "
	                                "neither half of this can discriminate");
	QCOMPARE(graph.grill_windows().size(), wanted_first.size());

	for (std::size_t i = 0; i < wanted_first.size(); ++i) {
		QCOMPARE(graph.grill_windows()[i].start_utc, wanted_first[i].start_utc);
		QCOMPARE(graph.grill_windows()[i].end_utc, wanted_first[i].end_utc);
	}

	/*
	 * A different composite, far enough away that no window of the
	 * first could be mistaken for one of the second.
	 */
	const bbq_composite second = grillable_days(1600000000 + 40 * 86400, 5);
	const std::vector<bbq_window> wanted_second = fresh(second);
	QVERIFY(wanted_second.size() != wanted_first.size());

	graph.set_composite(second);

	QVERIFY2(graph.grill_windows().size() == wanted_second.size(),
	         qPrintable(QStringLiteral("after replacing the composite the "
	                                   "graph reports %1 window(s), the new "
	                                   "data has %2 and the old had %3 -- the "
	                                   "scan was not forgotten")
	                            .arg(graph.grill_windows().size())
	                            .arg(wanted_second.size())
	                            .arg(wanted_first.size())));

	QCOMPARE(graph.grill_windows().front().start_utc,
	         wanted_second.front().start_utc);
}

/*
 * The graph swaps a translucent fill for an opaque one over a known
 * ground and calls the result unchanged. That is the claim tested here,
 * and it is deliberately not "does bbq_flatten_over reproduce Qt's
 * rounding" -- that function asks Qt for the blend, so such a test would
 * be Qt agreeing with itself, which sec 16.89 records as the reason this
 * one is shaped the way it is.
 *
 * What is checked instead is the substitution: fill an area with the
 * ground and blend the translucent colour over it, fill a second area
 * with the ground and paint the flattened colour opaquely, and require
 * the two IMAGES to be identical. That would fail if the blend were not
 * uniform across the area, if it depended on position, or if an opaque
 * fill took a path that landed anywhere else -- none of which the
 * one-pixel probe inside bbq_flatten_over can see on its own.
 *
 * Every alpha rather than a few, because rounding is where this breaks
 * and it will not break at 0, 128 and 255.
 */
void test_view::bbq_flatten_matches_qt() {
	const QList<QColor> grounds = {
		QColor(0, 0, 0),
		QColor(255, 255, 255),
		QColor(18, 20, 24),
		QColor(240, 238, 233),
		QColor(90, 30, 130),
		QColor(7, 199, 61),
	};
	const QList<QColor> inks = {
		QColor(255, 160, 60),
		QColor(0, 0, 0),
		QColor(255, 255, 255),
		QColor(45, 111, 181),
		QColor(3, 250, 128),
	};

	/*
	 * Narrow and tall, which is the shape the window shades are and the
	 * shape the whole change is about.
	 */
	const QRect area(1, 0, 5, 40);

	int checked = 0;

	for (const QColor &ground : grounds) {
		for (const QColor &ink : inks) {
			for (int alpha = 0; alpha <= 255; ++alpha) {
				QColor src = ink;
				src.setAlpha(alpha);

				QImage blended(8, 40, QImage::Format_ARGB32_Premultiplied);
				blended.fill(ground);
				{
					QPainter painter(&blended);
					painter.fillRect(area, src);
				}

				QImage flattened(8, 40, QImage::Format_ARGB32_Premultiplied);
				flattened.fill(ground);
				{
					QPainter painter(&flattened);
					painter.fillRect(area, bbq_flatten_over(src, ground));
				}

				if (blended != flattened) {
					QFAIL(qPrintable(
					        QStringLiteral("ground %1 ink %2 alpha %3: blended "
					                       "%4, flattened %5")
					                .arg(ground.name(), ink.name())
					                .arg(alpha)
					                .arg(blended.pixelColor(3, 20).name(),
					                     flattened.pixelColor(3, 20).name())));
				}
				++checked;
			}
		}
	}

	/*
	 * The sweep is evidence only if it ran over what it says it did.
	 */
	QCOMPARE(checked, int(grounds.size() * inks.size()) * 256);
}

namespace {

/*
 * The largest distance from any input point to the polyline that
 * survived. This is the quantity Douglas-Peucker bounds, so it is the
 * quantity to assert -- not the point count, which is a property of the
 * data, and not the output itself, which would be this file agreeing
 * with the implementation about a particular answer.
 */
double worst_departure(const QPolygonF &before, const QPolygonF &after) {
	double worst = 0.0;

	for (const QPointF &p : before) {
		double best = std::numeric_limits<double>::max();

		for (int at = 0; at + 1 < after.size(); ++at) {
			const QPointF a = after[at];
			const QPointF b = after[at + 1];
			const double dx = b.x() - a.x();
			const double dy = b.y() - a.y();
			const double len_squared = dx * dx + dy * dy;

			double t = 0.0;
			if (len_squared > 1e-18) {
				t = ((p.x() - a.x()) * dx + (p.y() - a.y()) * dy) /
				    len_squared;
				t = std::clamp(t, 0.0, 1.0);
			}

			best = std::min(best, std::hypot(p.x() - (a.x() + t * dx),
			                                 p.y() - (a.y() + t * dy)));
		}

		worst = std::max(worst, best);
	}

	return worst;
}

} // namespace

/*
 * The guarantee the drawing relies on: nothing moves further than the
 * tolerance. The graph simplifies the temperature curve before stroking
 * it and calls the picture unchanged, which is only honest if this
 * holds -- so it is checked against the SEGMENTS that survive rather
 * than against the vertices, since a dropped point is judged by how far
 * it sits from the line now drawn in its place.
 *
 * The inputs are chosen to be hostile rather than representative. A
 * smooth arc is the easy case and the one the optimisation was measured
 * on; a sawtooth, a step and a spike are what would expose a simplifier
 * that walks past accumulated drift -- which the first attempt at this
 * did, reducing a 429-point arc to 7.
 */
void test_view::bbq_simplify_keeps_every_point_within_tolerance() {
	const QList<double> tolerances = {0.001, 0.02, 0.1, 1.0, 5.0};

	QList<QPolygonF> shapes;

	QPolygonF arc;
	QPolygonF sawtooth;
	QPolygonF spike;
	QPolygonF flat;
	QPolygonF staircase;

	for (int at = 0; at < 400; ++at) {
		const double x = at;
		arc << QPointF(x, 200.0 + 150.0 * std::sin(at / 61.0));
		sawtooth << QPointF(x, at % 7 < 4 ? 100.0 : 140.0);
		spike << QPointF(x, at == 200 ? 10.0 : 300.0);
		flat << QPointF(x, 123.0);
		staircase << QPointF(x, 50.0 + 10.0 * (at / 40));
	}

	shapes << arc << sawtooth << spike << flat << staircase;

	int checked = 0;

	for (const QPolygonF &shape : shapes) {
		for (double tolerance : tolerances) {
			const QPolygonF kept = bbq_simplify_polyline(shape, tolerance);

			QVERIFY2(kept.size() >= 2, "a polyline must keep its ends");
			QCOMPARE(kept.first(), shape.first());
			QCOMPARE(kept.last(), shape.last());
			QVERIFY2(kept.size() <= shape.size(),
			         "simplifying cannot add vertices");

			const double worst = worst_departure(shape, kept);
			if (worst > tolerance + 1e-9) {
				QFAIL(qPrintable(
				        QStringLiteral("tolerance %1: a point moved %2")
				                .arg(tolerance)
				                .arg(worst)));
			}

			++checked;
		}
	}

	QCOMPARE(checked, int(shapes.size() * tolerances.size()));
}

/*
 * The bound above is satisfied by a simplifier that removes NOTHING, so
 * on its own it cannot tell a working one from an inert one -- the
 * vacuous pass of the guidelines, wearing a proof.
 *
 * These are the two ends. A straight line has no vertex worth keeping
 * whatever the tolerance, and a spike is exactly what a tolerance below
 * its height must not lose. A simplifier that fails either is broken in
 * a way the distance bound is blind to.
 */
void test_view::bbq_simplify_keeps_what_a_curve_needs() {
	QPolygonF straight;
	for (int at = 0; at < 300; ++at) {
		straight << QPointF(at, 7.0 + 0.25 * at);
	}
	QCOMPARE(bbq_simplify_polyline(straight, 0.02).size(), 2);

	QPolygonF spike;
	for (int at = 0; at < 300; ++at) {
		spike << QPointF(at, at == 150 ? 0.0 : 200.0);
	}
	const QPolygonF kept = bbq_simplify_polyline(spike, 0.02);
	QVERIFY2(kept.contains(QPointF(150, 0.0)),
	         "a spike far outside the tolerance was dropped");

	/* And a tolerance wider than the spike is allowed to lose it. */
	QCOMPARE(bbq_simplify_polyline(spike, 400.0).size(), 2);

	/* Degenerate inputs must not divide by a zero-length segment. */
	QPolygonF same;
	same << QPointF(5.0, 5.0) << QPointF(5.0, 5.0) << QPointF(5.0, 5.0);
	QCOMPARE(bbq_simplify_polyline(same, 0.02).size(), 2);
}

/*
 * The sample dots are stamped from a cache of pixmaps built from the
 * palette (project.md sec 16.92), so a theme change has to throw that
 * cache away. Nothing else in the picture would show it if it did not:
 * the curve, the grid and the ground would all turn light while the
 * dots stayed dark, and the dots are small.
 *
 * Checked by colour rather than by asking the widget what it cached.
 * The dark ground is what a stale ring would be drawn in, and after a
 * switch to light there should be none of it anywhere on the plot --
 * which is a claim about the PICTURE, and so survives the cache being
 * reorganised.
 */
void test_view::the_sample_dots_follow_a_theme_change() {
	bbq_forecast_graph graph;
	graph.set_composite(grillable_days(1600000000, 2));
	graph.resize(600, 400);
	graph.set_view(1600000000, 2 * 86400LL);

	graph.set_theme(bbq_theme::dark);
	const QColor dark_ground = graph.palette_colours().background;
	const QImage dark_shot = graph.grab().toImage();

	/*
	 * The control: the dark render must actually CONTAIN the colour
	 * being searched for, or the assertion below passes by finding
	 * nothing in a picture that never had any.
	 */
	int dark_ground_pixels = 0;
	for (int y = 0; y < dark_shot.height(); ++y) {
		for (int x = 0; x < dark_shot.width(); ++x) {
			if (dark_shot.pixelColor(x, y) == dark_ground) {
				++dark_ground_pixels;
			}
		}
	}
	QVERIFY2(dark_ground_pixels > 1000,
	         "the dark render does not contain its own ground colour, so "
	         "the search below would prove nothing");

	graph.set_theme(bbq_theme::light);
	const QImage light_shot = graph.grab().toImage();
	QVERIFY(graph.palette_colours().background != dark_ground);

	int stale = 0;
	for (int y = 0; y < light_shot.height(); ++y) {
		for (int x = 0; x < light_shot.width(); ++x) {
			if (light_shot.pixelColor(x, y) == dark_ground) {
				++stale;
			}
		}
	}

	if (stale != 0) {
		QFAIL(qPrintable(
		        QStringLiteral("%1 pixel(s) of the dark ground survived a "
		                       "switch to light -- the dot stamps were not "
		                       "rebuilt")
		                .arg(stale)));
	}
}

/*
 * Every stamp must carry the device pixel ratio it was rendered at, and
 * be sized in device pixels to match (project.md sec 16.99).
 *
 * A QPixmap defaults to a ratio of 1 and is then drawn at its PIXEL size
 * whatever surface it lands on -- so on a HiDPI screen the sample dots
 * came out about half the size they should be. That shipped in sec
 * 16.92 and no test could see it, because every offscreen render this
 * project makes runs at a ratio of 1.
 *
 * Asserted on the stamps rather than on a render, after three attempts
 * to infer it from one measured something else each time: the difference
 * between a marked and unmarked render contains the curve as well, and
 * the dot's fill is drawn in the curve's own colour, so pixels where
 * they coincide are invisible to it. The property is a property of the
 * pixmap, so the test holds the pixmap.
 */
void test_view::a_dot_stamp_carries_the_ratio_it_was_rendered_at() {
	const QColor ring(20, 22, 26);
	const QColor fill(213, 32, 42);
	const double radius = 3.0;

	int checked = 0;

	for (double ratio : {1.0, 1.5, 2.0, 3.0}) {
		const std::vector<QPixmap> stamps =
		        bbq_dot_stamps(ring, fill, radius, ratio);

		QVERIFY2(!stamps.empty(), "no stamps were rendered");

		const QSize logical = stamps.front().deviceIndependentSize().toSize();

		for (const QPixmap &stamp : stamps) {
			QCOMPARE(stamp.devicePixelRatio(), ratio);

			/*
			 * The claim that matters: the same LOGICAL size at every
			 * ratio, with the pixels to back it. A stamp left at ratio
			 * 1 has the right pixel count and the wrong logical size,
			 * which is exactly the defect.
			 */
			QCOMPARE(stamp.deviceIndependentSize().toSize(), logical);
			QCOMPARE(stamp.width(), int(std::lround(logical.width() * ratio)));

			QVERIFY2(!stamp.isNull(), "a stamp came back null");
			++checked;
		}
	}

	QCOMPARE(checked, 4 * 8);

	/*
	 * The control: the logical size must be the same across ratios, so
	 * compare one against another rather than each against itself. Two
	 * runs agreeing that a stamp equals its own size would pass however
	 * wrong both were.
	 */
	const QSize at_one =
	        bbq_dot_stamps(ring, fill, radius, 1.0).front()
	                .deviceIndependentSize().toSize();
	const QSize at_three =
	        bbq_dot_stamps(ring, fill, radius, 3.0).front()
	                .deviceIndependentSize().toSize();
	QCOMPARE(at_three, at_one);

	/* And the pixels really are there, rather than the ratio alone. */
	QCOMPARE(bbq_dot_stamps(ring, fill, radius, 3.0).front().width(),
	         at_one.width() * 3);
}

/*
 * The caption placement asks whether a line crosses a box, and this is
 * that question (project.md sec 16.107).
 *
 * Sec 3.19.2 moved the "bias-corrected" caption off the TEMPERATURE
 * trace by choosing the side from that trace's position. It said
 * nothing about the corrected line itself, which starts at the
 * caption's anchor and runs right underneath it -- so where the
 * correction climbs, it climbs through its own label. Seen on the
 * mobile layout, whose plot is taller and narrower, so the same rise
 * covers more vertical distance across the caption's hundred and twenty
 * pixels.
 *
 * Tested here rather than on the rendered pixels because the caption
 * and the line it labels are drawn in the SAME colour: a pixel test
 * cannot tell which is which, and would pass on a picture where they
 * sat on top of each other.
 */
void test_view::a_caption_box_knows_when_a_line_crosses_it() {
	const QRectF box(100.0, 50.0, 120.0, 14.0);

	/* Well above, well below, and to either side: all clear. */
	QVERIFY(!bbq_box_meets_polyline(box, QPolygonF({QPointF(150, 10)})));
	QVERIFY(!bbq_box_meets_polyline(box, QPolygonF({QPointF(150, 200)})));
	QVERIFY(!bbq_box_meets_polyline(box, QPolygonF({QPointF(10, 55)})));
	QVERIFY(!bbq_box_meets_polyline(box, QPolygonF({QPointF(400, 55)})));

	/* Inside. */
	QVERIFY(bbq_box_meets_polyline(box, QPolygonF({QPointF(150, 55)})));

	/* The edges belong to the box, so a line grazing it counts. */
	QVERIFY(bbq_box_meets_polyline(box, QPolygonF({QPointF(100, 50)})));
	QVERIFY(bbq_box_meets_polyline(box, QPolygonF({QPointF(220, 64)})));

	/* An empty line meets nothing, which is the no-correction case. */
	QVERIFY(!bbq_box_meets_polyline(box, QPolygonF()));

	/*
	 * THE CASE THAT PROMPTED IT: a run that starts level with the box
	 * and climbs through it. One point inside is enough, and the
	 * question is whether a rising line is caught at all -- a helper
	 * that only looked at the first vertex would say no.
	 */
	QPolygonF climbing;
	for (int at = 0; at < 130; ++at) {
		climbing << QPointF(100.0 + at, 80.0 - at * 0.4);
	}
	QVERIFY2(bbq_box_meets_polyline(box, climbing),
	         "a line rising through the caption was not noticed");

	/*
	 * And the control: the same rise, moved down so it passes below.
	 * Without this the test would pass against a helper that answered
	 * true for everything.
	 */
	QPolygonF below;
	for (int at = 0; at < 130; ++at) {
		below << QPointF(100.0 + at, 300.0 - at * 0.4);
	}
	QVERIFY2(!bbq_box_meets_polyline(box, below),
	         "a line well below the caption was called a collision");
}

/*
 * A corrected rain line that says what the forecast already said is not
 * drawn (project.md sec 16.97.5).
 *
 * The rain bias is floored at zero (sec 16.97), so where a band has
 * been under-forecasting the correction declines to act and the
 * corrected rate is the forecast's own. Sec 12.10 already suppressed an
 * EMPTY overlay, because a line that says nothing still has to be read
 * before it can be dismissed; this one is worse than empty -- a line
 * lying on the forecast says it was checked and found right, when it
 * was checked, found too dry, and left alone.
 *
 * Detected by the overlay's own ink, which is the rain colour darkened
 * and is not the colour of the rain area beneath it, so the two can be
 * told apart in a render.
 */
void test_view::a_rain_overlay_that_repeats_the_forecast_is_not_drawn() {
	const auto build = [](double corrected_scale) {
		std::vector<bbq_sample> forecast;
		for (int at = 0; at < 48; ++at) {
			bbq_sample sample;
			sample.start_utc = 1600000000 + at * 3600;
			sample.duration_s = 3600;
			sample.temperature = 14.0;
			sample.precip_rate = 1.0 + 0.5 * std::sin(at / 4.0);
			forecast.push_back(sample);
		}

		bbq_series band(bbq_band::hourly, QStringLiteral("test"));
		band.set_zone(bbq_utc());
		band.set_samples(forecast);

		bbq_composite composite;
		composite.set_series(std::move(band));

		std::vector<bbq_sample> corrected = forecast;
		for (bbq_sample &sample : corrected) {
			sample.precip_rate = *sample.precip_rate * corrected_scale;
		}

		bbq_series overlay(bbq_band::corrected,
		                   QStringLiteral("bias-corrected"));
		overlay.set_zone(bbq_utc());
		overlay.set_samples(std::move(corrected));

		bbq_forecast_graph graph;
		graph.set_theme(bbq_theme::dark);
		graph.set_composite(composite);
		graph.set_corrected(overlay);
		graph.resize(700, 420);
		graph.set_view(1600000000, 2 * 86400LL);

		const QColor ink = graph.palette_colours().rain.darker(150);
		const QImage shot = graph.grab().toImage();

		int found = 0;
		for (int y = 0; y < shot.height(); ++y) {
			for (int x = 0; x < shot.width(); ++x) {
				const QColor at = shot.pixelColor(x, y);
				const int away = qMax(qMax(qAbs(at.red() - ink.red()),
				                           qAbs(at.green() - ink.green())),
				                      qAbs(at.blue() - ink.blue()));
				if (away < 20) {
					++found;
				}
			}
		}

		return found;
	};

	/*
	 * THE CONTROL FIRST, because "not drawn" is what a broken renderer
	 * reports for everything. A correction that genuinely reduces the
	 * rain must be visible, or the assertion below means nothing.
	 */
	const int reduced = build(0.6);
	QVERIFY2(reduced > 100,
	         qPrintable(QStringLiteral("a correction that halves the rain "
	                                   "drew only %1 pixel(s), so this test "
	                                   "cannot see an overlay at all")
	                            .arg(reduced)));

	/* And one that changes nothing must not be drawn at all. */
	const int identical = build(1.0);
	if (identical > 0) {
		QFAIL(qPrintable(QStringLiteral(
		        "an overlay identical to the forecast drew %1 pixel(s): it "
		        "says the forecast was checked and found right, when it was "
		        "checked and left alone").arg(identical)));
	}
}

