#include <QApplication>
#include <QDateTime>
#include <QTest>
#include <QTimeZone>

#include <qtty/application.h>
#include <qtty/cell.h>
#include <qtty/grid.h>

#include "tui/terminal.h"
#include "ui/theme.h"

namespace {

bbq_composite mild_day() {
	const qint64 hour = QDateTime::currentSecsSinceEpoch() / 3600 * 3600;
	std::vector<bbq_sample> samples;
	for (int h = -24; h < 48; ++h) {
		bbq_sample sample;
		sample.start_utc = hour + h * 3600;
		sample.duration_s = 3600;
		sample.temperature = 10.0 + h % 7;
		samples.push_back(sample);
	}
	bbq_series series(bbq_band::hourly, QStringLiteral("test"));
	series.set_samples(std::move(samples));
	series.set_zone(QTimeZone::utc());
	bbq_composite composite;
	composite.set_series(std::move(series));
	return composite;
}

/* The graph on a grid of this many cells, and the pictures it placed. */
Qtty::CellBuffer drawn(bbq_terminal_graph &graph, QVector<Qtty::CellImage> *pictures) {
	const QSize cells(80, 24);
	graph.set_composite(mild_day());
	/* Held, or a second passing between two drawings moves a dot. */
	graph.set_view(QDateTime::currentSecsSinceEpoch() - 3 * 3600, 24 * 3600);
	graph.setAttribute(Qt::WA_DontShowOnScreen);
	graph.resize(Qtty::GridMetrics::cells(cells.width(), cells.height()));
	graph.show();
	Qtty::CellBuffer buffer(cells.width(), cells.height());
	Qtty::render_once(graph, buffer, pictures);
	return buffer;
}

} // namespace

class test_terminal : public QObject {
	Q_OBJECT

private slots:
	void characters_reach_the_cells_they_were_drawn_for();
	void a_picture_is_placed_over_the_whole_graph();
	void the_same_picture_is_sent_once();
	void the_picture_is_in_the_grids_own_pixels();
	void a_chosen_theme_brings_its_own_ground();
	void no_pictures_where_none_can_be_shown();
};

void test_terminal::characters_reach_the_cells_they_were_drawn_for() {
	bbq_terminal_graph graph(bbq_tui_graph::text);
	QVector<Qtty::CellImage> pictures;
	const Qtty::CellBuffer buffer = drawn(graph, &pictures);
	QVERIFY(pictures.isEmpty());

	bbq_text_canvas wanted = graph.draw(80, 24, bbq_tui_cell());
	const QStringList got = buffer.to_text().split(QLatin1Char('\n'));
	for (int y = 0; y < 24; ++y) {
		QString row = wanted.row(y);
		while (row.endsWith(QLatin1Char(' '))) {
			row.chop(1);
		}
		QString seen = got.value(y);
		while (seen.endsWith(QLatin1Char(' '))) {
			seen.chop(1);
		}
		QCOMPARE(seen, row);
	}
}

void test_terminal::a_picture_is_placed_over_the_whole_graph() {
	bbq_terminal_graph graph(bbq_tui_graph::pixels);
	QVector<Qtty::CellImage> pictures;
	drawn(graph, &pictures);
	QCOMPARE(pictures.size(), 1);
	QCOMPARE(pictures.first().cell_rect, QRect(0, 0, 80, 24));

	/* And it is of something: a blank one was placed as readily. */
	const QImage image = pictures.first().pixmap.toImage();
	const QColor curve = graph.palette_colours().temperature;
	int found = 0;
	for (int y = 0; y < image.height(); ++y) {
		for (int x = 0; x < image.width(); ++x) {
			found += image.pixelColor(x, y) == curve ? 1 : 0;
		}
	}
	QVERIFY2(found > 100, qPrintable(QString::number(found)));
}

void test_terminal::the_same_picture_is_sent_once() {
	bbq_terminal_graph graph(bbq_tui_graph::pixels);
	QVector<Qtty::CellImage> first;
	QVector<Qtty::CellImage> second;
	QVector<Qtty::CellImage> moved;
	drawn(graph, nullptr);
	Qtty::CellBuffer buffer(80, 24);
	/*
	 * Both within one second of the clock: the line at now moves with it
	 * and is another picture. One run in 150 had a second pass between.
	 */
	qint64 began = 0;
	int tries = 0;
	do {
		QVERIFY2(++tries <= 20, "no two drawings fitted in one second");
		first.clear();
		second.clear();
		began = QDateTime::currentSecsSinceEpoch();
		Qtty::render_once(graph, buffer, &first);
		Qtty::render_once(graph, buffer, &second);
	} while (QDateTime::currentSecsSinceEpoch() != began);
	QCOMPARE(first.size(), 1);
	graph.set_cursor_column(200);
	Qtty::render_once(graph, buffer, &moved);
	QCOMPARE(second.size(), 1);
	QCOMPARE(moved.size(), 1);
	QCOMPARE(second.first().identity(), first.first().identity());
	QVERIFY(moved.first().identity() != first.first().identity());
}

/*
 * qtty scales what it is given from its grid's pixels to the terminal's,
 * so a picture of any other size would not fill the cells it is for.
 */
void test_terminal::the_picture_is_in_the_grids_own_pixels() {
	bbq_terminal_graph graph(bbq_tui_graph::pixels);
	QVector<Qtty::CellImage> pictures;
	drawn(graph, &pictures);
	QCOMPARE(pictures.first().pixmap.size(), Qtty::GridMetrics::cells(80, 24));
}

void test_terminal::a_chosen_theme_brings_its_own_ground() {
	const auto grounded = [](bbq_theme theme) {
		bbq_theme_apply(theme);
		bbq_terminal_graph graph(bbq_tui_graph::text);
		graph.set_theme(theme);
		Qtty::CellBuffer buffer = drawn(graph, nullptr);
		/* A cell with nothing in it, above the plot's far corner. */
		const Qtty::Color bg = buffer.at(79, 0).bg;
		return bg.kind() != Qtty::Color::Default;
	};
	bbq_theme_set_terminal_scheme(Qt::ColorScheme::Dark);
	QVERIFY(!grounded(bbq_theme::automatic));
	QVERIFY(!grounded(bbq_theme::dark));
	QVERIFY(grounded(bbq_theme::light));
}

void test_terminal::no_pictures_where_none_can_be_shown() {
	/* No terminal is being driven, which can show none. */
	bbq_terminal_graph graph(bbq_tui_graph_resolve(QString()));
	QVector<Qtty::CellImage> pictures;
	drawn(graph, &pictures);
	QVERIFY(pictures.isEmpty());
}

int main(int argc, char *argv[]) {
	bbq_tui_prepare();
	QApplication app(argc, argv);
	bbq_tui_setup(app);
	test_terminal suite;
	return QTest::qExec(&suite, argc, argv);
}

#include "test_terminal.moc"
