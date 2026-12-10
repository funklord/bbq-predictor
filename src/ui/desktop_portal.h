#ifndef BBQ_UI_DESKTOP_PORTAL_H
#define BBQ_UI_DESKTOP_PORTAL_H

#include <QObject>

class QDBusVariant;

/*
 * The freedesktop portal's dark or light, tier 2 of the dark-desktop rule
 * (project.md sec 3.8.4), for a desktop Qt is not integrated with: sway,
 * Xfce, LXQt. Keeps the answer where bbq_theme_scheme()
 * finds it, and says when there is one or it changed.
 *
 * NEVER WAITED FOR. A portal is started by being asked, and a slow or
 * broken one would otherwise hold the window back by up to D-Bus's 25
 * seconds. The window opens on what is known and changes when told.
 *
 * Asks only where a session bus is named, since asking with none starts
 * one that nothing stops. One per application, made before the window.
 * Not on Android, which has no portal.
 */
class bbq_desktop_portal : public QObject {
	Q_OBJECT

public:
	explicit bbq_desktop_portal(QObject *parent = nullptr);

signals:
	void scheme_changed();

private slots:
	void setting_changed(const QString &space, const QString &key,
	                     const QDBusVariant &value);

private:
	void ask();
};

#endif
