#include <QApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusVariant>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <QThread>

#include <atomic>

#include "ui/desktop_portal.h"
#include "ui/theme.h"

/* What the portal answers: 1 dark, 2 light, 0 no preference. */
static std::atomic<uint> answer{0};

/* A settings portal with one setting in it. */
class played_portal : public QObject {
	Q_OBJECT
	Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Settings")

public slots:
	QDBusVariant Read(const QString &space, const QString &key) {
		const bool known = space == QStringLiteral("org.freedesktop.appearance") &&
		                   key == QStringLiteral("color-scheme");
		/* Wrapped twice, as the real one wraps it. */
		return QDBusVariant(QVariant::fromValue(QDBusVariant(known ? answer.load() : 9u)));
	}

signals:
	void SettingChanged(const QString &space, const QString &key, const QDBusVariant &value);
};

class test_portal : public QObject {
	Q_OBJECT

private slots:
	void initTestCase();
	void cleanupTestCase();
	void with_no_bus_named_nothing_is_asked();
	void the_portal_answers_before_the_files();
	void a_change_is_heard();

private:
	QProcess m_bus;
	QThread m_thread;
	QByteArray m_address;
};

void test_portal::initTestCase() {
	const QString daemon = QStandardPaths::findExecutable(QStringLiteral("dbus-daemon"));
	if (daemon.isEmpty()) {
		QSKIP("no dbus-daemon here to play a session bus on");
	}
	m_bus.start(daemon, {QStringLiteral("--session"), QStringLiteral("--nofork"),
	                     QStringLiteral("--print-address")});
	QVERIFY(m_bus.waitForReadyRead(10000));
	m_address = m_bus.readLine().trimmed();
	QVERIFY(!m_address.isEmpty());
}

void test_portal::cleanupTestCase() {
	m_thread.quit();
	m_thread.wait();
	m_bus.terminate();
	if (!m_bus.waitForFinished(5000)) {
		m_bus.kill();
		m_bus.waitForFinished(5000);
	}
}

void test_portal::with_no_bus_named_nothing_is_asked() {
	qunsetenv("DBUS_SESSION_BUS_ADDRESS");
	bbq_theme_set_portal_scheme(Qt::ColorScheme::Unknown);
	const Qt::ColorScheme before = bbq_theme_scheme(bbq_theme::automatic);
	bbq_desktop_portal portal;
	QCOMPARE(bbq_theme_scheme(bbq_theme::automatic), before);
}

void test_portal::the_portal_answers_before_the_files() {
	qputenv("DBUS_SESSION_BUS_ADDRESS", m_address);

	/*
	 * On a thread and a connection of its own, as another program's is.
	 */
	auto *played = new played_portal;
	played->moveToThread(&m_thread);
	connect(&m_thread, &QThread::finished, played, &QObject::deleteLater);
	m_thread.start();
	bool serves = false;
	QMetaObject::invokeMethod(played, [played, &serves, this]() {
		QDBusConnection bus = QDBusConnection::connectToBus(
		        QString::fromLatin1(m_address), QStringLiteral("played"));
		serves = bus.registerObject(QStringLiteral("/org/freedesktop/portal/desktop"), played,
		                            QDBusConnection::ExportAllSlots |
		                                    QDBusConnection::ExportAllSignals) &&
		         bus.registerService(QStringLiteral("org.freedesktop.portal.Desktop"));
	}, Qt::BlockingQueuedConnection);
	QVERIFY(serves);

	for (const auto &[said, wanted] : {std::pair<uint, Qt::ColorScheme>{1, Qt::ColorScheme::Dark},
	                                   {2, Qt::ColorScheme::Light}}) {
		answer = said;
		bbq_desktop_portal portal;
		QSignalSpy told(&portal, &bbq_desktop_portal::scheme_changed);
		QVERIFY(told.wait(5000));
		QCOMPARE(bbq_theme_scheme(bbq_theme::automatic), wanted);
	}
}

void test_portal::a_change_is_heard() {
	answer = 2;
	bbq_desktop_portal portal;
	QSignalSpy changed(&portal, &bbq_desktop_portal::scheme_changed);
	QVERIFY(changed.wait(5000));
	QCOMPARE(bbq_theme_scheme(bbq_theme::automatic), Qt::ColorScheme::Light);

	const auto announce = [](const QString &space, uint value) {
		QDBusMessage message = QDBusMessage::createSignal(
		        QStringLiteral("/org/freedesktop/portal/desktop"),
		        QStringLiteral("org.freedesktop.portal.Settings"),
		        QStringLiteral("SettingChanged"));
		message << space << QStringLiteral("color-scheme")
		        << QVariant::fromValue(QDBusVariant(value));
		return QDBusConnection(QStringLiteral("played")).send(message);
	};

	/* Another program's setting of the same name is not this one. */
	answer = 1;
	QVERIFY(announce(QStringLiteral("org.example.other"), 1));
	QVERIFY(!changed.wait(300));

	QVERIFY(announce(QStringLiteral("org.freedesktop.appearance"), 1));
	QVERIFY(changed.wait(5000));
	QCOMPARE(bbq_theme_scheme(bbq_theme::automatic), Qt::ColorScheme::Dark);
}

int main(int argc, char *argv[]) {
	qputenv("QT_QPA_PLATFORM", "offscreen");
	QApplication app(argc, argv);
	test_portal suite;
	return QTest::qExec(&suite, argc, argv);
}

#include "test_portal.moc"
