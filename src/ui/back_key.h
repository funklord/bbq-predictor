#ifndef BBQ_UI_BACK_KEY_H
#define BBQ_UI_BACK_KEY_H

#include <QDeadlineTimer>
#include <QObject>

/*
 * Android's Back closes what is open over the window -- a drop-down, a
 * dialog -- and leaves the app only when nothing is (project.md sec 11.17).
 *
 * Qt Widgets does nothing with the key, and Qt sends the app to the
 * background for a Back nobody took, with the dialog still open in it.
 *
 * Put on the application, so that it sees the key before whatever has the
 * focus does.
 */
class bbq_back_key : public QObject {
	Q_OBJECT

public:
	explicit bbq_back_key(QObject *parent = nullptr);

	bool eventFilter(QObject *watched, QEvent *event) override;

#ifdef Q_OS_ANDROID
	/* Has Android give Back to this, and not to Qt, which waits for the
	 * answer and can freeze the app doing it. */
	static void take_from_android();
#endif

signals:
	/* Nothing was open, so this Back was for the app itself. */
	void leave_requested();

private:
	bool pressed();
	void watch_touch(QObject *watched, QEvent *event);
	void keep_focus_in_dialog();

	/* Whether the last press closed something, for its repeats and its
	 * release. Not a press still held: closing a drop-down moves the focus,
	 * and the release may then never come. */
	bool m_ours = false;

	/* A Back swipe begins as a finger on the app, and that alone closes a
	 * drop-down. The Back that follows has already done its work, until
	 * this runs out. */
	bool m_touching = false;
	QDeadlineTimer m_spent;
};

#endif
