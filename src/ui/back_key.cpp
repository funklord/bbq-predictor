#include "back_key.h"

#include <QApplication>
#include <QDialog>
#include <QKeyEvent>
#include <QWindow>

#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>

#include <qpa/qwindowsysteminterface.h>
#endif

/*
 * How long a swipe's Back may take after its finger closed a drop-down:
 * 130 ms measured for a quick one, and a slow one is held at the edge while
 * looking. Where Android says the finger was lifted, as it does for one
 * swipe in seven (beerssh, 2026-12-11), it is there within 150 ms, and a
 * shorter wait keeps the tap that picks an entry from swallowing the next
 * Back.
 */
static constexpr int swipe_ms = 1500;
static constexpr int swipe_lifted_ms = 400;

bbq_back_key::bbq_back_key(QObject *parent) : QObject(parent) {
	/* Queued: the focus is still being moved when this is said. */
	connect(qGuiApp, &QGuiApplication::focusWindowChanged, this,
	        &bbq_back_key::keep_focus_in_dialog, Qt::QueuedConnection);
}

bool bbq_back_key::eventFilter(QObject *watched, QEvent *event) {
	const QEvent::Type type = event->type();
	if (type != QEvent::KeyPress && type != QEvent::KeyRelease) {
		if (watched->isWindowType()) {
			watch_touch(watched, event);
		}
		return QObject::eventFilter(watched, event);
	}
	/* Once, at the window: from there the same event is offered to one
	 * widget after another. */
	if (static_cast<QKeyEvent *>(event)->key() != Qt::Key_Back || !watched->isWindowType()) {
		return QObject::eventFilter(watched, event);
	}

	if (type == QEvent::KeyPress && !static_cast<QKeyEvent *>(event)->isAutoRepeat()) {
		m_ours = pressed();
		if (!m_ours) {
			emit leave_requested();
		}
	}
	event->setAccepted(m_ours);
	return m_ours;
}

/* Whether this Back was for something over the window. */
bool bbq_back_key::pressed() {
	const bool spent = !m_spent.hasExpired();
	m_spent = QDeadlineTimer();
	m_touching = false; /* that touch is over, whatever Android said of it */
	if (spent) {
		return true;
	}
	if (QWidget *popup = QApplication::activePopupWidget()) {
		popup->close();
		return true;
	}
	QWidget *modal = QApplication::activeModalWidget();
	if (QDialog *dialog = qobject_cast<QDialog *>(modal)) {
		dialog->reject(); /* what Cancel does */
		return true;
	}
	return modal != nullptr && modal->close();
}

void bbq_back_key::watch_touch(QObject *watched, QEvent *event) {
	switch (event->type()) {
	case QEvent::TouchBegin:
		m_touching = true;
		m_spent = QDeadlineTimer();
		break;
	case QEvent::Hide:
		if (m_touching && static_cast<QWindow *>(watched)->type() == Qt::Popup) {
			m_spent = QDeadlineTimer(swipe_ms);
		}
		break;
	case QEvent::TouchEnd:
	case QEvent::TouchCancel:
		m_touching = false;
		if (!m_spent.hasExpired()) {
			m_spent = QDeadlineTimer(event->type() == QEvent::TouchEnd ? swipe_lifted_ms
			                                                          : swipe_ms);
		}
		break;
	default:
		break;
	}
}

/*
 * A finger put down beside a dialog gives Android's focus to the window
 * behind it, and Qt then offers the keys to that window, finds it blocked
 * and drops them, so a swipe left the app.
 */
void bbq_back_key::keep_focus_in_dialog() {
	QWidget *modal = QApplication::activeModalWidget();
	const QWindow *focus = QGuiApplication::focusWindow();
	if (modal != nullptr && focus != nullptr && focus != modal->windowHandle() &&
	    QApplication::activePopupWidget() == nullptr) {
		modal->activateWindow();
	}
}

#ifdef Q_OS_ANDROID

/*
 * On Android's own thread. Queued among the touches that came before it,
 * and not waited for: see BackKey.java.
 */
static void back_pressed(JNIEnv *, jclass) {
	for (const QEvent::Type type : {QEvent::KeyPress, QEvent::KeyRelease}) {
		QWindowSystemInterface::handleKeyEvent<QWindowSystemInterface::AsynchronousDelivery>(
		        nullptr, type, Qt::Key_Back, Qt::NoModifier);
	}
}

void bbq_back_key::take_from_android() {
	const char *const class_name = "se/vibes/bbq_predictor/BackKey";
	const JNINativeMethod methods[] = {
		{"pressed", "()V", reinterpret_cast<void *>(back_pressed)},
	};
	QJniEnvironment env;
	if (!env.registerNativeMethods(class_name, methods, 1)) {
		qWarning("bbq-predictor: Back is left to Qt");
		return;
	}
	QJniObject::callStaticMethod<void>(class_name, "take", "(Landroid/content/Context;)V",
	                                   QNativeInterface::QAndroidApplication::context()
	                                           .object());
}

#endif
