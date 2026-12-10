#ifndef BBQ_GRAPH_TEXT_GRAPH_H
#define BBQ_GRAPH_TEXT_GRAPH_H

#include <QColor>
#include <QString>

#include <vector>

#include "graph/forecast_graph.h"

/*
 * One character cell. An invalid colour means "leave the terminal's",
 * which is not the same as any colour that could be named here.
 */
struct bbq_text_cell {
	QString glyph = QStringLiteral(" ");
	QColor ink;
	QColor ground;
	bool bold = false;
};

struct bbq_text_canvas {
	int cols = 0;
	int rows = 0;
	std::vector<bbq_text_cell> cells;

	bbq_text_canvas() = default;
	bbq_text_canvas(int wide, int tall)
	        : cols(wide), rows(tall), cells(size_t(wide) * size_t(tall)) {}

	/* Outside is a cell nobody sees, so a caller need not clip. */
	bbq_text_cell &at(int x, int y);
	void write(int x, int y, const QString &text, const QColor &ink, bool bold = false);

	/* One row as text, which is what a test and a person read. */
	QString row(int y) const;
};

/*
 * The graph in characters (project.md sec 4.4), for a terminal that
 * cannot show a picture.
 *
 * THE SAME GRAPH, NOT A SECOND ONE. The data goes through
 * bbq_graph_columns(), the pipeline the painted graph draws from, and
 * the view, the wheel, the drag, the keys and the parked readout are the
 * base class's. What differs is the last step: braille dots, two across
 * and four down in a cell, for the lines, and eighth blocks for the
 * rain.
 *
 * Knows nothing of any terminal library: it paints ordinary text with a
 * QPainter, a character to a cell, and is told how big a cell is.
 */
class bbq_text_graph : public bbq_forecast_graph {
	Q_OBJECT

public:
	explicit bbq_text_graph(QWidget *parent = nullptr);

	/* The graph as `cols` by `rows` characters, as the paint draws it. */
	bbq_text_canvas draw(int cols, int rows, QSize cell);

protected:
	/*
	 * Paint as characters of this size, over whatever the widget is on,
	 * or over `ground` where that is a colour.
	 */
	void paint_characters(QSize cell, const QColor &ground = QColor());
};

#endif
