#include "back_key.h"

#include <QApplication>
#include <QDialog>
#include <QKeyEvent>
#include <QWindow>

/* How long after the finger was taken the Back may come: 130 ms measured
 * for a quick swipe, and a slow one is held at the edge while looking. */
static constexpr qint64 swipe_ms = 1500;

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
	if (static_cast<QKeyEvent *>(event)->key() != Qt::Key_Back) {
		return QObject::eventFilter(watched, event);
	}

	bool ours = m_held;
	if (type == QEvent::KeyRelease) {
		m_held = false;
	} else if (!ours) {
		ours = m_held = pressed();
	}
	event->setAccepted(ours);
	return ours;
}

/* Whether this Back was for something over the window. */
bool bbq_back_key::pressed() {
	const bool spent = m_spent.isValid() && m_spent.elapsed() < swipe_ms;
	m_spent.invalidate();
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
	case QEvent::TouchEnd:
		m_touching = event->type() == QEvent::TouchBegin;
		m_touch_closed = false;
		m_spent.invalidate();
		break;
	case QEvent::Hide:
		if (m_touching && static_cast<QWindow *>(watched)->type() == Qt::Popup) {
			m_touch_closed = true;
		}
		break;
	case QEvent::TouchCancel:
		m_touching = false;
		if (m_touch_closed) {
			m_touch_closed = false;
			m_spent.start();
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
