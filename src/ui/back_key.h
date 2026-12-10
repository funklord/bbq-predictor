#ifndef BBQ_UI_BACK_KEY_H
#define BBQ_UI_BACK_KEY_H

#include <QElapsedTimer>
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

private:
	bool pressed();
	void watch_touch(QObject *watched, QEvent *event);
	void keep_focus_in_dialog();

	/* The press that closed something, not yet let go of. Android can send
	 * one Back twice, press, press, release, release, and the second would
	 * close the next thing or leave the app. */
	bool m_held = false;

	/* A Back swipe begins as a finger on the app, and that alone closes a
	 * drop-down. The finger is then taken away, as no other is, and the
	 * Back that follows has already done its work. */
	bool m_touching = false;
	bool m_touch_closed = false;
	QElapsedTimer m_spent;
};

#endif
