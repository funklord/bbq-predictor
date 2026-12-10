#include "ui/desktop_portal.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>

#include "ui/theme.h"

bbq_desktop_portal::bbq_desktop_portal(QObject *parent) : QObject(parent) {
	if (qEnvironmentVariableIsEmpty("DBUS_SESSION_BUS_ADDRESS")) {
		return;
	}

	ask();
	QDBusConnection::sessionBus().connect(
	        QStringLiteral("org.freedesktop.portal.Desktop"),
	        QStringLiteral("/org/freedesktop/portal/desktop"),
	        QStringLiteral("org.freedesktop.portal.Settings"),
	        QStringLiteral("SettingChanged"), this,
	        SLOT(setting_changed(QString, QString, QDBusVariant)));
}

void bbq_desktop_portal::ask() {
	QDBusMessage question = QDBusMessage::createMethodCall(
	        QStringLiteral("org.freedesktop.portal.Desktop"),
	        QStringLiteral("/org/freedesktop/portal/desktop"),
	        QStringLiteral("org.freedesktop.portal.Settings"), QStringLiteral("Read"));
	question << QStringLiteral("org.freedesktop.appearance")
	         << QStringLiteral("color-scheme");

	auto *call = new QDBusPendingCallWatcher(
	        QDBusConnection::sessionBus().asyncCall(question), this);
	connect(call, &QDBusPendingCallWatcher::finished, this, [this, call]() {
		call->deleteLater();
		const QDBusPendingReply<QDBusVariant> reply = *call;
		if (reply.isError()) {
			return;
		}

		/* The portal wraps the value twice: a variant holding a variant. */
		QVariant value = reply.value().variant();
		if (value.canConvert<QDBusVariant>()) {
			value = value.value<QDBusVariant>().variant();
		}

		/* 1 and 2 are answers; 0 is "no preference": the files are asked. */
		const uint said = value.toUInt();
		bbq_theme_set_portal_scheme(said == 1   ? Qt::ColorScheme::Dark
		                            : said == 2 ? Qt::ColorScheme::Light
		                                        : Qt::ColorScheme::Unknown);
		emit scheme_changed();
	});
}

void bbq_desktop_portal::setting_changed(const QString &space, const QString &key,
                                         const QDBusVariant &value) {
	Q_UNUSED(value);
	if (space == QStringLiteral("org.freedesktop.appearance") &&
	    key == QStringLiteral("color-scheme")) {
		ask();
	}
}
