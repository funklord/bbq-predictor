#include "ui/main_window.h"

#include "ui/widget_picture.h"
#include "ui/tray_icon.h"

#include "model/units.h"

#include <QGuiApplication>

#ifdef Q_OS_ANDROID
#include <QJniObject>
#endif

#include <QAccessible>
#include <QKeyEvent>
#include <QTimer>
#include <QDateTime>
#include <QCheckBox>
#include <QComboBox>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyleHints>
#include <QToolButton>
#include <QGridLayout>
#include <QResizeEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QInputDialog>
#include <QListWidget>
#include <QDialogButtonBox>
#include <QDialog>
#include <QFormLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QStringList>
#include <QScrollArea>
#include <QScrollBar>
#include <QFrame>
#include <QVBoxLayout>

#include <memory>

#include "qtkit/qtkit_field.h"
#include "qtkit/qtkit_finger.h"
#include "qtkit/qtkit_flow_layout.h"
#include "qtkit/qtkit_sheet.h"
#include "qtkit/qtkit_style.h"

#include "graph/forecast_graph.h"
#include "graph/interpolate.h"
#include "model/grill.h"
#include "ui/layout.h"
#include "model/settings.h"
#include "model/correction.h"
#include "ui/theme.h"
#include "wu/feed.h"

namespace {

/*
 * Whether a QSlider would abort this process (sec 11.6).
 *
 * True only on Android before API 33, where Qt's accessibility bridge
 * builds a RangeInfo with a constructor that does not exist yet and
 * leaves the JNI exception pending, so the next JNI call aborts.
 * Everywhere else -- desktop, and any Android new enough to carry that
 * constructor -- a slider is safe and is the better control for a
 * continuous value.
 */
bool bbq_slider_aborts_here() {
#ifdef Q_OS_ANDROID
	const int sdk = QJniObject::getStaticField<jint>(
	        "android/os/Build$VERSION", "SDK_INT");
	return sdk < 33;
#else
	return false;
#endif
}

/* "30 min", "1 h": what the rounding drop-down calls a duration. */
QString bbq_smoothing_name(int seconds) {
	if (seconds <= 0) {
		return QObject::tr("off");
	}
	if (seconds % 3600 == 0) {
		return QObject::tr("%1 h").arg(seconds / 3600);
	}
	return QObject::tr("%1 min").arg(seconds / 60);
}

/*
 * How many stations near a place are asked before the nearest is taken
 * although it is quiet (sec 14.2.2). Each costs a round of requests.
 */
const size_t stations_tried = 4;

/* How long a station says nothing before that is mentioned (sec 14.13). A
 * night without power passes unremarked. */
const qint64 station_silent_s = 24 * 3600;

/* A line of text over two buttons, hidden, between the verdict and the
 * graph. */
QWidget *make_note(QWidget *parent, QLabel *text, QPushButton *left, QPushButton *right,
                   int button_height) {
	QWidget *note = new QWidget(parent);
	text->setWordWrap(true);
	left->setMinimumHeight(button_height);
	right->setMinimumHeight(button_height);
	QGridLayout *rows = new QGridLayout(note);
	rows->addWidget(text, 0, 0, 1, 2);
	rows->addWidget(left, 1, 0);
	rows->addWidget(right, 1, 1);
	note->hide();
	return note;
}

} // namespace

bbq_main_window::bbq_main_window(QWidget *parent, bbq_forecast_graph *graph)
        : QWidget(parent), m_method_box(nullptr), m_smoothing_box(nullptr),
          m_layout_box(nullptr), m_controls(nullptr),
          m_station_box(nullptr), m_verdict(nullptr), m_freshness_label(nullptr),
          m_graph(graph), m_feed(nullptr) {
	setWindowTitle(tr("bbq-predictor"));

	if (m_graph == nullptr) {
		m_graph = new bbq_forecast_graph(this);
	}
	m_graph->setParent(this);

	/*
	 * Remembered presentation, applied before the controls read the
	 * graph so both start from the same answer (sec 2.6.6).
	 */
	const std::optional<int> chosen_method = bbq_settings::interpolation();
	const std::optional<int> chosen_smoothing = bbq_settings::smoothing();
	m_graph->set_interpolation(static_cast<bbq_interpolation>(
	        chosen_method.value_or(static_cast<int>(bbq_default_interpolation))));
	m_graph->set_smoothing(chosen_smoothing.value_or(bbq_default_smoothing_s));
	m_feed = new bbq_wu_feed(this);

	/*
	 * The answer to the question the program is named after, in words,
	 * because a shaded band on a graph says WHEN but not HOW GOOD and
	 * the difference between a fine evening and a merely tolerable one
	 * is the whole point of asking.
	 */
	m_verdict = new QLabel(this);
	m_verdict->setTextFormat(Qt::PlainText);

	m_freshness_label = new QLabel(this);
	m_freshness_label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	m_freshness_label->setTextFormat(Qt::PlainText);

	/*
	 * The interpolation controls (project.md sec 3.11).
	 *
	 * A drop-down rather than a setting buried in a dialog, because the
	 * whole question -- which curve tells the truth about this data --
	 * is answered by looking at the graph change while you switch. Sec
	 * 3.8.1 is the precedent: both of that section's defects were found
	 * by looking at a picture, not by reasoning about it.
	 */
	m_method_box = new qtkit_combo_box(this);
	QComboBox *method = m_method_box;
	const bbq_interpolation methods[] = {
		bbq_interpolation::step,
		bbq_interpolation::linear,
		bbq_interpolation::monotone,
		bbq_interpolation::akima,
		bbq_interpolation::makima,
		bbq_interpolation::natural,
		bbq_interpolation::catmull,
	};

	/*
	 * "Default (akima)" first, and it is a choice of its own (sec
	 * 3.11.1): following the build, so a better default in a later one
	 * reaches this person, where picking "akima" by name keeps akima.
	 * The shape is the one KDE's and Firefox's settings use for a value
	 * the program may change its mind about.
	 */
	method->addItem(tr("Default (%1)").arg(QString::fromLatin1(
	                        bbq_interpolation_name(bbq_default_interpolation))),
	                QVariant());
	for (bbq_interpolation candidate : methods) {
		method->addItem(QString::fromLatin1(bbq_interpolation_name(candidate)),
		                static_cast<int>(candidate));
	}
	if (chosen_method) {
		const int index = method->findData(*chosen_method);
		method->setCurrentIndex(index >= 0 ? index : 0);
	}

	connect(method, &QComboBox::currentIndexChanged, this, [this, method](int) {
		const QVariant data = method->currentData();
		const std::optional<int> value =
		        data.isValid() ? std::optional<int>(data.toInt()) : std::nullopt;
		m_graph->set_interpolation(static_cast<bbq_interpolation>(
		        value.value_or(static_cast<int>(bbq_default_interpolation))));
		bbq_settings::set_interpolation(value);
	});

	/*
	 * Rounding, in time. Expressed as a duration because that is what
	 * it means -- how wide a corner is allowed to be -- rather than as
	 * an abstract strength nobody can reason about.
	 */
	m_smoothing_box = new qtkit_combo_box(this);
	QComboBox *smoothing = m_smoothing_box;
	smoothing->addItem(tr("Default (%1)").arg(
	                           bbq_smoothing_name(bbq_default_smoothing_s)),
	                   QVariant());
	smoothing->addItem(tr("Off"), 0);
	smoothing->addItem(tr("15 min"), 15 * 60);
	smoothing->addItem(tr("30 min"), 30 * 60);
	smoothing->addItem(tr("1 h"), 60 * 60);
	smoothing->addItem(tr("2 h"), 2 * 60 * 60);

	/*
	 * Selected from the graph rather than left on the first item.
	 *
	 * Both drop-downs now start from what the graph is actually doing.
	 * The alternative had already bitten twice -- a control showing one
	 * thing over a picture doing another -- and defaulting the graph to
	 * anything but the first entry would have made it three.
	 */
	if (chosen_smoothing) {
		const int initial = smoothing->findData(*chosen_smoothing);
		smoothing->setCurrentIndex(initial >= 0 ? initial : 0);
	}

	connect(smoothing, &QComboBox::currentIndexChanged, this,
	        [this, smoothing](int) {
		const QVariant data = smoothing->currentData();
		const std::optional<int> seconds =
		        data.isValid() ? std::optional<int>(data.toInt()) : std::nullopt;
		m_graph->set_smoothing(seconds.value_or(bbq_default_smoothing_s));
		bbq_settings::set_smoothing(seconds);
	});

	/*
	 * The station, editable here rather than only in a file. A tray
	 * applet whose one required setting can be given only on a command
	 * line is one nobody can configure from the thing they are looking
	 * at (sec 2.6.5).
	 */
	/*
	 * A LIST, not a blank field (sec 14.2).
	 *
	 * The old control was a text box somebody had to know the answer
	 * to, which is a poor way to start and a worse way to recover: the
	 * station this project ran against for months reports a dead
	 * thermometer, and replacing it meant querying an API by hand.
	 *
	 * Editable all the same. A station id somebody already knows should
	 * not require finding it on a map first, and discovery only ever
	 * finds what is near a coordinate it has been given.
	 */
	m_station_box = new qtkit_combo_box(this);
	m_station_box->setEditable(true);
	m_station_box->setInsertPolicy(QComboBox::NoInsert);
	qtkit_enter_key(m_station_box, Qt::EnterKeyGo);
	m_station_box->lineEdit()->setPlaceholderText(
	        tr("station, e.g. ISTOCK822"));

	/*
	 * A floor low enough for a phone. The old minimum was set for a
	 * desktop row and became a lower bound on the whole window: on a
	 * narrow screen it pushed the controls wider than the display, and
	 * everything to its right was clipped (sec 10.6.1).
	 */
	m_station_box->setMinimumWidth(90);
	m_station_box->setMaximumWidth(230);

	/*
	 * ASK AGAIN WHEN THE LIST ARRIVES (project.md sec 16.48).
	 *
	 * A combo's default policy is AdjustToContentsOnFirstShow, and this
	 * one is EMPTY at first show -- the stations arrive from discovery,
	 * seconds or a fetch later. So its width was decided against a
	 * placeholder and never revisited, and on the desktop row it sat at
	 * its floor showing ":K877  50 m": the station this program is
	 * watching, with the part that names it cut off.
	 *
	 * The floor stays 90 for the phone (sec 10.6.1), and the ceiling
	 * stays 230 so one long name cannot push the row wider than the
	 * window. What changes is only that the box asks for what it holds
	 * rather than for what it held before it held anything.
	 */
	m_station_box->setSizeAdjustPolicy(QComboBox::AdjustToContents);

	connect(m_station_box, &QComboBox::activated, this, [this](int index) {
		const QString id = m_station_box->itemData(index).toString();
		watch_station(id.isEmpty() ? m_station_box->itemText(index) : id);
	});

	connect(m_station_box->lineEdit(), &QLineEdit::editingFinished, this,
	        [this]() {
		watch_station(m_station_box->currentText().trimmed());
	});

	/*
	 * Pinning is what makes a station cost requests, so it is a control
	 * rather than a consequence (sec 13). The list marks the pinned
	 * ones; this is how one becomes pinned.
	 */
	m_pin_box = new QCheckBox(tr("Pin"), this);
	m_pin_box->setToolTip(
	        tr("Keep fetching this station's history, so its forecasts can "
	           "be scored even while another is being watched."));

	connect(m_pin_box, &QCheckBox::toggled, this, [this](bool on) {
		const QString id = bbq_settings::station();
		if (id.isEmpty()) {
			return;
		}

		m_feed->history().set_station_pinned(id, on);
		refresh_station_list();
	});

	/*
	 * Other stations' pins (sec 12.18.2). The Pin box answers for the
	 * watched station only, so a second station was pinned by watching
	 * it, pinning, and switching back -- or by editing the store, which
	 * is how the second one here was pinned. A checkable list applied on
	 * OK, as Thunderbird's folder Subscribe dialog and KDE's toolbar
	 * editor do: a flag per item in a list, which a touch screen can
	 * reach where a context menu on a drop-down item cannot.
	 */
	m_pins_button = new QPushButton(tr("Pin others..."), this);
	m_pins_button->setToolTip(tr("Choose which known stations keep their "
	                             "history fetched"));
	connect(m_pins_button, &QPushButton::clicked, this, [this]() {
		QDialog *dialog = make_pin_dialog();
		dialog->setAttribute(Qt::WA_DeleteOnClose);
		dialog->open();
	});

	/*
	 * Somewhere else. Discovery can only look around a coordinate it
	 * has, so reaching another town means naming it first.
	 */
	m_find_button = new QPushButton(tr("Find..."), this);
	m_find_button->setToolTip(tr("Find stations near a place"));

	connect(m_find_button, &QPushButton::clicked, this, [this]() {
		QInputDialog ask(this);
		ask.setWindowTitle(tr("Find stations"));
		ask.setLabelText(tr("Place:"));
		ask.setInputMode(QInputDialog::TextInput);
		/* A phone's Enter was Next, which went to a button beside the
		 * field and looked for nothing. */
		if (QLineEdit *field = ask.findChild<QLineEdit *>()) {
			qtkit_enter_key(field, Qt::EnterKeySearch);
		}
		if (ask.exec() != QDialog::Accepted || ask.textValue().trimmed().isEmpty()) {
			return;
		}

		m_feed->search_places(ask.textValue());
	});

	/*
	 * The layout, offered as a choice rather than only inferred.
	 * "Auto" is the device's own answer (sec 10.1) and is right until
	 * somebody disagrees with it, which is exactly the case a compiled
	 * default cannot see.
	 */
	m_layout_box = new qtkit_combo_box(this);
	m_layout_box->addItem(tr("Auto"), QStringLiteral("auto"));
	m_layout_box->addItem(tr("Desktop"), QStringLiteral("desktop"));
	m_layout_box->addItem(tr("Mobile"), QStringLiteral("mobile"));

	const int stored_layout = m_layout_box->findData(bbq_settings::layout());
	if (stored_layout >= 0) {
		m_layout_box->setCurrentIndex(stored_layout);
	}

	connect(m_layout_box, &QComboBox::currentIndexChanged, this, [this](int) {
		const QString wanted = m_layout_box->currentData().toString();
		bbq_settings::set_layout(wanted);
		set_layout(bbq_layout_resolve(wanted));
	});

	QCheckBox *windows = new QCheckBox(tr("Grill windows"), this);
	windows->setChecked(m_graph->show_windows());
	connect(windows, &QCheckBox::toggled, this, [this](bool on) {
		m_graph->set_show_windows(on);
	});

	/*
	 * What makes a good afternoon, asked in a dialog of its own (sec
	 * 7.6): eight numbers nobody changes often would crowd controls
	 * that are touched every day.
	 */
	m_graph->set_grill_policy(bbq_settings::grill_policy());
	QPushButton *grilling = new QPushButton(tr("Grilling..."), this);
	grilling->setToolTip(tr("Say what weather and hours make a good grilling window"));
	connect(grilling, &QPushButton::clicked, this, [this]() {
		QDialog *dialog = make_grill_dialog();
		dialog->setAttribute(Qt::WA_DeleteOnClose);
		dialog->open();
	});

	QCheckBox *marks = new QCheckBox(tr("Mark samples"), this);
	marks->setChecked(m_graph->show_samples());
	connect(marks, &QCheckBox::toggled, this, [this](bool on) {
		m_graph->set_show_samples(on);
	});

	/*
	 * Wind, offered rather than imposed. It matters to the grilling
	 * score (sec 7) more than to the graph, and the plot already carries
	 * temperature, rain and chance -- a fourth line by default would
	 * cost every reader something to gain what only some of them want.
	 */
	m_wind_box = new QCheckBox(tr("Wind"), this);
	m_wind_box->setChecked(m_graph->show_wind());
	connect(m_wind_box, &QCheckBox::toggled, this, [this](bool on) {
		m_graph->set_show_wind(on);
	});

	/*
	 * How steady the temperature axis is (sec 3.14).
	 *
	 * A slider rather than a checkbox because the useful answer is not
	 * yes or no: a wide graph wants a firm scale to read a trend
	 * against, a narrow one wants the detail back, and where between
	 * those is a matter of what somebody is looking for.
	 *
	 * EXCEPT WHERE A SLIDER ABORTS THE PROGRAM (sec 11.6). Asked of the
	 * RUNTIME rather than the compiler: this was `#ifdef Q_OS_ANDROID`,
	 * which is wrong by one word, because the fault belongs to the API
	 * LEVEL and not to Android. On SDK 33 and later the constructor
	 * exists, the abort cannot happen, and the slider comes back.
	 * Qt's accessibility bridge builds a RangeInfo for any widget with a
	 * value, using a constructor that does not exist before API 33, and
	 * does not clear the JNI exception that raises -- so the next JNI
	 * call aborts the process. A drop-down carries no value range, so
	 * the node is never built and the fault cannot occur. The setting is
	 * the same number either way; only the way of choosing it differs.
	 */
	QWidget *steadiness = nullptr;
	QWidget *steadiness_item = nullptr;
	const std::optional<int> chosen_steadiness = bbq_settings::scale_steadiness();
	m_graph->set_scale_steadiness(chosen_steadiness.value_or(bbq_default_scale_steadiness));

	if (bbq_slider_aborts_here()) {
		QComboBox *steadiness_box = new qtkit_combo_box(this);
		steadiness_box->addItem(tr("Default (Steady)"), QVariant());
		steadiness_box->addItem(tr("Off"), 0);
		steadiness_box->addItem(tr("Slight"), 25);
		steadiness_box->addItem(tr("Steady"), 60);
		steadiness_box->addItem(tr("Firm"), 100);

		/*
		 * Nearest rather than exact, because the stored value may have come
		 * from a desktop slider that can express anything in between, and a
		 * phone that silently reset it to Off would be worse than one that
		 * rounds. Only a chosen value is matched; following stays on
		 * Default.
		 */
		if (chosen_steadiness) {
			int nearest = 1;
			for (int i = 1; i < steadiness_box->count(); ++i) {
				const int candidate = steadiness_box->itemData(i).toInt();
				const int best = steadiness_box->itemData(nearest).toInt();
				if (qAbs(candidate - *chosen_steadiness) < qAbs(best - *chosen_steadiness)) {
					nearest = i;
				}
			}
			steadiness_box->setCurrentIndex(nearest);
		}

		connect(steadiness_box, &QComboBox::currentIndexChanged, this,
		        [this, steadiness_box](int) {
			const QVariant data = steadiness_box->currentData();
			const std::optional<int> value =
			        data.isValid() ? std::optional<int>(data.toInt()) : std::nullopt;
			bbq_settings::set_scale_steadiness(value);
			m_graph->set_scale_steadiness(value.value_or(bbq_default_scale_steadiness));
		});

		steadiness = steadiness_box;
		steadiness_item = steadiness_box;
	} else {
		QSlider *steadiness_slider = new QSlider(Qt::Horizontal, this);
		steadiness_slider->setRange(0, 100);
		steadiness_slider->setMinimumWidth(80);
		steadiness_slider->setMaximumWidth(160);
		steadiness_slider->setValue(m_graph->scale_steadiness());

		/*
		 * A slider has no room for a "Default" position, so following the
		 * build is a button beside it, enabled only while the value is
		 * chosen -- the reset arrow Qt Designer's property editor has put
		 * beside every changed property since Qt 4 (sec 3.11.7). Moving
		 * the slider chooses, even back onto the default's own value.
		 */
		QToolButton *follow = new QToolButton(this);
		follow->setText(tr("Default"));
		follow->setToolTip(tr("Follow the built-in steadiness (%1%)")
		                           .arg(bbq_default_scale_steadiness));
		follow->setEnabled(chosen_steadiness.has_value());
		m_steadiness_default = follow;

		connect(steadiness_slider, &QSlider::valueChanged, this, [this, follow](int value) {
			bbq_settings::set_scale_steadiness(value);
			m_graph->set_scale_steadiness(value);
			follow->setEnabled(true);
		});

		connect(follow, &QToolButton::clicked, this, [this, follow, steadiness_slider]() {
			bbq_settings::set_scale_steadiness(std::nullopt);
			const QSignalBlocker quiet(steadiness_slider);
			steadiness_slider->setValue(bbq_default_scale_steadiness);
			m_graph->set_scale_steadiness(bbq_default_scale_steadiness);
			follow->setEnabled(false);
		});

		QWidget *row = new QWidget(this);
		QHBoxLayout *row_layout = new QHBoxLayout(row);
		row_layout->setContentsMargins(0, 0, 0, 0);
		row_layout->addWidget(steadiness_slider);
		row_layout->addWidget(follow);

		steadiness = steadiness_slider;
		steadiness_item = row;
	}

	/*
	 * The theme. Beside the layout box because they are the same kind of
	 * choice: a compiled-in default, overridable, with "auto" meaning
	 * the device's own answer (sec 10.4).
	 */
	m_theme_box = new qtkit_combo_box(this);
	m_theme_box->addItem(tr("Auto"), QStringLiteral("auto"));
	m_theme_box->addItem(tr("Light"), QStringLiteral("light"));
	m_theme_box->addItem(tr("Dark"), QStringLiteral("dark"));

	const int stored_theme = m_theme_box->findData(bbq_settings::theme());
	if (stored_theme >= 0) {
		m_theme_box->setCurrentIndex(stored_theme);
	}

	connect(m_theme_box, &QComboBox::currentIndexChanged, this, [this](int index) {
		const QString wanted = m_theme_box->itemData(index).toString();
		bbq_settings::set_theme(wanted);
		apply_theme(bbq_theme_resolve(wanted));
	});

	m_controls = new QWidget(this);

	/*
	 * Gathered in order rather than placed, because set_layout rebuilds
	 * the arrangement and cannot do that from widgets already owned by
	 * a layout it is about to replace.
	 */
	/*
	 * Each label is its control's BUDDY (sec 16.128). Beside it on the
	 * screen was all it was, so a screen reader announced "combo box,
	 * monotone" with no name, and the slider as a bare number -- the
	 * label a sighted reader uses to know what the control is never
	 * reached anybody else. Qt names a control from its buddy.
	 */
	const auto label_for = [this](const QString &text, QWidget *control) {
		QLabel *label = new QLabel(text, this);
		label->setBuddy(control);
		/*
		 * Qt looks for the label among the control's own siblings, and the
		 * slider shares a box with its "Default" button. A drop-down's name
		 * is its value, so only the others take the label's words.
		 */
		if (qobject_cast<QComboBox *>(control) == nullptr) {
			control->setAccessibleName(QString(text).remove(QLatin1Char(':')));
		}
#ifdef Q_OS_ANDROID
		if (QComboBox *box = qobject_cast<QComboBox *>(control)) {
			bbq_describe_by_label(box, text);
		}
#endif
		return label;
	};

	QPushButton *graph_only = new QPushButton(tr("Graph only"), this);
	graph_only->setToolTip(tr("Hide everything but the graph. Touch the graph, or press "
	                          "F11 or Esc, to have it back."));
	connect(graph_only, &QPushButton::clicked, this, [this] {
		bbq_settings::set_graph_only(true);
		set_graph_only(true);
	});

	/* Beside Find and not last: on a phone the last is below the fold. */
	m_control_items << label_for(tr("Station:"), m_station_box) << m_station_box
	                << m_pin_box << m_pins_button << m_find_button << graph_only
	                << label_for(tr("Interpolation:"), method) << method
	                << label_for(tr("Rounding:"), smoothing) << smoothing
	                << windows << grilling << marks << m_wind_box
	                << label_for(tr("Steady scale:"), steadiness) << steadiness_item
	                << label_for(tr("Layout:"), m_layout_box) << m_layout_box
	                << label_for(tr("Theme:"), m_theme_box) << m_theme_box;

	/* Ours and not the graph's: the widget's picture is the graph with its
	 * children, and would have had a button in it. */
	m_controls_back = new QPushButton(tr("Show controls"), this);
	/* A finger's size on every phone, whichever layout was chosen there. */
	const int finger_height = qtkit_finger() ? qtkit_style::k_target : 0;
	m_controls_back->setMinimumHeight(finger_height);
	m_controls_back->hide();
	connect(m_controls_back, &QPushButton::clicked, this, [this] {
		bbq_settings::set_graph_only(false);
		set_graph_only(false);
	});
	m_controls_back_timer = new QTimer(this);
	m_controls_back_timer->setSingleShot(true);
	m_controls_back_timer->setInterval(4000);
	connect(m_controls_back_timer, &QTimer::timeout, m_controls_back, &QWidget::hide);
	m_graph->installEventFilter(this);

	QVBoxLayout *layout = new QVBoxLayout(this);
	m_root_layout = layout;

	/* What the layout asks for before any system furniture is counted. */
	m_base_margins = layout->contentsMargins();
	layout->addWidget(m_verdict, 0);

	QPushButton *power_open = new QPushButton(tr("Settings..."));
	QPushButton *power_no = new QPushButton(tr("Don't show again"));
	m_power_note = make_note(
	        this,
	        new QLabel(tr("Power saving stops the home-screen widget from updating while "
	                      "this app is closed. To allow it, open Settings, then Battery, "
	                      "then Unrestricted.")),
	        power_open, power_no, finger_height);
	connect(power_open, &QPushButton::clicked, this, [] { bbq_open_app_settings(); });
	connect(power_no, &QPushButton::clicked, this, [this] {
		bbq_settings::decline_power_note();
		show_power_note(false);
	});
	layout->addWidget(m_power_note, 0);

	m_silent_text = new QLabel;
	m_silent_text->setTextFormat(Qt::PlainText);
	QPushButton *silent_find = new QPushButton(tr("Find another nearby"));
	QPushButton *silent_keep = new QPushButton(tr("Keep it"));
	m_silent_note = make_note(this, m_silent_text, silent_find, silent_keep, finger_height);
	connect(silent_find, &QPushButton::clicked, this, &bbq_main_window::find_another_station);
	connect(silent_keep, &QPushButton::clicked, this, [this] {
		bbq_settings::keep_silent_station(m_feed->station());
		show_what_is_wanted();
	});
	layout->addWidget(m_silent_note, 0);

	layout->addWidget(m_graph, 1);
	/*
	 * The controls go inside a scroll area, and that is what stops them
	 * starving the plot (sec 10.8).
	 *
	 * A QScrollArea's minimum height is its own, not its child's, so
	 * the layout is free to give the graph -- which has the stretch --
	 * everything the cap below does not reserve. Without it the
	 * controls' minimum was nine rows at finger height and the graph
	 * got whatever was left, which on the Fold's cover screen was a
	 * fifth of a very tall screen.
	 *
	 * Horizontal scrolling is off deliberately: the fields shrink to
	 * the viewport instead, which is what `setWidgetResizable` gives,
	 * and a control the reader has to scroll sideways to find is worse
	 * than a narrow one.
	 */
	m_control_scroll = new QScrollArea(this);
	m_control_scroll->setWidget(m_controls);
	m_control_scroll->setWidgetResizable(true);
	m_control_scroll->setFrameShape(QFrame::NoFrame);
	m_control_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_control_scroll->viewport()->setAutoFillBackground(false);
	m_control_scroll->setSizePolicy(QSizePolicy::Preferred,
	                                QSizePolicy::Maximum);

	/*
	 * A FINGER has to be able to scroll it (sec 10.8).
	 *
	 * A QScrollArea scrolls by its scrollbar and by the wheel, and by
	 * nothing else -- dragging its contents does nothing. On a desktop
	 * that is fine. On a phone the scrollbar is a few pixels wide and a
	 * drag is the only gesture anybody will try, so without this the
	 * controls below the fold were not merely awkward, they were
	 * unreachable: measured by swiping the panel on the device and
	 * watching nothing move.
	 *
	 * Found because the cap that made the plot bigger is also what put
	 * controls below a fold in the first place. The fix that gives the
	 * chart its room has to hand back a way to reach what it displaced.
	 */
	qtkit_scroll_by_finger(m_control_scroll);

	layout->addWidget(m_control_scroll, 0);

	/* The saved choices, applied before anything is shown. */
	apply_theme(bbq_theme_resolve(bbq_settings::theme()));
	set_graph_only(bbq_settings::graph_only());

	/*
	 * FOLD THE LOG BACK IN WHEN THE APPLET STOPS BEING LOOKED AT
	 * (project.md sec 16.8).
	 *
	 * The store's destructor checkpoints too, and on a desktop that is
	 * the moment it happens. On Android a destructor is usually never
	 * reached -- the process is killed rather than asked to leave -- so
	 * a checkpoint that ran only on exit would run almost never on the
	 * platform where the archive is hardest to get at.
	 *
	 * Inactive rather than Suspended, because Suspended is not
	 * guaranteed to arrive before the process goes: this fires when the
	 * applet loses focus, which is early enough to have happened.
	 */
	connect(qApp, &QGuiApplication::applicationStateChanged, this,
	        [this](Qt::ApplicationState state) {
		if (state == Qt::ApplicationInactive ||
		    state == Qt::ApplicationSuspended) {
			m_feed->history().checkpoint();
		}

		/*
		 * And the theme, on coming back: a desktop that only writes its
		 * colours to a file announces nothing when they change.
		 */
		if (state == Qt::ApplicationActive) {
			follow_scheme();
			show_power_note(bbq_background_held_back());
		}
	});

	/*
	 * NIGHT FALLS WHILE THE WINDOW IS OPEN (sec 10.4.1). The device's
	 * answer was asked for once, at the start, and the palette stated
	 * from it, so the phone went dark around a white graph. Android does
	 * not restart the activity for it either: uiMode is in the
	 * manifest's configChanges.
	 */
	connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
	        [this]() { follow_scheme(); });

	connect(m_feed, &bbq_wu_feed::updated, this, [this]() {
		m_graph->set_composite(m_feed->composite());
		refresh_corrected();
		refresh_status();

		/*
		 * The home-screen widget draws whatever this last wrote (sec
		 * 16). Here rather than on the fetch, because what the widget
		 * shows is the GRAPH, and the graph is only correct once the
		 * composite and the corrected band have both been applied to
		 * it -- two lines above.
		 *
		 * A no-op off Android.
		 */
		bbq_write_widget_picture(
		        m_graph, bbq_tray_icon::reading_label(m_feed->composite()));
	});

	/*
	 * Panning into last month is the same operation as looking at this
	 * afternoon (project.md sec 12.8): the view says what it needs and
	 * the feed makes sure that range is loaded from the store.
	 *
	 * The feed decides whether anything actually has to be read -- this
	 * fires on every mouse move of a drag, so it must be cheap when the
	 * answer is already in memory.
	 */
	connect(m_graph, &bbq_forecast_graph::view_changed, this,
	        [this](qint64 from_utc, qint64 to_utc) {
		if (!m_feed->set_view_range(from_utc, to_utc)) {
			/*
			 * NOTHING WAS READ, SO NOTHING IS REBUILT (sec 16.115).
			 *
			 * This ran unconditionally, and set_composite forgets the
			 * grilling windows -- which sec 16.57 had already moved
			 * out of the paint for costing 195 ms over a year of
			 * span. Measured on the phone: 120 recomputes over 125
			 * frames of a drag, 28 ms each, 94% of the frame. The
			 * cache was correct and was being emptied a frame before
			 * it was read.
			 */
			return;
		}

		m_graph->set_composite(m_feed->composite());
		refresh_corrected();
	});

	/*
	 * Discovery changed the list, so the list is rebuilt. Nothing on the
	 * graph changes -- a station list is not weather (sec 13).
	 */
	/*
	 * Ask the device where it is, once, and use the answer for
	 * DISCOVERY ONLY (sec 14.3). The forecast stays where the watched
	 * station is.
	 */
	m_locator = new bbq_locator(this);

	connect(m_locator, &bbq_locator::located, this,
	        [this](double latitude, double longitude) {
		/*
		 * Only when the fix has actually moved (sec 15.7.4). A launch
		 * from the same kitchen cannot have changed which stations are
		 * nearby, and asking again spends a request on a scraped key to
		 * be told what the archive already holds.
		 */
		const bool asked = m_feed->discover_stations_if_moved(latitude, longitude);

		/*
		 * Nothing watched, so there is no forecast for it to move: the
		 * nearest station is what a first run is for (sec 14.2.2).
		 */
		if (m_feed->station().isEmpty() && !m_feed->has_geocode()) {
			m_place = wanted_place{latitude, longitude, QString()};
			if (!asked) {
				settle_place();
			}
		}
	});

	connect(m_feed, &bbq_wu_feed::settled, this, [this]() {
		settle_place();
		judge_station();
	});

	connect(m_locator, &bbq_locator::unavailable, this,
	        [this](const QString &reason) {
		/*
		 * Said where it belongs, which is NOT the freshness line: that
		 * label is rewritten on every fetch, so a message left there
		 * survives until the next request and then vanishes without
		 * anybody having read it. It is also about the data rather than
		 * about the device.
		 *
		 * The reason goes on the control that offers the alternative,
		 * and the empty list gets a placeholder pointing at it. Where
		 * stations are already known there is nothing to say: a fix
		 * would have added to a list that already works.
		 */
		m_find_button->setToolTip(
		        tr("Find stations near a place\n(location: %1)").arg(reason));

		if (m_station_box->count() == 0) {
			m_station_box->lineEdit()->setPlaceholderText(
			        tr("no location -- use Find..."));
		}
	});

	connect(m_feed, &bbq_wu_feed::stations_discovered, this, [this](int) {
		refresh_station_list();
	});

	/*
	 * A search answers with places, not stations. One has to be chosen
	 * before there is a coordinate to look around, and offering the
	 * first match silently would send somebody to Shlisselburg for
	 * asking about Gothenburg -- which is the actual second result.
	 */
	connect(m_feed, &bbq_wu_feed::places_found, this,
	        [this](const std::vector<bbq_wu_place> &places) {
		if (places.empty()) {
			m_freshness_label->setText(tr("no such place"));
			return;
		}

		QStringList names;
		for (const bbq_wu_place &place : places) {
			names << place.address;
		}

		QInputDialog which(this);
		which.setWindowTitle(tr("Find stations"));
		which.setLabelText(tr("Which one?"));
		which.setComboBoxItems(names);
		/* A list, where a screen reader's double tap marks a row and OK
		 * takes it: in a drop-down's it marks one and nothing more. */
		which.setOption(QInputDialog::UseListViewForComboBoxItems);
		if (which.exec() != QDialog::Accepted) {
			return;
		}
		const QString picked = which.textValue();

		const int index = names.indexOf(picked);
		if (index < 0) {
			return;
		}

		const bbq_wu_place &place = places.at(index);
		m_place = wanted_place{place.latitude, place.longitude, picked};
		m_feed->discover_stations_at(place.latitude, place.longitude);
	});

	/*
	 * SCORING IS A REASON TO REDRAW (sec 14.6).
	 *
	 * The record note in the verdict is recomputed by refresh_status,
	 * which runs on `updated` -- and `updated` is emitted while a
	 * response is being handled, whereas scoring happens when the round
	 * settles, after it. So the note was always one round behind, and
	 * the round it was behind by is the one that matters: the first
	 * time anything is ever scored, the display goes on saying "record:
	 * none yet" until the next fetch, which is exactly when somebody is
	 * looking to see whether it worked.
	 *
	 * Nothing had listened to this signal at all. It was emitted for a
	 * consumer that was never written.
	 */
	connect(m_feed, &bbq_wu_feed::verified, this, [this](int count) {
		Q_UNUSED(count);
		refresh_status();
	});

	connect(m_feed, &bbq_wu_feed::band_failed, this,
	        [this](const QString &band, const QString &reason) {
		/*
		 * Kept and shown rather than logged and forgotten. A band that
		 * failed is the difference between a graph that is thin and a
		 * graph that is wrong, and sec 2.4 will not have that
		 * difference living only in a terminal nobody is reading.
		 */
		/* "all" is the round that had no place to ask about. Nothing
		 * failed, and the line above the graph says what to do. */
		if (band != QLatin1String("all")) {
			m_last_error = band + QStringLiteral(": ") + reason;
		}
		refresh_status();
	});

	/*
	 * Logged and not shown, unlike band_failed: the round stood and the
	 * month is asked for again, so a refusal the next round cures would
	 * be a status line crying wolf (feed.h).
	 */
	connect(m_feed, &bbq_wu_feed::months_refused, this, [](const QStringList &months) {
		for (const QString &month : months) {
			qWarning("bbq-predictor: server month refused, %s", qUtf8Printable(month));
		}
	});

	/*
	 * The device decides, unless the configuration disagrees. Applied
	 * before the first paint so nothing is drawn twice in two shapes.
	 */
	set_layout(bbq_layout_resolve(bbq_settings::layout()));

	refresh_status();
	resize(820, 400);
}

/*
 * WHICH SHAPE, asked of the WINDOW rather than of the device (sec 10.8).
 *
 * `stack_controls` answers "is this a phone", and a phone does not stop
 * being one when it is turned sideways or unfolded. Asking it alone left
 * the two-column stack in place on a 800dp landscape phone and on an
 * unfolded foldable's 674dp inner screen, which is where this layout has
 * the least height to spend and the most width going unused.
 *
 * 600dp is Android's compact/medium boundary, and it is the number
 * beerssh's layout manager already uses for the same decision in this
 * workspace -- one convention for "is this window narrow", rather than
 * two that can disagree. It is a WIDTH rather than an aspect ratio on
 * purpose: unfolding gives width whichever way the device is held, and
 * a 674x841 inner screen is portrait and still wide enough for the row.
 *
 * The desktop shape is unaffected: it is never stacked, so this returns
 * true for it at every size, exactly as before.
 */
void bbq_describe_by_label(QComboBox *box, const QString &label) {
	QString said = label;
	while (said.endsWith(QLatin1Char(':'))) {
		said.chop(1);
	}
	box->setAccessibleDescription(said.trimmed());
}

bool bbq_main_window::wants_wide_controls() const {
	return !m_metrics.stack_controls || width() >= 600;
}

/*
 * A window that changed shape re-asks for the layout it already has.
 *
 * Rotation and unfolding do not reach the app any other way: the
 * manifest's configChanges list means Android resizes the window
 * instead of recreating the activity, so without this the controls kept
 * whichever shape they were given at startup for the life of the run.
 *
 * NOTHING HERE IS ALLOWED TO COST STATE, and the reason it does not is
 * that set_layout deletes the controls' LAYOUT and never the controls:
 * they are held in m_control_items precisely so a reshape can re-parent
 * them instead of rebuilding them. test_window's
 * turning_and_unfolding_the_device_keeps_what_was_on_screen asserts the
 * widget pointers themselves across four shapes for that reason -- the
 * values would survive a rebuild that restored them, and the pointers
 * would not.
 *
 * Re-run only when the shape would DIFFER. A window dragged across a
 * desktop delivers these continuously, and tearing a layout down per
 * pixel is visible.
 */
void bbq_main_window::cap_control_height() {
	if (m_control_scroll == nullptr) {
		return;
	}

	/*
	 * A FRACTION of the window, not a fixed number of rows (sec 10.8).
	 *
	 * The plot is the program, so it keeps the majority of the height
	 * on any screen; the controls get the rest and scroll for whatever
	 * does not fit. On a desktop, where the controls are one row, the
	 * cap is lifted -- a row is short and capping it would only clip.
	 */
	if (m_wide_controls) {
		m_control_scroll->setMinimumHeight(0);
		m_control_scroll->setMaximumHeight(QWIDGETSIZE_MAX);
		return;
	}

	/*
	 * A maximum alone was not enough. The scroll area's own size hint
	 * is small -- it does not inherit the child's -- so the layout gave
	 * it one row and everything else had to be scrolled for. The share
	 * is therefore FIXED at whatever the controls want, up to the cap:
	 * they get all of it when they fit, and 42% with a scrollbar when
	 * they do not.
	 */
	/*
	 * 30% by the copyright holder's choice, looked at on the device.
	 * The chart is the program, so it keeps the clear majority; what
	 * the controls lose they make up by scrolling.
	 */
	const int share = qMax(140, int(height() * 0.30));
	/*
	 * Asked of the MINIMUM, not the size hint. `setWidgetResizable`
	 * sizes the child to the viewport, so once it is inside a scroll
	 * area its hint reports the viewport back and the share it asked
	 * for collapsed to a single row. The minimum is the one number that
	 * still describes the stacked controls themselves -- set_layout
	 * computes it from the layout it has just built.
	 */
	const int content =
	        qMax(m_controls->minimumHeight(), m_controls->sizeHint().height());
	if (content <= 0) {
		return;
	}

	const int wanted = qMin(content, share);

	m_control_scroll->setMinimumHeight(wanted);
	m_control_scroll->setMaximumHeight(wanted);
}

void bbq_main_window::resizeEvent(QResizeEvent *event) {
	QWidget::resizeEvent(event);

	if (m_controls == nullptr) return;

	cap_control_height();
	if (wants_wide_controls() == m_wide_controls) return;

	set_layout(m_layout);
}

void bbq_main_window::set_control_spacing(int across, int down) {
	m_spacing_across = across;
	m_spacing_down = down;
	set_layout(m_layout);
}

namespace {

/* A control's horizontal size policy, before the narrow shape took it. */
const char own_policy[] = "bbq_own_policy";

} // namespace

void bbq_main_window::set_layout(bbq_layout layout) {
	m_graph->set_layout(layout);

	const bbq_metrics metrics = bbq_metrics_for(layout);

	/*
	 * Kept, because the safe-area code needs to know which shape it is
	 * padding: the mobile one gives its horizontal margins to the plot
	 * (sec 10.5), and that decision is made where the margins are set
	 * rather than duplicated here.
	 */
	m_metrics = metrics;
	m_layout = layout;
	m_wide_controls = wants_wide_controls();
	apply_margins();

	/*
	 * The controls change SHAPE, not just size. On a phone the row
	 * becomes six things a couple of millimetres wide, which is a row
	 * nobody can use, so it wraps.
	 */
	/*
	 * The old arrangement goes before the new one is built. Deleting
	 * the layout does not delete the widgets, which is the whole reason
	 * they are held separately.
	 */
	delete m_controls->layout();

	/*
	 * The style's, so dialogs and drop-down lists have it as well, and
	 * only where there is a finger: this shape is also what somebody
	 * picks for a narrow window under a mouse (sec 10.9).
	 */
	qtkit_set_touch(layout == bbq_layout::mobile);

	/* Enough for an id in a row; in a column the screen decides. */
	m_station_box->setMinimumWidth(m_wide_controls ? 90 : 0);

	if (!m_wide_controls) {
		/*
		 * Two columns. A phone is tall and narrow, so the row that
		 * suits a desktop becomes ten things a couple of millimetres
		 * wide -- a row nobody can hit. Pairs read as label-then-value
		 * down the screen instead.
		 */
		QGridLayout *grid = new QGridLayout(m_controls);
		grid->setContentsMargins(m_metrics.control_margin, 0,
		                         m_metrics.control_margin, 0);
		if (qtkit_finger()) {
			grid->setSpacing(8);
		}

		/*
		 * The value column takes the slack, so the fields shrink with
		 * the screen instead of pushing past it. Without this the
		 * controls kept their preferred width on a narrow phone and the
		 * right-hand ones were simply cut off -- found by rendering at
		 * the Fold's cover-screen width rather than on the Fold, which
		 * is what --size exists for.
		 */
		grid->setColumnStretch(0, 0);
		grid->setColumnStretch(1, 1);

		/*
		 * Paired by MEANING, not by position.
		 *
		 * The old arrangement walked the list two at a time, which works
		 * only while every control has a label. The checkboxes do not,
		 * so from the first one onward every label sat beside somebody
		 * else's control -- "Layout:" next to "Wind", its combo on the
		 * next row beside "Theme:". A label that names the wrong thing
		 * is worse than no label.
		 */
		int row = 0;

		/*
		 * And with text twice the usual size a field's own least width
		 * is past the screen's (sec 11.21): it gets what is left. The
		 * wide shape has its policies back below.
		 */
		const auto add_value = [grid](QWidget *item, int at) {
			if (!item->property(own_policy).isValid()) {
				item->setProperty(own_policy, int(item->sizePolicy().horizontalPolicy()));
			}
			item->setSizePolicy(QSizePolicy::Ignored, item->sizePolicy().verticalPolicy());
			grid->addWidget(item, at, 1);
		};

		for (int i = 0; i < m_control_items.size(); ++i) {
			QWidget *item = m_control_items.at(i);
			const bool is_label = qobject_cast<QLabel *>(item) != nullptr;

			if (is_label && i + 1 < m_control_items.size()) {
				grid->addWidget(item, row, 0);
				add_value(m_control_items.at(i + 1), row);
				++i;
				++row;
				continue;
			}

			/*
			 * An unlabelled control -- a checkbox. Two of them share a
			 * row, which is what makes them read as a set rather than as
			 * values missing their names.
			 */
			if (i + 1 < m_control_items.size() &&
			    qobject_cast<QLabel *>(m_control_items.at(i + 1)) == nullptr) {
				grid->addWidget(item, row, 0);
				add_value(m_control_items.at(i + 1), row);
				++i;
			} else {
				grid->addWidget(item, row, 0, 1, 2);
			}

			++row;
		}


	} else {
		/*
		 * WRAPPING, NOT ONE LINE (project.md sec 16.10).
		 *
		 * A QHBoxLayout squeezes to minimums and then clips, and the
		 * pane's horizontal scrolling is off, so a clipped control is
		 * simply unreachable. At the default 820 pixels that was Wind,
		 * Steady scale, Layout and Theme -- four controls gone, with
		 * nothing said, until somebody widened the window.
		 *
		 * The cap on the pane's height is lifted in this shape, so
		 * wrapping costs plot rather than reachability, and only at
		 * widths where the alternative was losing controls entirely.
		 */
		qtkit_flow_layout *row =
		        new qtkit_flow_layout(m_controls, 0, m_spacing_across, m_spacing_down);
		row->setContentsMargins(m_metrics.control_margin, 0,
		                        m_metrics.control_margin, 0);

		for (QWidget *item : m_control_items) {
			const QVariant own = item->property(own_policy);
			if (own.isValid()) {
				item->setSizePolicy(QSizePolicy::Policy(own.toInt()),
				                    item->sizePolicy().verticalPolicy());
			}
			row->addWidget(item);
		}

	}

	/*
	 * The controls assert their own height, so the scroll area SCROLLS
	 * instead of squashing them (sec 10.8).
	 *
	 * `setWidgetResizable` sizes the child to the viewport, and a
	 * viewport shorter than the child compressed the grid rows until
	 * the labels overlapped each other -- readable as a smear at the
	 * bottom of the screen rather than as a control anybody could use.
	 * Stating the minimum is what turns "too little room" into a
	 * scrollbar.
	 *
	 * Cleared first: the value is computed from the layout that has
	 * just been built, and a minimum left over from the other shape
	 * would be measured into it.
	 */
	/*
	 * THE FRESHNESS LINE GETS ITS OWN ROW, IN BOTH SHAPES (sec 16.9).
	 *
	 * This is where a band failure is said, and sec 2.4 will not have a
	 * failed band fail invisibly. It was inside the control pane, and
	 * in both shapes that made it the least reachable thing on screen
	 * for a different reason: on mobile the last row of a scrolled
	 * pane, behind seven controls nobody scrolls past, and on the
	 * desktop the far end of a row that does not fit -- at the default
	 * 820 pixels it was clipped off the right edge entirely, so the
	 * shape most likely to be run was the one that never showed it.
	 *
	 * Verdict, graph, this, controls. Removed before inserting, because
	 * set_layout runs again on every rotation and unfold, and inserting
	 * a widget already in a layout is how a second slot appears.
	 *
	 * The margin is the controls' own: the root layout runs edge to
	 * edge on mobile because the PLOT wants every pixel, and a label is
	 * not plot. Zero on the desktop, where the root margins already
	 * supply it.
	 */
	m_root_layout->removeWidget(m_freshness_label);
	m_root_layout->insertWidget(m_root_layout->indexOf(m_graph) + 1, m_freshness_label, 0);
	for (QLabel *line : {m_freshness_label, m_verdict}) {
		line->setContentsMargins(m_metrics.control_margin, 0, m_metrics.control_margin, 0);
	}

	m_controls->setMinimumHeight(0);
	m_controls->layout()->activate();
	m_controls->setMinimumHeight(m_controls->sizeHint().height());

	/*
	 * And re-take the share, now that there is a minimum to measure.
	 * resizeEvent caps too, but it runs BEFORE this and finds nothing
	 * to measure -- so without this the cap was computed once, from
	 * zero, and the scroll area kept its own one-row size hint.
	 */
	cap_control_height();

	m_station_box->setVisible(metrics.show_station_field);

	/*
	 * The two long strings wrap on a narrow screen and do not on a wide
	 * one.
	 *
	 * A QLabel's size hint is its text on one line, so the verdict --
	 * "Best window: Fri 19:16 to 22:06 (2.8 h, score 0.90) +3 more" --
	 * was holding a phone-shaped window open to 1249 pixels. A sentence
	 * setting the width of a graph is a layout deciding itself from its
	 * least important element.
	 */
	m_verdict->setWordWrap(metrics.stack_controls);
	/*
	 * WRAPPED IN BOTH SHAPES, now that it has a row of its own.
	 *
	 * Unwrapped, a QLabel demands the width of its longest line, and
	 * this label's longest line is an error message. Sitting in the
	 * root layout that made the WINDOW's minimum width depend on
	 * whatever had just gone wrong -- measured at 1025 pixels against a
	 * default of 820, so a station going quiet would have shoved the
	 * window wider. It was harmless while the label lived inside the
	 * scrolled pane, where it was merely clipped.
	 */
	m_freshness_label->setWordWrap(true);

	/*
	 * Word wrap alone was not enough: a wrapped QLabel still reports a
	 * minimum width wide enough for its longest unbreakable run, so the
	 * verdict sentence held a phone-shaped window open to 1249 pixels.
	 * Ignoring its horizontal hint is what actually stops a sentence
	 * deciding the width of a graph.
	 */
	const QSizePolicy::Policy across =
	        metrics.stack_controls ? QSizePolicy::Ignored : QSizePolicy::Preferred;
	m_verdict->setSizePolicy(across, QSizePolicy::Minimum);
	m_freshness_label->setSizePolicy(across, QSizePolicy::Minimum);
	m_freshness_label->setAlignment(metrics.stack_controls
	                                      ? Qt::AlignLeft | Qt::AlignVCenter
	                                      : Qt::AlignRight | Qt::AlignVCenter);

	/*
	 * No resize here on purpose.
	 *
	 * On a phone the window is whatever the device gives it, so a
	 * layout that resized its own window would be arguing with the
	 * window manager about something it does not own. The shape has to
	 * work at the size it is handed, which is also the only way to know
	 * it works.
	 *
	 * Previewing the mobile shape on a desktop is a separate concern
	 * and belongs to whatever is doing the previewing.
	 */
}

QString bbq_main_window::verdict() const {
	return m_verdict->text();
}

void bbq_main_window::set_interpolation(bbq_interpolation method) {
	m_graph->set_interpolation(method);

	/* For this run only: a pick here is not the person's choice. */
	const QSignalBlocker quiet(m_method_box);
	const int index = m_method_box->findData(static_cast<int>(method));
	if (index >= 0) {
		m_method_box->setCurrentIndex(index);
	}
}

void bbq_main_window::set_smoothing(int seconds) {
	m_graph->set_smoothing(seconds);

	/* For this run only: a pick here is not the person's choice. */
	const QSignalBlocker quiet(m_smoothing_box);
	const int index = m_smoothing_box->findData(seconds);
	if (index >= 0) {
		m_smoothing_box->setCurrentIndex(index);
	}
}

void bbq_main_window::show_saved(const bbq_composite &saved, qint64 about_utc) {
	/* The corrected band is an overlay and never one of the bands. */
	bbq_composite bands;
	bbq_series corrected;
	for (const bbq_series &series : saved.all()) {
		if (series.band() == bbq_band::corrected) {
			corrected = series;
		} else {
			bands.set_series(series);
		}
	}
	m_feed->show_saved(bands);
	m_graph->set_corrected(corrected);

	/* Left following the clock where that shows it, which it may not. */
	const qint64 from = m_graph->view_from_utc();
	const qint64 span = m_graph->view_span_s();
	const qint64 age = QDateTime::currentSecsSinceEpoch() - about_utc;
	if (qAbs(age) > 3600) {
		m_graph->set_view(from - age, span);
	}
}

void bbq_main_window::begin(const QString &station_id, const QString &geocode) {
	/*
	 * The command line overrides the file for this run and does not
	 * write to it, so trying a different station leaves the configured
	 * one alone -- which is what an override should mean.
	 */
	const QString station =
	        station_id.isEmpty() ? bbq_settings::station() : station_id;

	/*
	 * The store, opened before anything is fetched so the first round is
	 * archived rather than lost. A failure is reported and not fatal:
	 * the applet still draws, it just does not remember (sec 12).
	 */
	if (!m_feed->open_history(m_history_path)) {
		m_last_error = tr("history: ") + m_feed->history_error();
	}

	/*
	 * The published files first, when a key is known (project.md sec
	 * 15.12), from wherever the settings say they are (sec 16.38.3).
	 */
	m_feed->set_server(bbq_settings::server_public_key(),
	                   bbq_server_routes_from(bbq_settings::server_hosts()));
	m_feed->set_station(station);
	refresh_station_list();

	/*
	 * The forecast point, in the order sec 2.6.7 settled: an explicit
	 * override wins, then the coordinate cached from the station, and
	 * otherwise the station supplies one when it answers.
	 */
	QString point = geocode;
	bool pinned = true;
	if (point.isEmpty()) {
		point = bbq_settings::geocode_override();
	}
	if (point.isEmpty()) {
		/*
		 * The cache, and the only one of the three that belongs to a
		 * station rather than to the configuration -- so it is the only
		 * one that must not survive the station changing.
		 */
		point = bbq_settings::derived_geocode();
		pinned = false;
	}

	if (!point.isEmpty()) {
		const QStringList parts = point.split(QLatin1Char(','));
		if (parts.size() == 2) {
			m_feed->set_geocode(parts.at(0).toDouble(), parts.at(1).toDouble(),
			                    pinned);
		}
	}

	/*
	 * Cached only when the station in use is the CONFIGURED one.
	 *
	 * A --station override that wrote here would file one station's
	 * coordinates against a config naming another, so the next
	 * argument-free run would place the forecast bands at a station it
	 * is not reading -- two places on one axis, which is the whole
	 * thing sec 2.6.7 exists to prevent. An override overrides the run,
	 * not the configuration.
	 */
	const bool configured = station == bbq_settings::station();

	connect(m_feed, &bbq_wu_feed::geocode_derived, this,
	        [configured](double latitude, double longitude) {
		if (!configured) {
			return;
		}

		bbq_settings::set_derived_geocode(latitude, longitude);
	});

	/* Said now that the place is known, and not when the first band lands:
	 * until then, offline, it asked for a place already chosen. */
	refresh_status();

	m_feed->refresh();
	m_feed->start_auto_refresh();

	/*
	 * Asked after the feed is running, not before. A fix only fills the
	 * station list; nothing on screen waits for it, and the program is
	 * fully usable while it is outstanding or if it never arrives.
	 */
	m_locator->locate_once();

	/*
	 * The background fetch, so the home-screen widget follows the
	 * weather while the app is closed (sec 17.7). Here, once the
	 * window's own feed is running and a station is set or about to
	 * be. A no-op off Android; on it, rescheduling the same job
	 * replaces it, so every launch is harmless and is also what puts
	 * the job back after a reboot.
	 */
	bbq_schedule_background_fetch();
	show_power_note(bbq_background_held_back());
}

void bbq_main_window::show_power_note(bool held_back) {
	m_held_back = held_back;
	show_what_is_wanted();
}

void bbq_main_window::follow_scheme() {
	if (m_theme == bbq_theme::automatic && bbq_theme_scheme(m_theme) != m_scheme) {
		apply_theme(m_theme);
	}
}

void bbq_main_window::apply_theme(bbq_theme theme) {
	/*
	 * First, because applying an override makes Qt announce a change,
	 * and follow_scheme() must find the new choice and not the old one.
	 */
	m_theme = theme;
	m_scheme = bbq_theme_scheme(theme);

	/*
	 * The whole application, not only the graph. A dark plot inside a
	 * light window is worse than either, and the controls are what the
	 * eye lands on first on a phone.
	 */
	bbq_theme_apply(theme);
	m_graph->set_theme(theme);

	if (m_theme_box != nullptr) {
		const int index = m_theme_box->findData(
		        QString::fromLatin1(bbq_theme_name(theme)));
		if (index >= 0 && index != m_theme_box->currentIndex()) {
			m_theme_box->setCurrentIndex(index);
		}
	}
}

void bbq_main_window::apply_margins() {
	if (m_root_layout == nullptr) {
		return;
	}

	/*
	 * On mobile the graph runs to the screen edges (sec 10.5).
	 *
	 * A phone screen is narrow enough that a margin either side is not
	 * breathing room, it is lost plot: those pixels are the difference
	 * between reading an evening and squinting at it. The vertical
	 * margins stay, because the verdict above and the controls below
	 * need separating from the plot.
	 */
	const bool edge_to_edge = m_metrics.stack_controls;
	const int base_left = edge_to_edge ? 0 : m_base_margins.left();
	const int base_right = edge_to_edge ? 0 : m_base_margins.right();

	/*
	 * Not the system's bars: Qt keeps a window's contents clear of them
	 * itself, so adding QWindow::safeAreaMargins() here took their height
	 * from the graph a second time (sec 11.3).
	 */
	m_root_layout->setContentsMargins(base_left, m_base_margins.top(),
	                                  base_right, m_base_margins.bottom());
}

void bbq_main_window::set_show_wind(bool show) {
	if (m_wind_box != nullptr) {
		m_wind_box->setChecked(show);
	}

	m_graph->set_show_wind(show);
}

QString bbq_main_window::verification_note(const bbq_composite &composite,
                                           qint64 when_utc, qint64 now_utc) {
	/*
	 * The owner's band, because that is the band the graph drew
	 * (sec 3.18.1).
	 *
	 * This looks up how well a band has done at this lead time, and
	 * with at() it asked about whichever band won the instant -- which
	 * for the next two hours is radar, a band that carries no
	 * temperature and therefore has no temperature record to report.
	 * The note would have described a band the reader is not looking
	 * at, or gone silent for want of one.
	 */
	bbq_reading reading = composite.owner_at(when_utc);
	if (!reading.is_valid()) {
		reading = composite.at(when_utc);
	}

	if (!reading.is_valid() || m_feed->station().isEmpty()) {
		return QString();
	}

	const bbq_band band = reading.series->band();
	const bbq_lead_bucket bucket = bbq_lead_bucket_for(when_utc - now_utc);
	const bbq_history &store = m_feed->history();

	const bbq_verification temperature = store.verification(
	        m_feed->station(), band, QStringLiteral("temperature"), bucket);
	const bbq_brier rain = store.brier(m_feed->station(), band, bucket);

	/*
	 * The verdict's own record (sec 12.20). It is the last thing added
	 * to the store and the first thing a reader actually wants: the
	 * three ingredients say whether the numbers were right, and this
	 * says whether the ANSWER was.
	 */
	const bbq_verification verdict = store.verification(
	        m_feed->station(), band, QStringLiteral("grill"), bucket);

	if (temperature.count == 0 && rain.count == 0 && verdict.count == 0) {
		/*
		 * Said rather than left blank. An empty space reads as "nothing
		 * to report"; the truth is that nothing has been checked yet,
		 * which is a different thing and the normal state of a fresh
		 * install (sec 12.6 -- a forecast is only scored once the hour
		 * it predicted has been observed).
		 *
		 * EXCEPT WHEN IT IS NOT THE TRUTH (sec 16.14).
		 *
		 * The record describes the band and lead of the window being
		 * shown, so an empty answer here means empty AT THAT LEAD. A
		 * store with hundreds of scored samples at other leads said
		 * "none yet" and meant "none for tomorrow afternoon" -- and
		 * "nothing has been checked yet" is exactly the reading the
		 * comment above asks for, which was false.
		 *
		 * Measured on a phone: 500 samples banked and the line claiming
		 * the archive had done nothing. The lead is named when there is
		 * something elsewhere, so the difference between a fresh
		 * install and a lead that has not come round yet is visible.
		 */
		if (store.verified_count(m_feed->station()) > 0) {
			return tr("   record: none at %1 yet")
			        .arg(QString::fromLatin1(bbq_lead_bucket_name(bucket)));
		}

		return tr("   record: none yet");
	}

	QString note = tr("   record: ");
	note += QString::fromLatin1(bbq_band_name(band));
	note += QStringLiteral(" @");
	note += QString::fromLatin1(bbq_lead_bucket_name(bucket));

	if (temperature.count > 0) {
		/*
		 * The SIGN carries the meaning, so it is always shown: a band
		 * that runs warm and one that runs cold are different problems
		 * and "1.2" says neither.
		 */
		/*
		 * The sign is written, not asked for (sec 14.11).
		 *
		 * This passed the '+' as arg()'s fifth parameter, which is the
		 * FILL character -- used only to pad to a field width, and the
		 * width here is zero. So it never appeared, and a warm band
		 * printed "1.2": exactly the string the comment above says
		 * must not be produced. A cold band read correctly throughout,
		 * because its minus comes from the number, which is why
		 * nothing ever looked wrong.
		 */
		const QLatin1Char sign(temperature.bias < 0 ? '-' : '+');
		note += QStringLiteral("  bias %1%2 C")
		                .arg(sign)
		                .arg(qAbs(temperature.bias), 0, 'f', 1);
		note += QStringLiteral(", MAE %1")
		                .arg(temperature.mean_absolute_error, 0, 'f', 1);
	}

	if (rain.count > 0) {
		/*
		 * Skill rather than the raw Brier score. 0.1 is excellent in a
		 * dry climate and poor in a changeable one, and only the
		 * comparison against always-predicting-the-base-rate says which
		 * this is (sec 12.3).
		 *
		 * EXCEPT WHEN IT NEVER RAINED (sec 16.19).
		 *
		 * Skill is measured against always predicting the observed base
		 * rate, and with no rain at all that baseline scores a perfect
		 * zero -- there is nothing to be better than, and the quantity
		 * is undefined rather than bad. skill() answers 0.0 to avoid
		 * dividing by it, which prints as "rain skill 0.00" and reads
		 * as a forecast that is no better than knowing nothing. A band
		 * that correctly said it would stay dry every time earns that
		 * sentence.
		 *
		 * Rare until sec 16.12 started scoring rain through dry spells,
		 * and routine after it, so the case is said instead of scored.
		 */
		if (rain.has_skill()) {
			note += QStringLiteral(", rain skill %1")
			                .arg(rain.skill(), 0, 'f', 2);
		} else {
			note += tr(", no rain in %1").arg(rain.count);
		}
	}

	if (verdict.count > 0) {
		/*
		 * As a tolerance rather than a signed bias. The score runs 0 to
		 * 1 and its sign says which way a recommendation erred, which
		 * is a second question; what the reader wants first is how far
		 * off the answer has been, and a plus-or-minus reads that way
		 * without inviting the other reading.
		 */
		note += QStringLiteral(", verdict %1%2")
		                .arg(QChar(0x00b1))
		                .arg(verdict.mean_absolute_error, 0, 'f', 2);
	}

	note += QStringLiteral(" (n=%1)")
	                .arg(qMax(qMax(temperature.count, rain.count),
	                          verdict.count));

	return note;
}

QString bbq_grill_window_list(const std::vector<bbq_window> &windows,
                              const QTimeZone &zone) {
	QStringList lines;

	for (const bbq_window &window : windows) {
		QDateTime from = QDateTime::fromSecsSinceEpoch(window.start_utc);
		QDateTime to = QDateTime::fromSecsSinceEpoch(window.end_utc);
		if (zone.isValid()) {
			from = QDateTime::fromSecsSinceEpoch(window.start_utc, zone);
			to = QDateTime::fromSecsSinceEpoch(window.end_utc, zone);
		}

		QString line = from.toString(QStringLiteral("ddd HH:mm"));
		line += QStringLiteral(" to ");
		line += to.toString(QStringLiteral("HH:mm"));
		line += QStringLiteral("  (");
		line += QString::number(window.duration_s() / 3600.0, 'f', 1);
		line += QCoreApplication::translate("bbq_main_window",
		                                    " h, score ");

		const QString mean = QString::number(window.score, 'f', 2);
		const QString worst = QString::number(window.worst, 'f', 2);

		line += mean;

		/*
		 * WHERE IT DIPS, WHEN THE DIP IS A DIFFERENT NUMBER
		 * (project.md sec 16.43).
		 *
		 * `worst` was computed by the scorer from the first and read by
		 * nothing -- the same shape as the palette colour no painter
		 * used. It is worth saying rather than deleting, because two
		 * windows with one mean are not one afternoon: 0.70 steady and
		 * 0.70 with a shower through the middle are different plans,
		 * and the mean cannot tell them apart.
		 *
		 * Shown only when it prints DIFFERENTLY from the mean, which
		 * needs no threshold anybody has to justify: a line reading
		 * "score 0.70, dips to 0.70" says nothing twice.
		 */
		if (worst != mean) {
			line += QCoreApplication::translate("bbq_main_window",
			                                    ", dips to ");
			line += worst;
		}

		line += QStringLiteral(")");
		lines.append(line);
	}

	return lines.join(QStringLiteral("\n"));
}

void bbq_main_window::refresh_corrected() {
	/*
	 * Recomputed for whatever the graph is looking at, because the view
	 * decides WHICH instants need a corrected value -- not what the
	 * correction is.
	 *
	 * The distinction is worth the sentence (project.md sec 16.31). The
	 * bias curves come from history.verification over the whole
	 * archive, and an instant's lead time is its own start against when
	 * the forecast was issued; neither moves when somebody scrolls. So
	 * panning re-derives the same numbers for a different set of
	 * instants, and the curve does not change shape under the hand.
	 *
	 * This used to say the correction depends on lead time and lead
	 * time depends on the view, which is the confusion the sentence now
	 * exists to prevent: it reads as licence for a view-dependent
	 * answer, and one of those in bbq_grill_windows cost sec 16.30.1.
	 */
	const qint64 from = m_graph->view_from_utc();
	const qint64 to = from + m_graph->view_span_s();

	m_graph->set_corrected(m_feed->corrected_forecast(from, to));
}

void bbq_main_window::refresh_status() {
	const bbq_composite &composite = m_feed->composite();
	QString text;

	/*
	 * The OLDEST fetch across the bands, not the newest (sec 2.4). A
	 * display showing the newest goes on looking fresh while one band
	 * quietly stops updating, which is the failure this line exists to
	 * make impossible.
	 */
	const qint64 oldest = composite.oldest_fetch_utc();
	if (oldest == 0) {
		text = tr("Never updated");
	} else {
		const QDateTime when = QDateTime::fromSecsSinceEpoch(oldest);
		text = tr("Oldest band fetched ");
		text += when.toString(QStringLiteral("HH:mm:ss"));
	}

	/*
	 * The verdict, recomputed whenever a band lands. Absent rather than
	 * cheerful when nothing qualifies: "no good window" is a useful
	 * answer and inventing a mediocre one to fill the line would not
	 * be.
	 */
	const QTimeZone zone = composite.zone();
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	const bbq_grill_policy &policy = m_graph->grill_policy();
	const std::vector<bbq_window> windows =
	        bbq_grill_windows(composite, zone, now, now + 3 * 24 * 3600, policy);

	if (windows.empty()) {
		m_verdict->setText(no_window_text(now));

		/* Nothing to list, and a stale tooltip from the last refresh
		 * would describe windows this one has just said do not exist. */
		m_verdict->setToolTip(QString());
	} else {
		const bbq_window &best = windows.front();
		QDateTime start = QDateTime::fromSecsSinceEpoch(best.start_utc);
		QDateTime end = QDateTime::fromSecsSinceEpoch(best.end_utc);
		if (zone.isValid()) {
			start = QDateTime::fromSecsSinceEpoch(best.start_utc, zone);
			end = QDateTime::fromSecsSinceEpoch(best.end_utc, zone);
		}

		QString verdict = tr("Best window: ");
		verdict += start.toString(QStringLiteral("ddd HH:mm"));
		verdict += QStringLiteral(" to ");
		verdict += end.toString(QStringLiteral("HH:mm"));
		verdict += QStringLiteral("  (");
		verdict += QString::number(best.duration_s() / 3600.0, 'f', 1);
		verdict += tr(" h, score ");
		verdict += QString::number(best.score, 'f', 2);
		verdict += QStringLiteral(")");

		if (windows.size() > 1) {
			verdict += QStringLiteral("   +");
			verdict += QString::number(windows.size() - 1);
			verdict += tr(" more");

			/*
			 * AND ON A PHONE, WHERE A TOOLTIP CANNOT BE OPENED
			 * (sec 16.44).
			 *
			 * Measured on the device: a 2.6-second hold on this label
			 * changes not one pixel outside the clock. A tooltip needs
			 * a pointer that can rest without pressing, and a touch
			 * screen has no such gesture -- so the list added in
			 * sec 16.42 was reachable on a desktop and nowhere else,
			 * which is not where this program mostly runs.
			 *
			 * Written HERE rather than after the verification note,
			 * beside the count it answers. Appended at the end it came
			 * out under the record line, with a sentence about
			 * forecast accuracy between "+1 more" and the one more.
			 *
			 * The EXTRAS only. The tooltip carries every window because
			 * it covers the label it belongs to; here the summary is on
			 * the line above and repeating it would name the best
			 * window twice.
			 */
			if (m_metrics.detail_must_be_visible) {
				const QStringList lines =
				        bbq_grill_window_list(windows, zone)
				                .split(QLatin1Char('\n'));
				verdict += QStringLiteral("\n");
				verdict += QStringList(lines.mid(1))
				                   .join(QStringLiteral("\n"));
			}
		}

		/*
		 * How well this band has actually done at this lead (sec 12.12).
		 *
		 * The verdict names a window; this says whether the forecast it
		 * came from has earned any trust at that distance. It is the
		 * only question the verification tables were ever collected to
		 * answer, and until now they answered it only to --history.
		 *
		 * The BAND and LEAD are taken from the window itself rather than
		 * chosen: a record for some other band at some other lead would
		 * be a true number about the wrong thing.
		 */
		/*
		 * THE RECORD NOTE ON A LINE OF ITS OWN WHERE THE EXTRAS ARE
		 * (sec 16.44.3).
		 *
		 * It opens with three spaces and no break, and relied on the
		 * label's word wrap to fall onto the next line -- which it did
		 * while the summary filled the one above it. With the extra
		 * windows inserted, the last of them ends mid-line and the note
		 * ran straight on from it: "Mon 18:00 to 20:00 (2.0 h, score
		 * 0.52)   record: hourly @2d ...", one sentence made of two.
		 *
		 * A hard break rather than trusting the wrap again, because
		 * what the wrap does depends on the width, the text and the
		 * font -- none of which this can see, and all of which the next
		 * change will alter.
		 */
		const QString record = verification_note(composite,
		                                         best.start_utc, now);

		if (m_metrics.detail_must_be_visible && !record.isEmpty()) {
			verdict += QStringLiteral("\n");
			verdict += record.trimmed();
		} else {
			verdict += record;
		}

		m_verdict->setText(verdict);

		/*
		 * WHAT "+N MORE" IS ABOUT (project.md sec 16.42).
		 *
		 * The label named one window and counted the rest, and the rest
		 * were reachable only by panning the plot until a shaded band
		 * happened to come into view -- so the sentence promised
		 * something the window could not answer. A count with nothing
		 * behind it is worse than no count: it tells a reader there is
		 * more and does not say where.
		 *
		 * A tooltip rather than a row of its own, because these are the
		 * ANSWERS TO A QUESTION SOMEBODY ASKED rather than something
		 * the glance needs. Sec 3.19.2's rule about the graph applies
		 * to the furniture around it: a second sentence competing for
		 * the same attention makes the first one worse.
		 *
		 * Every window, including the best, so the tooltip is a list
		 * rather than a remainder -- a reader comparing them should not
		 * have to hold the label in their head to know what the rest
		 * are being compared against.
		 */
		m_verdict->setToolTip(bbq_grill_window_list(windows, zone));
	}

	const std::vector<bbq_band> missing = composite.missing_bands();
	if (!missing.empty()) {
		text += tr("   missing: ");
		for (bbq_band band : missing) {
			text += QString::fromLatin1(bbq_band_name(band));
			text += QStringLiteral(" ");
		}
	}

	if (!m_last_error.isEmpty()) {
		/*
		 * A failure the phone caused says so, and where it is allowed
		 * (sec 16.138): the Fold kept mobile data from this app, and all
		 * the line said was the request's error, as if there were no
		 * network. Asked only after a failure, never to guess one.
		 */
		const bbq_network_block blocked = m_network_blocked();
		if (blocked == bbq_network_block::mobile) {
			text += tr("   The phone does not let this app use mobile data: "
			           "Settings, Apps, bbq-predictor, Mobile data.");
		} else if (blocked == bbq_network_block::other) {
			text += tr("   The phone does not let this app use the network: "
			           "Settings, Apps, bbq-predictor.");
		} else {
			text += tr("   last error: ");
			text += m_last_error;
		}
	}

	m_freshness_label->setText(text);

	m_trouble = !m_last_error.isEmpty() ||
	            bbq_fetch_is_stale(oldest, QDateTime::currentSecsSinceEpoch());
	show_what_is_wanted();
}

void bbq_main_window::set_graph_only(bool on) {
	m_graph_only = on;
	show_what_is_wanted();
	if (on) {
		m_graph->setFocus();
		offer_controls();
	} else {
		m_controls_back_timer->stop();
		m_controls_back->hide();
	}
}

/*
 * EVERYTHING BUT THE GRAPH GOES, except that a graph nobody has refreshed
 * must not look healthy (sec 2.4): the status line is there while something
 * is wrong, and only then.
 */
void bbq_main_window::show_what_is_wanted() {
	m_control_scroll->setVisible(!m_graph_only);
	m_verdict->setVisible(!m_graph_only);
	m_freshness_label->setVisible(!m_graph_only || m_trouble);
	m_power_note->setVisible(!m_graph_only && m_held_back &&
	                         !bbq_settings::power_note_declined());
	m_silent_note->setVisible(!m_graph_only && m_silent &&
	                          bbq_settings::kept_silent_station() != m_feed->station());
}

void bbq_main_window::offer_controls() {
	if (!m_graph_only) {
		return;
	}
	m_controls_back->show();
	m_controls_back->raise();
	place_controls_back();

	/* A screen reader cannot find what is not there, and nobody using one
	 * touches the graph to see what comes up. */
	if (QAccessible::isActive()) {
		m_controls_back_timer->stop();
	} else {
		m_controls_back_timer->start();
	}
}

void bbq_main_window::place_controls_back() {
	const int gap = 12;
	m_controls_back->adjustSize();
	const QRect plot = m_graph->geometry();

	/* Over the far end of the axis' foot, clear of every number. */
	m_controls_back->move(plot.right() - m_controls_back->width() - gap,
	                      plot.bottom() - m_controls_back->height() -
	                              2 * m_graph->fontMetrics().height() - gap);
}

void bbq_main_window::keyPressEvent(QKeyEvent *event) {
	const bool leaves = event->key() == Qt::Key_Escape && m_graph_only;
	if (event->key() != Qt::Key_F11 && !leaves) {
		QWidget::keyPressEvent(event);
		return;
	}
	const bool on = !m_graph_only;
	bbq_settings::set_graph_only(on);
	set_graph_only(on);
}

bool bbq_main_window::eventFilter(QObject *watched, QEvent *event) {
	if (watched == m_graph) {
		switch (event->type()) {
		case QEvent::MouseMove:
		case QEvent::MouseButtonPress:
		case QEvent::TouchBegin:
			offer_controls();
			break;
		case QEvent::Resize:
		case QEvent::Move:
			place_controls_back();
			break;
		default:
			break;
		}
	}
	return QWidget::eventFilter(watched, event);
}

void bbq_main_window::toggle_visibility() {
	if (isVisible()) {
		hide();
		return;
	}

	show();
	raise();
	activateWindow();
}

/*
 * As far ahead as anything was forecast, and no further (sec 7.5.1). With
 * nothing fetched this promised three days without grilling.
 */
QString bbq_main_window::no_window_text(qint64 now_utc) const {
	const qint64 ahead_s = m_feed->composite().end_utc() - now_utc;
	const int hours = static_cast<int>(ahead_s / 3600);
	if (hours < 1) {
		return m_feed->station().isEmpty() && !m_feed->has_geocode()
		               ? tr("Choose a place first: press Find... and type a town.")
		               : tr("No forecast yet.");
	}
	if (hours < 3 * 24 - 1) {
		return tr("No grilling window in the next %1 h.").arg(hours);
	}
	return tr("No grilling window in the next three days.");
}

/*
 * ONE PLACE, NOT TWO (sec 14.2.2). The forecast used to move to the place
 * named while the thermometer stayed with the station watched before, and
 * the one was then scored against the other. Nothing was saved either.
 */
/*
 * Half of this program is the station: the measured curve, the reading now,
 * and the scoring that corrects the forecast. One that stops reporting takes
 * all three and leaves a graph that looks whole (sec 14.13).
 */
void bbq_main_window::judge_station() {
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	const QString station = m_feed->station();
	const bbq_history &store = m_feed->history();
	const auto arrived = [this](bbq_band band) {
		const bbq_series *series = m_feed->composite().band(band);
		return series != nullptr && !series->is_empty();
	};

	/* The archive is asked and not the observed band, which may hold an old
	 * day the view was moved to. No forecast either is the network, and
	 * says nothing of the station; while stations near a place are still
	 * being tried, the answer is not in. */
	const bool silent =
	        !station.isEmpty() && m_candidates.empty() && !m_place.has_value() &&
	        store.is_open() && !arrived(bbq_band::current) &&
	        (arrived(bbq_band::nowcast) || arrived(bbq_band::hourly)) &&
	        store.newest_observation(station, now - station_silent_s, now + 3600) == 0;

	if (silent) {
		const qint64 last = store.newest_observation(station, 0, now);
		const QString since =
		        last == 0 ? tr("%1 reports nothing.").arg(station)
		                  : tr("%1 has reported nothing since %2.")
		                            .arg(station, QDateTime::fromSecsSinceEpoch(last).toString(
		                                                  QStringLiteral("d MMM yyyy")));
		m_silent_text->setText(
		        since + QLatin1Char(' ') +
		        tr("The graph is forecasts alone, and nothing checks them against the weather.") +
		        (m_none_near ? QLatin1Char(' ') + tr("The nearest others do not answer either.")
		                     : QString()));
		if (!m_silent) {
			qInfo("bbq-predictor: %s gave no reading while the forecast arrived, and its "
			      "newest in the archive is from %s",
			      qUtf8Printable(station),
			      last == 0 ? "never"
			                : qUtf8Printable(QDateTime::fromSecsSinceEpoch(last).toString(
			                          Qt::ISODate)));
		}
	}
	if (silent != m_silent) {
		m_silent = silent;
		show_what_is_wanted();
	}
}

/* The nearest to the silent one that answers, by the way Find takes to a
 * town: the silent one is tried first and passed over (sec 14.2.2). */
void bbq_main_window::find_another_station() {
	for (const bbq_station &one : m_feed->stations()) {
		if (one.id == m_feed->station() && (one.latitude != 0.0 || one.longitude != 0.0)) {
			m_place = wanted_place{one.latitude, one.longitude, one.id};
			m_feed->discover_stations_at(one.latitude, one.longitude);
			return;
		}
	}

	/* Typed in, and it never said where it is. */
	m_find_button->click();
}

void bbq_main_window::settle_place() {
	if (!m_place.has_value()) {
		judge_candidate();
		return;
	}

	const wanted_place place = *m_place;
	m_place.reset();

	m_candidates = m_feed->stations_near(place.latitude, place.longitude);
	if (m_candidates.size() > stations_tried) {
		m_candidates.resize(stations_tried);
	}
	if (!m_candidates.empty()) {
		try_candidate(0);
		return;
	}

	if (place.name.isEmpty()) {
		return;
	}

	if (m_feed->station().isEmpty()) {
		/* A forecast with no thermometer, for as long as the program
		 * runs, is better than neither. */
		m_last_error.clear();
		m_feed->set_geocode(place.latitude, place.longitude, false);
		m_feed->refresh();
	} else {
		m_last_error = tr("no station near %1").arg(place.name);
	}
	refresh_status();
}

void bbq_main_window::try_candidate(size_t index) {
	m_candidate = index;
	const bbq_station &one = m_candidates.at(index);
	if (one.id == m_feed->station()) {
		judge_candidate();
		return;
	}

	/* Not pinned, or watch_station would keep the forecast wherever
	 * --geocode or the configuration had put it. */
	m_feed->set_geocode(one.latitude, one.longitude, false);
	watch_station(one.id);
}

void bbq_main_window::judge_candidate() {
	if (m_candidates.empty()) {
		return;
	}

	/* Somebody has chosen for themselves meanwhile. */
	if (m_candidates.at(m_candidate).id != m_feed->station()) {
		m_candidates.clear();
		return;
	}

	const auto arrived = [this](bbq_band band) {
		const bbq_series *series = m_feed->composite().band(band);
		return series != nullptr && !series->is_empty();
	};
	if (arrived(bbq_band::observed) || arrived(bbq_band::current)) {
		m_candidates.clear();
		return;
	}
	/* Nothing from anybody is the network, and says nothing of the
	 * station. The next round is asked the same. */
	if (!arrived(bbq_band::nowcast) && !arrived(bbq_band::hourly)) {
		return;
	}

	if (m_candidate + 1 < m_candidates.size()) {
		try_candidate(m_candidate + 1);
		return;
	}

	/* None answers, so the nearest, whose forecast is the best of them. */
	const bbq_station nearest = m_candidates.front();
	m_candidates.clear();
	if (nearest.id != m_feed->station()) {
		m_feed->set_geocode(nearest.latitude, nearest.longitude, false);
		watch_station(nearest.id);
	}
	m_none_near = true;
}

void bbq_main_window::watch_station(const QString &id) {
	QString wanted = id.trimmed();

	/*
	 * A LABEL IS NOT AN ID (sec 14.2.1).
	 *
	 * The list shows "ISTOCK877  4.0 km" because the distance is what
	 * makes one of ten choosable. That string is what the editable field
	 * hands back when somebody clicks into it and presses enter, so
	 * committing the field stored the label as the station -- and the
	 * next fetch asked Weather Underground for a station called
	 * "ISTOCK767  0.3 km". Measured on the device: the settings file
	 * came back holding exactly that.
	 *
	 * Resolved against the list rather than parsed. Splitting on the
	 * spaces would work until a station id contains one.
	 */
	const int listed = m_station_box->findText(wanted);
	if (listed >= 0) {
		const QString behind = m_station_box->itemData(listed).toString();
		if (!behind.isEmpty()) {
			wanted = behind;
		}
	}

	/*
	 * Compared against what the FEED is reading, for the same reason.
	 * Against the configuration, a run under --station would treat
	 * choosing the configured station as a no-op -- the one selection
	 * that actually needs to move the feed, since that is where the two
	 * disagree.
	 */
	if (wanted == m_feed->station()) {
		return;
	}

	bbq_settings::set_station(wanted);

	/*
	 * AND THE OLD STATION'S COMPLAINT GOES WITH ITS DATA (sec 14.8.2).
	 *
	 * set_station drops every band that described the previous station
	 * or the coordinate derived from it. This line is the same fact
	 * displayed: "hourly: Connection refused" is about a fetch for
	 * somewhere the reader has just navigated away from, and leaving it
	 * up reports a fault in the station now being watched.
	 *
	 * It does not weaken what the message exists for. A band that fails
	 * must not fail invisibly, and this one had already been shown --
	 * what it must not do is outlive the thing it was about.
	 */
	m_last_error.clear();

	m_feed->set_station(wanted);
	m_silent = false;
	m_none_near = false;
	show_what_is_wanted();

	/*
	 * Its own position, where discovery gave one, rather than waiting for
	 * its first reading to say: a station that has gone quiet never does,
	 * and the place would have no forecast either.
	 */
	if (!m_feed->has_geocode()) {
		for (const bbq_station &one : m_feed->stations()) {
			if (one.id == wanted && (one.latitude != 0.0 || one.longitude != 0.0)) {
				m_feed->set_geocode(one.latitude, one.longitude, false);
				bbq_settings::set_derived_geocode(one.latitude, one.longitude);
				break;
			}
		}
	}

	/*
	 * PUSH THE EMPTIED COMPOSITE, or none of the above is visible
	 * (sec 14.8.3).
	 *
	 * set_station drops every band belonging to the old station, and
	 * the graph holds a COPY -- set_composite takes one by value. So
	 * the model was correct and the screen was not: the graph went on
	 * drawing the previous station's curves until something else
	 * happened to push a composite through, which is `updated` on a
	 * successful fetch, or a view change. Where the fetch fails, which
	 * is the case the drop exists for, neither ever comes.
	 *
	 * The refresh below usually hides it by succeeding a second later.
	 * That is what made a fix of the model alone look like a fix.
	 */
	m_graph->set_composite(m_feed->composite());
	refresh_corrected();
	refresh_status();

	m_feed->refresh();
	refresh_station_list();
}

QDialog *bbq_main_window::make_pin_dialog() {
	QDialog *dialog = new QDialog(this);
	dialog->setWindowTitle(tr("Pinned stations"));

	QLabel *about = new QLabel(
	        tr("A pinned station keeps its history fetched, so its "
	           "forecasts are scored while another is watched. Each pin "
	           "costs requests."),
	        dialog);
	about->setWordWrap(true);

	QListWidget *list = new QListWidget(dialog);
	list->setAccessibleName(tr("Stations"));
	for (const bbq_station &one : m_feed->stations()) {
		QString label = one.id;
		if (one.distance_km >= 0.0) {
			label += QStringLiteral("  ");
			label += bbq_describe_distance(one.distance_km);
		}
		QListWidgetItem *item = new QListWidgetItem(label, list);
		item->setData(Qt::UserRole, one.id);
		item->setData(Qt::UserRole + 1, one.pinned);
		item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
		item->setCheckState(one.pinned ? Qt::Checked : Qt::Unchecked);
	}

	/*
	 * A screen reader's double tap selects a row and does not reach its
	 * tick (sec 11.19). Cleared after, or the second tap on a row, which
	 * takes the tick away again, would find it selected already.
	 */
	const auto turned = std::make_shared<bool>(false);
	const auto turn = [turned](QListWidgetItem *item) {
		item->setCheckState(item->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
		*turned = false;
	};
	qtkit_choose_by_screen_reader(list, [list, turn](const QModelIndex &at) {
		turn(list->item(at.row()));
		list->clearSelection();
	});

	/*
	 * The tick alone is a few millimetres, so under a finger the whole row
	 * is one. Unless the tick was what it hit, which the list has turned by
	 * the time it says clicked. Not by the state at the press: the second
	 * of two quick taps is a double click and says no press.
	 */
	if (qtkit_finger()) {
		connect(list, &QListWidget::itemChanged, list, [turned]() { *turned = true; });
		connect(list, &QListWidget::itemClicked, list, [turned, turn](QListWidgetItem *item) {
			if (!*turned) {
				turn(item);
			}
			*turned = false;
		});
	}

	QDialogButtonBox *buttons = new QDialogButtonBox(
	        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
	connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);

	/* Only what changed is written: an untouched OK touches nothing. */
	connect(dialog, &QDialog::accepted, this, [this, list]() {
		bool changed = false;
		for (int i = 0; i < list->count(); ++i) {
			const QListWidgetItem *item = list->item(i);
			const bool want = item->checkState() == Qt::Checked;
			if (want != item->data(Qt::UserRole + 1).toBool()) {
				m_feed->history().set_station_pinned(
				        item->data(Qt::UserRole).toString(), want);
				changed = true;
			}
		}
		if (changed) {
			refresh_station_list();
		}
	});

	QVBoxLayout *layout = new QVBoxLayout(dialog);
	layout->addWidget(about);
	layout->addWidget(list, 1);
	layout->addWidget(buttons);
	return dialog;
}

namespace {

/*
 * How one choice is asked: its words, its unit, and the values offered.
 * Steps a cook would tell apart, not every number: one degree, half a
 * millimetre of rain, five km/h of wind, an hour.
 */
struct grill_question {
	bbq_grill_choice choice;
	const char *label;
	const char *unit;
	int decimals;
	std::vector<double> values;
};

std::vector<double> stepped(double from, double to, double step) {
	std::vector<double> values;
	for (double v = from; v <= to + step / 2; v += step) {
		values.push_back(v);
	}
	return values;
}

const std::vector<grill_question> &grill_questions() {
	static const std::vector<grill_question> questions = {
		{bbq_grill_choice::warm_enough,
			QT_TRANSLATE_NOOP("bbq_main_window", "Warm enough at"), " C", 0,
			stepped(10, 35, 1)},
		{bbq_grill_choice::too_cold, QT_TRANSLATE_NOOP("bbq_main_window", "Too cold at"),
			" C", 0, stepped(-10, 20, 1)},
		{bbq_grill_choice::rain_ruins,
			QT_TRANSLATE_NOOP("bbq_main_window", "Rain that ruins it"), " mm/h", 1,
			{0.5, 1.0, 1.5, 2.0, 3.0, 4.0, 5.0, 7.0, 10.0}},
		{bbq_grill_choice::wind_fine,
			QT_TRANSLATE_NOOP("bbq_main_window", "Wind that does no harm"), " km/h", 0,
			stepped(0, 40, 5)},
		{bbq_grill_choice::wind_ruins,
			QT_TRANSLATE_NOOP("bbq_main_window", "Wind that ruins it"), " km/h", 0,
			stepped(15, 80, 5)},
		{bbq_grill_choice::best_from,
			QT_TRANSLATE_NOOP("bbq_main_window", "Best hours from"), ":00", 0,
			stepped(0, 23, 1)},
		{bbq_grill_choice::best_through,
			QT_TRANSLATE_NOOP("bbq_main_window", "Best hours through"), ":59", 0,
			stepped(0, 23, 1)},
		{bbq_grill_choice::shortest,
			QT_TRANSLATE_NOOP("bbq_main_window", "Shortest window"), " h", 1,
			{1.0, 1.5, 2.0, 2.5, 3.0, 4.0, 5.0, 6.0}},
	};
	return questions;
}

QString said_as(const grill_question &question, double value) {
	QString number = QString::number(value, 'f', question.decimals);
	if (question.unit[0] == ':' && number.size() < 2) {
		number.prepend(QLatin1Char('0'));
	}
	return number + QString::fromLatin1(question.unit);
}

} // namespace

/*
 * WHAT MAKES A GOOD AFTERNOON, ONE COOK'S AT A TIME (sec 7.6).
 *
 * Drop-downs, as every setting here is, and for the same two reasons:
 * a finger can hit a list's rows where a spin box's arrows are a few
 * millimetres, and the first entry can be "Default (25 C)" -- following
 * the build -- where a spin box stepping up from its default starts at
 * the bottom of its range. Each is a choice or nothing (sec 3.11.7), and
 * only what changed is written, so an untouched OK writes nothing;
 * Restore Defaults puts every one back to following, and OK makes it so.
 */
namespace {

/* As large as what is in it where there is room, and scrolled down where
 * there is not; never across. */
class form_scroll : public QScrollArea {
public:
	explicit form_scroll(QWidget *parent) : QScrollArea(parent) {
		setWidgetResizable(true);
		setFrameShape(QFrame::NoFrame);
		setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		qtkit_scroll_by_finger(this);
	}

	QSize sizeHint() const override {
		return widget() != nullptr ? widget()->sizeHint() : QScrollArea::sizeHint();
	}

	QSize minimumSizeHint() const override {
		const int bar = verticalScrollBar()->sizeHint().width();
		const int across = widget() != nullptr ? widget()->minimumSizeHint().width() : 0;
		return QSize(across + bar, fontMetrics().height() * 4);
	}
};

} // namespace

QDialog *bbq_main_window::make_grill_dialog() {
	QDialog *dialog = new QDialog(this);
	dialog->setWindowTitle(tr("Grilling weather"));

	QLabel *about = new QLabel(
	        tr("What a good grilling window is to you. The windows shaded on "
	           "the graph and the best one named above it follow these."),
	        dialog);
	about->setWordWrap(true);

	const bbq_grill_policy built_in;
	QFormLayout *form = new QFormLayout();
	std::vector<QComboBox *> boxes;

	for (const grill_question &question : grill_questions()) {
		QComboBox *box = new qtkit_combo_box(dialog);
		const QString label = tr(question.label);
		box->addItem(tr("Default (%1)").arg(said_as(
		                     question, bbq_grill_choice_value(built_in, question.choice))),
		             QVariant());
		for (double value : question.values) {
			box->addItem(said_as(question, value), value);
		}

		/* A value chosen elsewhere, or offered by an older build, is kept. */
		const std::optional<double> chosen_value = bbq_settings::grill_choice(question.choice);
		if (chosen_value) {
			int at = -1;
			for (int i = 1; i < box->count() && at < 0; ++i) {
				if (qFuzzyCompare(box->itemData(i).toDouble() + 1.0, *chosen_value + 1.0)) {
					at = i;
				}
			}
			if (at < 0) {
				box->addItem(said_as(question, *chosen_value), *chosen_value);
				at = box->count() - 1;
			}
			box->setCurrentIndex(at);
		}
		/* Named as the window's drop-downs are (sec 16.128, 16.133): the
		 * label is the box's buddy, and Android, which reads no buddy,
		 * hears it as the description, "Default (25 C), Warm enough at". */
		QLabel *named = new QLabel(label, dialog);
		named->setBuddy(box);
#ifdef Q_OS_ANDROID
		bbq_describe_by_label(box, label);
#endif
		form->addRow(named, box);
		boxes.push_back(box);
	}

	QDialogButtonBox *buttons = new QDialogButtonBox(
	        QDialogButtonBox::Ok | QDialogButtonBox::Cancel |
	                QDialogButtonBox::RestoreDefaults,
	        dialog);
	connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
	connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, dialog,
	        [boxes]() {
		        for (QComboBox *box : boxes) {
			        box->setCurrentIndex(0);
		        }
	        });

	connect(dialog, &QDialog::accepted, this, [this, boxes]() {
		bool changed = false;
		for (std::size_t i = 0; i < boxes.size(); ++i) {
			const bbq_grill_choice choice = grill_questions()[i].choice;
			const QVariant data = boxes[i]->currentData();
			const std::optional<double> want =
			        data.isValid() ? std::optional<double>(data.toDouble()) : std::nullopt;
			if (want != bbq_settings::grill_choice(choice)) {
				bbq_settings::set_grill_choice(choice, want);
				changed = true;
			}
		}
		if (changed) {
			m_graph->set_grill_policy(bbq_settings::grill_policy());
			refresh_status();
		}
	});

	/*
	 * A field goes under its label where both do not fit, and what is then
	 * taller than the screen scrolls between the text and the buttons: with
	 * a phone's text at twice its size OK was past the edge (sec 11.21).
	 */
	form->setRowWrapPolicy(QFormLayout::WrapLongRows);
	form->setContentsMargins(0, 0, 0, 0);
	QWidget *questions = new QWidget;
	questions->setLayout(form);
	form_scroll *scroll = new form_scroll(dialog);
	scroll->setWidget(questions);

	QVBoxLayout *layout = new QVBoxLayout(dialog);
	layout->addWidget(about);
	layout->addWidget(scroll, 1);
	layout->addWidget(buttons);

	const QSize room = m_layout == bbq_layout::mobile
	                           ? window()->size()
	                           : screen()->availableGeometry().size();
	const QMargins round = layout->contentsMargins();
	if (buttons->sizeHint().width() + round.left() + round.right() > room.width()) {
		buttons->setOrientation(Qt::Vertical);
	}
	const int wide = qMin(dialog->sizeHint().width(), room.width());
	dialog->resize(wide, qMin(layout->hasHeightForWidth() ? layout->totalHeightForWidth(wide)
	                                                      : dialog->sizeHint().height(),
	                          room.height()));
	return dialog;
}

void bbq_main_window::refresh_station_list() {
	if (m_station_box == nullptr) {
		return;
	}

	/*
	 * THE STATION IN USE, not the configured one (sec 14.12).
	 *
	 * --station overrides the configuration for a run and deliberately
	 * does not write to it, so the two disagree exactly when somebody
	 * is trying a station out. Selecting the configured one then names
	 * a station the program is not reading, with every number beside it
	 * coming from another -- the two-places-on-one-axis failure of sec
	 * 2.6.7, in the control whose whole job is to say which place.
	 *
	 * They are the same string on every ordinary run.
	 */
	const QString watched = m_feed->station();

	/*
	 * Rebuilt wholesale rather than patched. The list is short, it
	 * changes only when discovery runs or a pin is toggled, and a
	 * partial update is how a control ends up disagreeing with the
	 * thing it describes -- which this project has already paid for
	 * twice (sec 3.11.5).
	 */
	const QSignalBlocker quiet(m_station_box);
	m_station_box->clear();

	const std::vector<bbq_station> known = m_feed->stations();
	bool watched_listed = false;

	for (const bbq_station &one : known) {
		/*
		 * Pinned ones are MARKED, because pinning is what spends
		 * requests and a cost the reader cannot see is one they did not
		 * choose. Bold as well as bulleted: the bullet survives a
		 * narrow screen, the weight survives a glance.
		 */
		QString label = one.pinned ? QStringLiteral("* ") : QString();
		label += one.id;

		if (one.distance_km >= 0.0) {
			label += QStringLiteral("  ");
			label += bbq_describe_distance(one.distance_km);
		}

		m_station_box->addItem(label, one.id);

		if (one.pinned) {
			QFont marked = m_station_box->font();
			marked.setBold(true);
			m_station_box->setItemData(m_station_box->count() - 1, marked,
			                           Qt::FontRole);
		}

		if (one.id == watched) {
			m_station_box->setCurrentIndex(m_station_box->count() - 1);
			watched_listed = true;
		}
	}

	/* Nothing watched, so none is shown as though it were. */
	if (watched.isEmpty()) {
		m_station_box->setCurrentIndex(-1);
		if (!known.empty()) {
			m_station_box->lineEdit()->setPlaceholderText(tr("choose a station"));
		}
	}

	/*
	 * A station being watched that discovery has never seen still has
	 * to show. It is the ordinary case on a fresh install, where the id
	 * came from a setting or the command line.
	 */
	if (!watched.isEmpty() && !watched_listed) {
		m_station_box->addItem(watched, watched);
		m_station_box->setCurrentIndex(m_station_box->count() - 1);
	}

	if (m_pin_box != nullptr) {
		const QSignalBlocker still(m_pin_box);
		bool pinned = false;

		for (const bbq_station &one : known) {
			if (one.id == watched) {
				pinned = one.pinned;
			}
		}

		m_pin_box->setChecked(pinned);
		m_pin_box->setEnabled(!watched.isEmpty());
	}
}
