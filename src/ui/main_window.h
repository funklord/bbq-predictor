#ifndef BBQ_MAIN_WINDOW_H
#define BBQ_MAIN_WINDOW_H

#include <QList>
#include <QMargins>

#include "ui/locator.h"
#include "ui/theme.h"
#include <QWidget>

#include "graph/interpolate.h"
#include "ui/layout.h"
#include "ui/widget_picture.h"
#include "model/grill.h"
#include "store/history.h"

#include <QTimeZone>

#include <functional>
#include <optional>
#include <vector>

class QCheckBox;
class QPushButton;
class QComboBox;
class QLabel;
class QLineEdit;
class bbq_forecast_graph;
class bbq_wu_feed;

/*
 * The window half of the applet (project.md sec 0). The tray is the other
 * half and is bbq_tray_icon.
 *
 * Deliberately thin: the graph is the content, and everything around it
 * exists to say how old that content is. See m_freshness_label below -- sec
 * 2.4 makes that a requirement rather than a decoration.
 */
/*
 * Every grilling window, one per line, for the verdict's tooltip
 * (project.md sec 16.42).
 *
 * A free function so a test can reach it: the label it fills is set by
 * a private refresh that runs on a feed signal, and a string built
 * inline there is a string nothing can assert on -- which is how the
 * count in "+N more" and the list behind it could drift apart with
 * nothing noticing.
 */
QString bbq_grill_window_list(const std::vector<bbq_window> &windows,
                              const QTimeZone &zone);

/*
 * Give a drop-down its label as its accessible description (project.md
 * sec 16.133), for Android, where it is otherwise named by its value
 * alone. Qt names a combo box by its current text on every Unix and
 * carries the label as a labelled-by relation, which Orca reads and
 * Android's bridge does not: TalkBack heard "Akima" and never
 * "Interpolation". The bridge speaks the name, then the description, so
 * this makes it "Akima, Interpolation". A free function so a test can
 * reach it; only the Android build calls it, since Orca would hear the
 * label twice. The label's trailing colon is not said.
 */
void bbq_describe_by_label(QComboBox *box, const QString &label);

class bbq_main_window : public QWidget {
	Q_OBJECT

public:
	/*
	 * `graph` is the one to show, or none for the ordinary one: a
	 * terminal's draws the same data its own way (sec 4.4). The window
	 * takes it over either way.
	 */
	explicit bbq_main_window(QWidget *parent = nullptr,
	                         bbq_forecast_graph *graph = nullptr);

	/* Configure and start fetching. Empty station is a normal state. */
	/*
	 * Start fetching. Empty arguments mean "use what is configured",
	 * so the applet run with no arguments at all is the normal case
	 * rather than the broken one.
	 */
	void begin(const QString &station_id, const QString &geocode);
	void set_history_path(const QString &path) { m_history_path = path; }

	/*
	 * Instead of begin(): a fetch saved with --save-bands, shown as it
	 * was around the moment it was made for. Opens no store and asks the
	 * network for nothing, so a picture can be taken twice.
	 */
	void show_saved(const bbq_composite &saved, qint64 about_utc);

	/*
	 * Goes through the checkbox rather than straight to the graph, so
	 * the control cannot disagree with the picture. It did: --wind drew
	 * wind and left the box unticked.
	 */
	void set_show_wind(bool show);
	void apply_theme(bbq_theme theme);

	/*
	 * Ask the device again and change with it, where the theme is
	 * automatic and the answer is not the one on screen (sec 10.4.1).
	 */
	void follow_scheme();

protected:
	/*
	 * A phone being turned, and a foldable being opened, arrive here as
	 * the same event: a window that changed shape. Neither destroys the
	 * activity -- AndroidManifest.xml declares orientation, screenSize,
	 * screenLayout, smallestScreenSize and density in configChanges --
	 * so nothing else in this window would otherwise notice.
	 */
	void resizeEvent(class QResizeEvent *event) override;
	void keyPressEvent(class QKeyEvent *event) override;
	bool eventFilter(QObject *watched, QEvent *event) override;

	/* Keep the controls to a fraction of the window (sec 10.8). */
	void cap_control_height();

public:

	bbq_wu_feed *feed() const { return m_feed; }
	bbq_forecast_graph *graph() const { return m_graph; }

	/* What the window says above the graph, for the tray to echo. */
	QString verdict() const;

	/* What to say where no window is worth offering. */
	QString no_window_text(qint64 now_utc) const;

	/*
	 * Set the curve and keep the drop-down agreeing with it.
	 *
	 * Exists because the two came apart: a command-line override went
	 * straight to the graph, so every rendered comparison showed a
	 * control naming a method the graph was not using. A widget that
	 * misreports the state it controls is worse than no widget.
	 */
	void set_interpolation(bbq_interpolation method);

	/* Same contract: sets the graph AND the control that reports it. */
	void set_smoothing(int seconds);

	/* Re-shape for a device kind, controls and graph together (sec 10). */
	void set_layout(bbq_layout layout);

	/*
	 * Between the controls in their row and between its lines. A
	 * terminal has only whole cells to give (sec 4.4).
	 */
	void set_control_spacing(int across, int down);

public slots:
	/*
	 * Show and raise, or hide if already visible. What the tray icon calls
	 * when it is clicked.
	 */
	void toggle_visibility();

private:
	/*
	 * When the data was last successfully fetched, on the surface rather
	 * than in a tooltip.
	 *
	 * project.md sec 2.4: the key is scraped and WILL stop working, and
	 * the failure mode is not an error -- it is a graph that keeps drawing
	 * yesterday's curve while looking perfectly healthy. A stale graph
	 * that looks fresh is worse than no graph, because somebody plans an
	 * afternoon on it. So the age of the data is part of the display, and
	 * a silent fall back to cache is a defect.
	 */
	void refresh_status();
	void refresh_corrected();
	QString verification_note(const class bbq_composite &composite,
	                          qint64 when_utc, qint64 now_utc);

	QComboBox *m_method_box;
	QComboBox *m_smoothing_box;
	QComboBox *m_layout_box;
	QWidget *m_controls;

	/*
	 * The controls SCROLL rather than push the plot off the screen
	 * (sec 10.8). Their minimum height is nine finger-height rows,
	 * which on a tall narrow phone left the graph a fifth of the
	 * display -- the program's whole point, smallest thing on screen.
	 */
	class QScrollArea *m_control_scroll = nullptr;

	/*
	 * The root layout, kept so that its margins can follow the shape.
	 */
	class QVBoxLayout *m_root_layout = nullptr;
	QMargins m_base_margins;
	bbq_metrics m_metrics;

	/* The device kind last asked for, so a reshape can re-ask for it. */
	bbq_layout m_layout = bbq_layout::desktop;

	/*
	 * The shape actually built, which is not the same question as which
	 * device this is: a phone in landscape and an unfolded foldable are
	 * wide, and want the row rather than the stack.
	 */
	bool m_wide_controls = false;

	/* -1 is the style's own gap. */
	int m_spacing_across = -1;
	int m_spacing_down = -1;

	/* Which shape a window this wide should be wearing. */
	bool wants_wide_controls() const;

	void apply_margins();

	/*
	 * The controls in order, so the shape can be rebuilt rather than
	 * merely restyled. Re-flowing needs the widgets; keeping them here
	 * is what lets one row become two columns without constructing
	 * anything twice.
	 */
	QList<QWidget *> m_control_items;
	/*
	 * The station is CHOSEN from what has been discovered (sec 14.2),
	 * and still typeable, because a station id somebody knows should
	 * not require finding it on a map first.
	 */
	QComboBox *m_station_box;
	QCheckBox *m_pin_box = nullptr;
	QPushButton *m_find_button = nullptr;

	/*
	 * Pinning a station other than the watched one (sec 12.18.2): a
	 * checkable list of the known stations, applied on OK. Built apart
	 * from the button so a test can drive it without a modal loop.
	 */
	QPushButton *m_pins_button = nullptr;
	class QDialog *make_pin_dialog();
	QLabel *m_verdict;
	QLabel *m_freshness_label;

	/* Power saving is keeping the home-screen widget from updating (sec
	 * 17.11). Asked again whenever the app comes to the front. */
	QWidget *m_power_note = nullptr;
	bool m_held_back = false;

	/* The watched station has reported nothing for a day while the forecast
	 * arrived (sec 14.13). Judged as a round settles. */
	QWidget *m_silent_note = nullptr;
	QLabel *m_silent_text = nullptr;
	bool m_silent = false;
	bool m_none_near = false; /* the others near it were tried as well */
	void judge_station();
	void find_another_station();

	/* Asked after a failed fetch (sec 16.138); a seam for the tests. */
	std::function<bbq_network_block()> m_network_blocked = bbq_network_blocked;
	void show_power_note(bool held_back);

	/*
	 * The graph alone (sec 10.10). The way back is a button over the
	 * graph that a touch or the pointer brings up for a while.
	 */
	bool m_graph_only = false;
	bool m_trouble = false;
	QPushButton *m_controls_back = nullptr;
	class QTimer *m_controls_back_timer = nullptr;
	void set_graph_only(bool on);

	/* What makes a good grilling window, asked (sec 7.6). */
	class QDialog *make_grill_dialog();
	void show_what_is_wanted();
	void offer_controls();
	void place_controls_back();
	bbq_forecast_graph *m_graph;
	bbq_wu_feed *m_feed;
	/*
	 * The window's own suite reaches watch_station and the station
	 * list directly. Every defect this layer produced was in the
	 * WIRING rather than in a function -- a fix to the feed that the
	 * graph never saw, an error that outlived its station -- and the
	 * public surface here is begin(), which fetches. Same device
	 * bbq_wu_key_source and bbq_wu_feed already use (sec 14.10).
	 */
	friend class test_window;

	QString m_last_error;
	QString m_history_path;
	QCheckBox *m_wind_box = nullptr;

	/* Beside the steadiness slider: follow the built-in value again. */
	class QToolButton *m_steadiness_default = nullptr;

	/* Rebuilt whenever discovery finds something or a pin changes. */
	void refresh_station_list();
	bbq_locator *m_locator = nullptr;
	void watch_station(const QString &id);

	/*
	 * A place waiting for the stations near it (sec 14.2.2): one named in
	 * Find, or the device's own when nothing is watched yet. settle_place
	 * goes there once discovery has answered or failed.
	 */
	struct wanted_place {
		double latitude;
		double longitude;
		QString name; /* empty for the device's own position */
	};
	std::optional<wanted_place> m_place;
	void settle_place();

	/*
	 * The stations to try there, nearest first, and which is being tried.
	 * Discovery lists stations that went quiet long ago and nothing in its
	 * answer says which (sec 14.1), so one is known by its giving nothing
	 * while the forecast arrived. Emptied by the first that answers.
	 */
	std::vector<bbq_station> m_candidates;
	size_t m_candidate = 0;
	void try_candidate(size_t index);
	void judge_candidate();
	QComboBox *m_theme_box = nullptr;

	/* What was last applied: the choice, and what it came to. */
	bbq_theme m_theme = bbq_theme::automatic;
	Qt::ColorScheme m_scheme = Qt::ColorScheme::Unknown;
};

#endif
