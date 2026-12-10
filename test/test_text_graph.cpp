#include <QApplication>
#include <QDateTime>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QTest>
#include <QTimeZone>

#include <functional>

#include "graph/text_graph.h"
#include "ui/theme.h"

namespace {

const QSize cell(8, 16);
const int cols = 80;
const int rows = 24;

/* The plot of an 80 by 24 graph: gutters of 6 and 9, one row above. */
const int plot_left = 6;
const int plot_cols = 65;
const int plot_top = 1;
const int plot_rows = 20;

class text_probe : public bbq_text_graph {
public:
	using bbq_forecast_graph::keyPressEvent;
	using bbq_forecast_graph::mouseMoveEvent;

	void press(int key, const QString &text = QString()) {
		QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier, text);
		keyPressEvent(&event);
	}

	bbq_text_canvas picture() { return draw(cols, rows, cell); }
};

/*
 * An hourly band about now, a day each way, its samples made by `fill`.
 *
 * Counted from ten minutes ago and not from the hour. On the hour's own
 * samples, half past is midway between two, and which is the nearest then
 * depends on how wide a column is: the two graphs named different ones,
 * for some ten minutes of every hour.
 */
bbq_composite about_now(const std::function<void(int, bbq_sample &)> &fill,
                        const std::function<bool(int)> &missing = [](int) { return false; }) {
	const qint64 hour = QDateTime::currentSecsSinceEpoch() - 600;
	std::vector<bbq_sample> samples;
	for (int h = -24; h < 48; ++h) {
		if (missing(h)) {
			continue;
		}
		bbq_sample sample;
		sample.start_utc = hour + h * 3600;
		sample.duration_s = 3600;
		fill(h, sample);
		samples.push_back(sample);
	}
	bbq_series series(bbq_band::hourly, QStringLiteral("test"));
	series.set_samples(std::move(samples));
	series.set_zone(QTimeZone::utc());
	series.set_fetched_utc(hour);
	bbq_composite composite;
	composite.set_series(std::move(series));
	return composite;
}

bool is_braille(const QString &glyph) {
	const ushort code = glyph.at(0).unicode();
	return code > 0x2800 && code <= 0x28ff;
}

bool is_block(const QString &glyph) {
	const ushort code = glyph.at(0).unicode();
	return code >= 0x2581 && code <= 0x2588;
}

/* The plot row a column's line crosses first from the top, or -1. */
int line_row(bbq_text_canvas &canvas, int x) {
	for (int y = 0; y < plot_rows; ++y) {
		if (is_braille(canvas.at(plot_left + x, plot_top + y).glyph)) {
			return y;
		}
	}
	return -1;
}

} // namespace

class test_text_graph : public QObject {
	Q_OBJECT

private slots:
	void the_line_climbs_where_the_temperature_does();
	void a_gap_in_the_data_is_a_gap_in_the_line();
	void rain_stands_as_high_as_it_falls();
	void a_trace_of_rain_still_shows();
	void the_line_keeps_the_rain_behind_it();
	void the_inks_can_be_read_in_both_schemes();
	void a_small_terminal_draws_nothing_outside_itself();
	void the_keys_step_the_readout_through_the_samples();
	void plus_and_home_zoom_and_come_back();
	void the_pointer_finds_the_moment_under_it();
	void it_says_what_the_painted_graph_says();
};

void test_text_graph::the_line_climbs_where_the_temperature_does() {
	text_probe graph;
	graph.set_composite(about_now([](int h, bbq_sample &s) { s.temperature = h; }));
	bbq_text_canvas canvas = graph.picture();

	const int early = line_row(canvas, 2);
	const int late = line_row(canvas, plot_cols - 3);
	QVERIFY(early >= 0 && late >= 0);
	QVERIFY2(early > late + plot_rows / 2,
	         qPrintable(QStringLiteral("row %1 then row %2").arg(early).arg(late)));

	/* And every column between has the line, a rising one having no gap. */
	for (int x = 2; x < plot_cols - 2; ++x) {
		QVERIFY2(line_row(canvas, x) >= 0, qPrintable(QString::number(x)));
	}
}

void test_text_graph::a_gap_in_the_data_is_a_gap_in_the_line() {
	text_probe graph;
	graph.set_interpolation(bbq_interpolation::linear);
	graph.set_smoothing(0);
	graph.set_composite(about_now([](int, bbq_sample &s) { s.temperature = 10.0; },
	                              [](int h) { return h >= 6 && h <= 12; }));
	bbq_text_canvas canvas = graph.picture();

	/* Now is three hours in, of twenty-four. */
	const int nine = (3 + 9) * plot_cols / 24;
	QCOMPARE(line_row(canvas, nine), -1);
	QVERIFY(line_row(canvas, (3 + 2) * plot_cols / 24) >= 0);
	QVERIFY(line_row(canvas, (3 + 17) * plot_cols / 24) >= 0);
}

void test_text_graph::rain_stands_as_high_as_it_falls() {
	const auto stack = [](double rate) {
		text_probe graph;
		graph.set_composite(about_now([rate](int, bbq_sample &s) { s.precip_rate = rate; }));
		bbq_text_canvas canvas = graph.picture();
		int tall = 0;
		for (int y = 0; y < plot_rows; ++y) {
			tall += is_block(canvas.at(plot_left + 40, plot_top + y).glyph) ? 1 : 0;
		}
		return tall;
	};

	/* Full scale is ten, and past it the bar clamps rather than rescales. */
	QCOMPARE(stack(5.0), plot_rows / 2);
	QCOMPARE(stack(10.0), plot_rows);
	QCOMPARE(stack(30.0), plot_rows);
	QCOMPARE(stack(0.0), 0);
}

void test_text_graph::a_trace_of_rain_still_shows() {
	text_probe graph;
	graph.set_composite(about_now([](int, bbq_sample &s) { s.precip_rate = 0.01; }));
	bbq_text_canvas canvas = graph.picture();
	QCOMPARE(canvas.at(plot_left + 40, plot_top + plot_rows - 1).glyph,
	         QStringLiteral("▁"));
}

void test_text_graph::the_line_keeps_the_rain_behind_it() {
	text_probe graph;
	graph.set_composite(about_now([](int, bbq_sample &s) {
		s.temperature = 10.0;
		s.precip_rate = 10.0;
	}));
	bbq_text_canvas canvas = graph.picture();
	const int y = line_row(canvas, 40);
	QVERIFY(y >= 0);
	QVERIFY2(canvas.at(plot_left + 40, plot_top + y).ground.isValid(),
	         "the line cut a hole in the rain the shape of itself");
}

void test_text_graph::the_inks_can_be_read_in_both_schemes() {
	for (bbq_theme theme : {bbq_theme::light, bbq_theme::dark}) {
		text_probe graph;
		graph.set_theme(theme);
		graph.set_composite(about_now([](int, bbq_sample &s) {
			s.temperature = 10.0;
			s.precip_chance = 90.0;
		}));
		const QColor ground = graph.palette_colours().background;
		const bbq_text_canvas canvas = graph.picture();
		int checked = 0;
		for (const bbq_text_cell &at : canvas.cells) {
			if (!is_braille(at.glyph)) {
				continue;
			}
			++checked;
			const double ratio = bbq_contrast_ratio(at.ink, ground);
			QVERIFY2(ratio >= 4.5, qPrintable(QStringLiteral("%1 at %2:1")
			                                          .arg(at.ink.name())
			                                          .arg(ratio)));
		}
		QVERIFY(checked > plot_cols);
	}
}

void test_text_graph::a_small_terminal_draws_nothing_outside_itself() {
	text_probe graph;
	graph.set_composite(about_now([](int h, bbq_sample &s) {
		s.temperature = h;
		s.precip_rate = 1.0;
	}));
	for (int wide : {0, 1, 5, 14, 20, 39, 40, 59, 60, 300}) {
		for (int tall : {0, 1, 4, 7, 8, 24, 100}) {
			const bbq_text_canvas canvas = graph.draw(wide, tall, cell);
			QCOMPARE(canvas.cells.size(), size_t(wide) * size_t(tall));
			for (int y = 0; y < tall; ++y) {
				QCOMPARE(canvas.row(y).size(), wide);
			}
		}
	}
}

void test_text_graph::the_keys_step_the_readout_through_the_samples() {
	text_probe graph;
	graph.resize(cols * cell.width(), rows * cell.height());
	graph.set_composite(about_now([](int h, bbq_sample &s) { s.temperature = h; }));
	graph.picture();

	/*
	 * Right from now reads the next hour, and right again the one after:
	 * each press is one sample on, none skipped and none said twice.
	 */
	QStringList said;
	for (int press = 0; press < 6; ++press) {
		graph.press(Qt::Key_Right);
		said << graph.picture().row(0).trimmed();
	}
	for (int i = 1; i < said.size(); ++i) {
		const QRegularExpression degrees(QStringLiteral("(-?\\d+\\.\\d) C"));
		const double before = degrees.match(said.at(i - 1)).captured(1).toDouble();
		const double after = degrees.match(said.at(i)).captured(1).toDouble();
		QVERIFY2(after == before + 1.0, qPrintable(said.join(QStringLiteral(" | "))));
	}

	graph.press(Qt::Key_Escape);
	QCOMPARE(graph.cursor_column(), -1);
}

void test_text_graph::plus_and_home_zoom_and_come_back() {
	text_probe graph;
	graph.resize(cols * cell.width(), rows * cell.height());
	graph.set_composite(about_now([](int h, bbq_sample &s) { s.temperature = h; }));
	graph.picture();

	const qint64 span = graph.view_span_s();
	const qint64 middle = graph.view_from_utc() + span / 2;
	graph.press(Qt::Key_Plus, QStringLiteral("+"));
	QVERIFY(graph.view_span_s() < span);
	QVERIFY(qAbs(graph.view_from_utc() + graph.view_span_s() / 2 - middle) < 120);
	graph.press(Qt::Key_Minus, QStringLiteral("-"));
	QVERIFY(qAbs(graph.view_span_s() - span) < 5);
	QVERIFY(!graph.is_following_now());
	graph.press(Qt::Key_Home);
	QVERIFY(graph.is_following_now());
	QCOMPARE(graph.view_span_s(), span);
}

void test_text_graph::the_pointer_finds_the_moment_under_it() {
	text_probe graph;
	graph.resize(cols * cell.width(), rows * cell.height());
	graph.set_composite(about_now([](int h, bbq_sample &s) { s.temperature = h; }));
	graph.picture();
	QCOMPARE(graph.plot_rect(), QRect(plot_left * 8, plot_top * 16, plot_cols * 8,
	                                  plot_rows * 16));

	const QPointF at((plot_left + 30) * 8 + 4, 100);
	QMouseEvent move(QEvent::MouseMove, at, at, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
	graph.mouseMoveEvent(&move);
	bbq_text_canvas canvas = graph.picture();

	/* The readout's rule stands on a sample, within an hour of the cell. */
	int rule = -1;
	for (int x = 0; x < plot_cols; ++x) {
		const bbq_text_cell &foot = canvas.at(plot_left + x, plot_top + plot_rows - 1);
		if (foot.glyph == QStringLiteral("│") && qAbs(x - 30) < qAbs(rule - 30)) {
			rule = x;
		}
	}
	QVERIFY2(qAbs(rule - 30) <= 2, qPrintable(QString::number(rule)));
}

void test_text_graph::it_says_what_the_painted_graph_says() {
	const bbq_composite composite = about_now([](int h, bbq_sample &s) {
		s.temperature = h;
		s.precip_chance = 20.0;
	});
	text_probe in_text;
	in_text.set_composite(composite);
	in_text.picture();

	bbq_forecast_graph painted;
	painted.resize(cols * cell.width(), rows * cell.height());
	painted.set_composite(composite);
	painted.grab();

	QVERIFY(painted.accessibleDescription().startsWith(QStringLiteral("Now: ")));
	QCOMPARE(in_text.accessibleDescription(), painted.accessibleDescription());
}

int main(int argc, char *argv[]) {
	qputenv("QT_QPA_PLATFORM", "offscreen");
	QApplication app(argc, argv);
	test_text_graph suite;
	return QTest::qExec(&suite, argc, argv);
}

#include "test_text_graph.moc"
