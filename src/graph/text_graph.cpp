#include "graph/text_graph.h"

#include <QDateTime>
#include <QPainter>

#include <algorithm>
#include <cmath>

#include "graph/ticks.h"
#include "model/units.h"

bbq_text_cell &bbq_text_canvas::at(int x, int y) {
	static bbq_text_cell outside;
	if (x < 0 || y < 0 || x >= cols || y >= rows) {
		outside = bbq_text_cell();
		return outside;
	}
	return cells[size_t(y) * size_t(cols) + size_t(x)];
}

void bbq_text_canvas::write(int x, int y, const QString &text, const QColor &ink,
                            bool bold) {
	for (int i = 0; i < text.size(); ++i) {
		bbq_text_cell &cell = at(x + i, y);
		cell.glyph = text.mid(i, 1);
		cell.ink = ink;
		cell.bold = bold;
	}
}

QString bbq_text_canvas::row(int y) const {
	QString text;
	for (int x = 0; x < cols; ++x) {
		text += cells[size_t(y) * size_t(cols) + size_t(x)].glyph;
	}
	return text;
}

namespace {

/* Dots to a braille cell. */
const int dots_wide = 2;
const int dots_tall = 4;

/*
 * A line in braille over the plot: which dots are set, cell by cell.
 *
 * Each line has its own, because a cell holds one colour of ink. Where
 * two lines share a cell the caller decides whose it is.
 */
class dot_line {
public:
	dot_line(int cols, int rows)
	        : m_cols(cols), m_rows(rows), m_bits(size_t(cols) * size_t(rows), 0) {}

	void set(int x, int y) {
		if (x < 0 || y < 0 || x >= m_cols * dots_wide || y >= m_rows * dots_tall) {
			return;
		}
		/* Unicode numbers the dots down each side, and the last row after. */
		static const uchar bit[dots_tall][dots_wide] = {
			{0x01, 0x08}, {0x02, 0x10}, {0x04, 0x20}, {0x40, 0x80},
		};
		m_bits[size_t(y / dots_tall) * size_t(m_cols) + size_t(x / dots_wide)] |=
		        bit[y % dots_tall][x % dots_wide];
	}

	/*
	 * A value per dot column, joined: a step between neighbours is drawn
	 * as a vertical run, half in each column, so a steep limb is a line
	 * and not two dots with a gap. A column with no value breaks it (sec
	 * 3.6).
	 */
	void draw(const std::vector<double> &heights) {
		for (size_t x = 0; x < heights.size(); ++x) {
			if (std::isnan(heights[x])) {
				continue;
			}
			const int here = dot_row(heights[x]);
			set(int(x), here);
			if (x == 0 || std::isnan(heights[x - 1])) {
				continue;
			}
			const int before = dot_row(heights[x - 1]);
			const int middle = (here + before) / 2;
			for (int y = std::min(before, middle); y <= std::max(before, middle); ++y) {
				set(int(x) - 1, y);
			}
			for (int y = std::min(here, middle); y <= std::max(here, middle); ++y) {
				set(int(x), y);
			}
		}
	}

	uchar cell(int x, int y) const {
		return m_bits[size_t(y) * size_t(m_cols) + size_t(x)];
	}

private:
	/* From a share of the height, 0 at the foot. */
	int dot_row(double share) const {
		const int last = m_rows * dots_tall - 1;
		return std::clamp(int(std::lround((1.0 - share) * last)), 0, last);
	}

	int m_cols;
	int m_rows;
	std::vector<uchar> m_bits;
};

QDateTime clock_of(qint64 when, const QTimeZone &zone) {
	return zone.isValid() ? QDateTime::fromSecsSinceEpoch(when, zone)
	                      : QDateTime::fromSecsSinceEpoch(when);
}

/*
 * Write it where it fits: whole, inside the limits, and with a blank
 * cell either side of whatever is already there. Says whether it did.
 */
bool write_clear(bbq_text_canvas &canvas, int x, int y, int from, int to,
                 const QString &text, const QColor &ink, bool bold = false) {
	if (x < from || x + text.size() > to) {
		return false;
	}
	for (int i = -1; i <= text.size(); ++i) {
		if (x + i >= from && x + i < to &&
		    canvas.at(x + i, y).glyph != QStringLiteral(" ")) {
			return false;
		}
	}
	canvas.write(x, y, text, ink, bold);
	return true;
}

} // namespace

bbq_text_graph::bbq_text_graph(QWidget *parent) : bbq_forecast_graph(parent) {
}

bbq_text_canvas bbq_text_graph::draw(int cols, int rows, QSize cell) {
	bbq_text_canvas canvas(std::max(0, cols), std::max(0, rows));
	/*
	 * Lifted until they read as text does. The palette's floor is for
	 * lines two pixels thick; a braille dot is thinner than that, and a
	 * terminal of 256 colours takes the nearest it has, which turned the
	 * temperature's red into one at 2.4:1. The grid is furniture and stays
	 * fainter, but a rule one thin glyph wide at its painted colour was
	 * not there at all.
	 */
	bbq_graph_palette colours = palette_colours();
	for (QColor *ink : {&colours.axis_text, &colours.temperature, &colours.rain,
	                    &colours.chance, &colours.now_marker, &colours.corrected,
	                    &colours.wind}) {
		*ink = bbq_ensure_contrast(*ink, colours.background, 4.5);
	}
	colours.grid = bbq_ensure_contrast(colours.grid, colours.background, 2.2);

	/*
	 * Gutters as the desktop has them, narrower where the terminal is,
	 * and none of the right one where even that would starve the plot.
	 */
	const int left = cols >= 40 ? 6 : 4;
	const int right = cols >= 60 ? 9 : 0;

	/*
	 * Above the plot the days or the readout; below it the grilling
	 * windows, the bands and the hours.
	 */
	const int above = 1;
	const int below = 3;
	const int wide = cols - left - right;
	const int tall = rows - above - below;

	if (wide < 10 || tall < 3 || cell.width() <= 0 || cell.height() <= 0) {
		set_drawn(QRect(), {}, -1);
		return canvas;
	}

	/*
	 * The plot in this widget's pixels, which is what the base class
	 * turns a pointer and a key press into a moment by.
	 */
	const QRect plot(left * cell.width(), above * cell.height(),
	                 wide * cell.width(), tall * cell.height());

	if (composite().is_empty()) {
		set_drawn(plot, {}, -1);
		const QString nothing = tr("No forecast data yet.");
		canvas.write((cols - int(nothing.size())) / 2, rows / 2, nothing,
		             colours.axis_text);
		return canvas;
	}

	const QTimeZone zone = composite().zone();
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	const qint64 from = view_from_utc();
	const qint64 to = from + view_span_s();
	const int dots = wide * dots_wide;
	const double per_dot = double(to - from) / dots;

	const std::vector<bbq_graph_column> columns = bbq_graph_columns(
	        composite(), from, to, dots, interpolation(), smoothing(), true);

	/* A moment's cell, from the plot's left; may be off either end. */
	const auto cell_of = [&](qint64 when) {
		return int(std::floor(double(when - from) / per_dot / dots_wide));
	};
	const double nothing = std::nan("");

	/*
	 * The corrected overlay, a value a dot column, joined straight
	 * between its samples and broken where they are further apart than
	 * the graph would join (the corrected band is hourly).
	 */
	std::vector<double> mended(size_t(dots), nothing);
	const std::vector<bbq_sample> &fixed = corrected().samples();
	for (size_t i = 0; i + 1 < fixed.size(); ++i) {
		const bbq_sample &a = fixed[i];
		const bbq_sample &b = fixed[i + 1];
		const qint64 apart = b.start_utc - a.start_utc;
		if (!a.temperature || !b.temperature || apart <= 0 || apart > 3 * 3600) {
			continue;
		}
		const int first = std::max(0, int(std::ceil((a.start_utc - from) / per_dot)));
		const int last = std::min(dots - 1,
		                          int(std::floor((b.start_utc - from) / per_dot)));
		for (int x = first; x <= last; ++x) {
			const double share = (from + x * per_dot - a.start_utc) / double(apart);
			mended[size_t(x)] = *a.temperature + share * (*b.temperature - *a.temperature);
		}
	}

	/* The axes, as the painted graph settles them. */
	double low = 0.0;
	double high = 1.0;
	bool any = false;
	double wind_high = 1.0;
	double rain_peak = 0.0;
	const auto reach = [&](double value) {
		low = any ? std::min(low, value) : value;
		high = any ? std::max(high, value) : value;
		any = true;
	};
	for (size_t x = 0; x < columns.size(); ++x) {
		if (columns[x].has_temperature) {
			reach(columns[x].temperature);
		}
		if (!std::isnan(mended[x])) {
			reach(mended[x]);
		}
		if (columns[x].has_wind) {
			wind_high = std::max(wind_high, columns[x].wind);
		}
		if (columns[x].has_rain) {
			rain_peak = std::max(rain_peak, columns[x].rain);
		}
	}
	settle_scale(low, high);

	/* --- the lines ---------------------------------------------------- */
	std::vector<double> temperature(size_t(dots), nothing);
	std::vector<double> chance(size_t(dots), nothing);
	std::vector<double> wind(size_t(dots), nothing);
	for (size_t x = 0; x < columns.size(); ++x) {
		if (columns[x].has_temperature) {
			temperature[x] = (columns[x].temperature - low) / (high - low);
		}
		if (!std::isnan(mended[x])) {
			mended[x] = (mended[x] - low) / (high - low);
		}
		if (columns[x].has_chance) {
			chance[x] = columns[x].chance / 100.0;
		}
		if (columns[x].has_wind && show_wind()) {
			wind[x] = columns[x].wind / wind_high;
		}
	}

	/* The one that matters most first: it has the cell where two meet. */
	struct drawn_line {
		dot_line dots;
		QColor ink;
		bool bold;
	};
	std::vector<drawn_line> lines;
	const auto add_line = [&](const std::vector<double> &heights, const QColor &ink,
	                          bool bold) {
		lines.push_back({dot_line(wide, tall), ink, bold});
		lines.back().dots.draw(heights);
	};
	add_line(temperature, colours.temperature, true);
	add_line(mended, colours.corrected, false);
	add_line(chance, colours.chance, false);
	add_line(wind, colours.wind, false);

	/* --- what stands behind them -------------------------------------- */
	const std::vector<qint64> midnights = bbq_day_boundaries(from, to, zone);
	const int day_cells = midnights.size() > 1
	                              ? cell_of(midnights[1]) - cell_of(midnights[0])
	                              : wide;
	const bool name_days = day_cells >= 8;
	const int now_cell = now >= from && now < to ? cell_of(now) : -1;

	const auto upright = [&](int x, const QColor &ink) {
		for (int y = 0; y < tall; ++y) {
			bbq_text_cell &at = canvas.at(left + x, above + y);
			at.glyph = QStringLiteral("│");
			at.ink = ink;
		}
	};
	if (name_days) {
		for (qint64 midnight : midnights) {
			upright(cell_of(midnight), colours.grid);
		}
	}

	/*
	 * Rain as bars from the foot, the wetter of a cell's two columns, in
	 * eighths of a cell: a shower of a tenth of a millimetre still shows
	 * as the thinnest one.
	 */
	static const QString blocks =
	        QStringLiteral("▁▂▃▄▅▆▇█");
	std::vector<int> rain_eighths(size_t(wide), 0);
	for (int x = 0; x < wide; ++x) {
		double rate = 0.0;
		for (int d = 0; d < dots_wide; ++d) {
			const bbq_graph_column &c = columns[size_t(x * dots_wide + d)];
			rate = c.has_rain ? std::max(rate, c.rain) : rate;
		}
		if (rate <= 0.0) {
			continue;
		}
		const double share = std::min(1.0, rate / bbq_rain_full_scale_mm_h);
		rain_eighths[size_t(x)] = std::max(1, int(std::lround(share * tall * 8)));
		for (int y = 0; y < tall; ++y) {
			const int filled = std::min(8, rain_eighths[size_t(x)] - (tall - 1 - y) * 8);
			if (filled <= 0) {
				continue;
			}
			bbq_text_cell &at = canvas.at(left + x, above + y);
			at.glyph = blocks.mid(filled - 1, 1);
			at.ink = colours.rain;
		}
	}

	/* Now over the rain, since it is what the eye looks for first. */
	if (now_cell >= 0) {
		upright(now_cell, colours.now_marker);
	}

	/* --- the parked readout ------------------------------------------- */
	const auto nearest_knot = [&](int at) {
		for (int step = 0; step < dots; ++step) {
			for (int x : {at - step, at + step}) {
				if (x >= 0 && x < dots && columns[size_t(x)].has_knot) {
					return x;
				}
			}
		}
		return -1;
	};

	int readout = -1;
	if (cursor_column() >= 0 && cursor_column() < plot.width()) {
		readout = nearest_knot(cursor_column() * dots_wide / cell.width());
		if (readout >= 0) {
			upright(readout / dots_wide, colours.axis_text);
		}
	}

	for (int y = 0; y < tall; ++y) {
		for (int x = 0; x < wide; ++x) {
			for (const drawn_line &line : lines) {
				const uchar bits = line.dots.cell(x, y);
				if (bits == 0) {
					continue;
				}
				bbq_text_cell &at = canvas.at(left + x, above + y);
				/*
				 * A line across a bar keeps the bar behind it where the
				 * bar fills most of the cell, so a wet afternoon does
				 * not have a hole in it the shape of its temperature.
				 */
				if (rain_eighths[size_t(x)] - (tall - 1 - y) * 8 >= 4) {
					at.ground = colours.rain;
				}
				at.glyph = QString(QChar(0x2800 + bits));
				at.ink = line.ink;
				at.bold = line.bold;
				break;
			}
		}
	}

	/* --- above: the readout, or the days ------------------------------ */
	if (readout >= 0) {
		QStringList parts = columns[size_t(readout)].reading;
		QString text = parts.join(QStringLiteral("  "));
		while (parts.size() > 2 && text.size() > cols) {
			parts.removeLast();
			text = parts.join(QStringLiteral("  "));
		}
		const int x = std::clamp(left + readout / dots_wide - int(text.size()) / 2, 0,
		                         std::max(0, cols - int(text.size())));
		canvas.write(x, 0, text, colours.axis_text, true);
	} else if (name_days) {
		for (qint64 midnight : midnights) {
			write_clear(canvas, left + cell_of(midnight), 0, left, left + wide,
			            clock_of(midnight, zone).toString(QStringLiteral("ddd d")),
			            colours.axis_text, true);
		}
	}

	/* --- below: grilling windows, bands, hours ------------------------- */
	const int grill_row = above + tall;
	const int band_row = grill_row + 1;
	const int hour_row = grill_row + 2;

	if (show_windows()) {
		for (const bbq_window &window : grill_windows()) {
			const int first = std::max(0, cell_of(window.start_utc));
			const int last = std::min(wide - 1, cell_of(window.end_utc - 1));
			for (int x = first; x <= last; ++x) {
				bbq_text_cell &at = canvas.at(left + x, grill_row);
				at.glyph = QStringLiteral("━");
				at.ink = QColor(colours.grill_window.rgb());
			}
			const QString name = tr(" grill ");
			if (last - first + 1 >= name.size() + 2) {
				canvas.write(left + (first + last + 1 - int(name.size())) / 2, grill_row,
				             name, QColor(colours.grill_window.rgb()), true);
			}
		}
	}

	for (int x = 0; x < wide; ++x) {
		const bbq_graph_column &c = columns[size_t(x * dots_wide)];
		if (c.covered) {
			bbq_text_cell &at = canvas.at(left + x, band_row);
			at.glyph = QStringLiteral("▀");
			at.ink = bbq_band_colour(colours, c.band);
		}
	}

	const bbq_tick_choice ticks = bbq_ticks_for(to - from, std::max(1, wide / 8));
	for (qint64 t = ((from / ticks.step_s) + 1) * ticks.step_s; t < to; t += ticks.step_s) {
		const QString stamp = clock_of(t, zone).toString(ticks.format);
		write_clear(canvas, left + cell_of(t) - int(stamp.size()) / 2, hour_row, left,
		            left + wide, stamp, colours.axis_text);
	}

	/* --- the axes' ends ------------------------------------------------ */
	const auto degrees = [&](double value) {
		return bbq_format_temperature(value, 0) + (left >= 6 ? tr(" C") : QString());
	};
	const QString top = degrees(high);
	const QString foot = degrees(low);
	canvas.write(left - 1 - int(top.size()), above, top, colours.temperature);
	canvas.write(left - 1 - int(foot.size()), above + tall - 1, foot, colours.temperature);

	if (right > 0) {
		const int x = left + wide + 1;
		const bool clipped = rain_peak > bbq_rain_full_scale_mm_h;
		canvas.write(x, above,
		             QString::number(bbq_rain_full_scale_mm_h, 'f', 0) +
		                     (clipped ? QStringLiteral("+") : QString()) + tr(" mm/h"),
		             colours.rain);
		canvas.write(x, above + 1, tr("100%"), colours.chance);
		if (show_wind()) {
			canvas.write(x, above + 2,
			             QString::number(wind_high, 'f', 0) + tr(" km/h"), colours.wind);
		}
	}

	/* --- what the rest of the widget works from ------------------------ */
	std::vector<int> knots;
	for (int x = 0; x < dots; ++x) {
		if (columns[size_t(x)].has_knot) {
			/* The column's middle, so a key lands back on the same dot. */
			knots.push_back((2 * x + 1) * cell.width() / (2 * dots_wide));
		}
	}
	const int now_px = int(double(now - from) / (to - from) * plot.width());
	set_drawn(plot, std::move(knots), now_px);

	const int near_now = now_cell >= 0 ? nearest_knot(int((now - from) / per_dot)) : -1;
	describe(near_now >= 0 ? columns[size_t(near_now)].reading : QStringList(),
	         readout >= 0 ? columns[size_t(readout)].reading : QStringList());

	return canvas;
}

void bbq_text_graph::paint_characters(QSize cell, const QColor &ground) {
	if (cell.width() <= 0 || cell.height() <= 0) {
		return;
	}

	const bbq_text_canvas canvas =
	        draw(width() / cell.width(), height() / cell.height(), cell);

	QPainter painter(this);
	if (ground.isValid()) {
		painter.fillRect(rect(), ground);
	}
	QFont plain = font();
	QFont bold = plain;
	bold.setBold(true);

	for (int y = 0; y < canvas.rows; ++y) {
		for (int x = 0; x < canvas.cols; ++x) {
			const bbq_text_cell &at = canvas.cells[size_t(y) * size_t(canvas.cols) + size_t(x)];
			const QRect where(x * cell.width(), y * cell.height(), cell.width(), cell.height());
			if (at.ground.isValid()) {
				painter.fillRect(where, at.ground);
			}
			if (at.glyph == QStringLiteral(" ")) {
				continue;
			}
			painter.setFont(at.bold ? bold : plain);
			painter.setPen(at.ink.isValid() ? at.ink : palette().color(QPalette::Text));
			painter.drawText(where.left(), where.top() + painter.fontMetrics().ascent(),
			                 at.glyph);
		}
	}
}
