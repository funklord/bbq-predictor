#include "tui/terminal.h"

#include <QApplication>
#include <QPainter>

#include <qtty/application.h>
#include <qtty/grid.h>
#include <qtty/theme.h>

#include <unistd.h>

#include "ui/theme.h"

bbq_tui_graph bbq_tui_graph_resolve(const QString &name) {
	if (name == QStringLiteral("pixels")) {
		return bbq_tui_graph::pixels;
	}
	if (name == QStringLiteral("text")) {
		return bbq_tui_graph::text;
	}
	return bbq_tui_graph::automatic;
}

bbq_terminal_graph::bbq_terminal_graph(bbq_tui_graph wanted, QWidget *parent)
        : bbq_text_graph(parent), m_wanted(wanted) {
}

/*
 * Only where real pixels reach the screen. A terminal with no picture
 * protocol gets any picture as half blocks, two pixels to a cell, where
 * this graph's lines and labels are mush -- characters say far more in
 * the same cells.
 */
bool bbq_terminal_graph::draws_pixels() const {
	if (m_wanted != bbq_tui_graph::automatic) {
		return m_wanted == bbq_tui_graph::pixels;
	}
	const Qtty::Capabilities can = Qtty::capabilities();
	return can.graphics != Qtty::Capabilities::NoGraphics &&
	       can.graphics != Qtty::Capabilities::Halfblocks;
}

bool bbq_terminal_graph::follows_terminal() const {
	return bbq_theme_scheme(theme()) == bbq_theme_scheme(bbq_theme::automatic);
}

void bbq_terminal_graph::set_theme(bbq_theme theme) {
	bbq_text_graph::set_theme(theme);

	/*
	 * qtty finds the role behind a colour by matching it, and the theme
	 * it starts with names no colour for any role: a white fill is the
	 * light palette's Base, so it was taken for the terminal's ground and
	 * a light graph came out light on black. Naming the palette is how
	 * its README says to colour a surface.
	 */
	Qtty::set_theme(follows_terminal()
	                        ? Qtty::CellTheme::terminal_default()
	                        : Qtty::CellTheme::from_palette(QGuiApplication::palette()));
}

/*
 * AT THE SIZE OF THE WIDGET, in the pixels of qtty's grid, and not at
 * the terminal's own resolution. qtty takes every picture to be in its
 * grid's pixels and scales it to the terminal's before sending, so one
 * made at the terminal's was scaled twice: with a cell of 9 by 18
 * against the grid's 10 by 19 it stopped a tenth short of its cells.
 * Exact where the two agree and smoothed where they do not; a sharper
 * one waits on qtty (sec 4.4.2).
 */
QImage bbq_terminal_graph::picture() {
	if (width() <= 0 || height() <= 0) {
		return QImage();
	}
	QImage image(size(), QImage::Format_ARGB32_Premultiplied);
	image.fill(Qt::transparent);
	QPainter painter(&image);
	painter.setFont(font());
	paint_graph(painter, rect());
	return image;
}

void bbq_terminal_graph::paintEvent(QPaintEvent *event) {
	Q_UNUSED(event);

	/*
	 * Queued, since it repaints the whole window and this is a paint.
	 */
	const Qt::ColorScheme said = Qtty::color_scheme();
	if (said != Qt::ColorScheme::Unknown && said != m_said) {
		m_said = said;
		bbq_theme_set_terminal_scheme(said);
		QMetaObject::invokeMethod(this, &bbq_terminal_graph::terminal_scheme_changed,
		                          Qt::QueuedConnection);
	}

	if (!draws_pixels()) {
		paint_characters(bbq_tui_cell(), follows_terminal()
		                                         ? QColor()
		                                         : palette_colours().background);
		return;
	}

	const QImage now = picture();
	if (now.isNull()) {
		return;
	}
	if (now != m_shown) {
		m_shown = now;
		m_sent = QPixmap::fromImage(now);
	}
	QPainter painter(this);
	painter.drawPixmap(rect(), m_sent);
}

bool bbq_tui_has_terminal() {
	return isatty(STDIN_FILENO) != 0 && isatty(STDOUT_FILENO) != 0;
}

void bbq_tui_prepare() {
	Qtty::prepare_environment();
}

void bbq_tui_setup(QApplication &app) {
	Qtty::setup(app);
	bbq_theme_set_terminal_scheme(Qt::ColorScheme::Dark);
}

QSize bbq_tui_cell() {
	return QSize(Qtty::GridMetrics::cw(), Qtty::GridMetrics::ch());
}

int bbq_tui_exec(QApplication &app, QWidget &window) {
	return Qtty::exec(app, window);
}
