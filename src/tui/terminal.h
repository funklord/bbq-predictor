#ifndef BBQ_TUI_TERMINAL_H
#define BBQ_TUI_TERMINAL_H

#include <QImage>
#include <QPixmap>

#include "graph/text_graph.h"

class QApplication;
class QWidget;

/*
 * The applet in a terminal (project.md sec 4.4): the same window, its
 * widgets put on the character grid by qtty, and the graph either as the
 * painted picture, where the terminal can show one, or in characters.
 *
 * The only files that know qtty are these two. A build without it has
 * neither, and --tui says so.
 */

/* How the graph is drawn: what the terminal can do, or as told. */
enum class bbq_tui_graph {
	automatic,
	pixels,
	text,
};

/* Reads the option's value; anything unrecognised means automatic. */
bbq_tui_graph bbq_tui_graph_resolve(const QString &name);

class bbq_terminal_graph : public bbq_text_graph {
	Q_OBJECT

public:
	explicit bbq_terminal_graph(bbq_tui_graph wanted, QWidget *parent = nullptr);

	/*
	 * The painted graph as a picture, for a terminal whose cell is this
	 * many pixels. Null for an empty widget.
	 */
	QImage picture(QSize terminal_cell);

	/*
	 * A theme chosen against the terminal's own takes its ground along,
	 * for the controls as well as the graph: its inks are made for that
	 * ground and would not be read on the terminal's. One that agrees
	 * with the terminal leaves the terminal's ground alone.
	 */
	void set_theme(bbq_theme theme) override;

signals:
	/*
	 * The terminal said whether it is dark or light, which is an answer
	 * to a question asked of it and arrives after the first picture.
	 */
	void terminal_scheme_changed();

protected:
	void paintEvent(QPaintEvent *event) override;

private:
	bool draws_pixels() const;
	bool follows_terminal() const;

	bbq_tui_graph m_wanted;
	Qt::ColorScheme m_said = Qt::ColorScheme::Unknown;

	/*
	 * The last picture sent, kept while the next is the same: qtty knows
	 * a picture by its pixmap's key and uploads a new one again.
	 */
	QImage m_shown;
	QPixmap m_sent;
};

/* Whether there is a terminal to draw on and to hear keys from. */
bool bbq_tui_has_terminal();

/*
 * Before the QApplication, and after it and before any widget.
 *
 * The scheme starts as dark, the likelier of the two, until the terminal
 * answers; one that never does keeps it.
 */
void bbq_tui_prepare();
void bbq_tui_setup(QApplication &app);

/* One character of the grid the window is laid out on. */
QSize bbq_tui_cell();

/* Runs until the user quits. The window must not have been shown. */
int bbq_tui_exec(QApplication &app, QWidget &window);

#endif
