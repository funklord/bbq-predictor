#include "ui/text_size.h"

#include <QApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QStyleHints>

#include "qtkit/qtkit_text_size.h"

double bbq_style_text_scale(const QString &style_path, double now) {
	const QString beside = style_path + QStringLiteral("/bbq-text-scale");
	QFile kept(beside);
	if (kept.open(QIODevice::ReadOnly)) {
		bool said = false;
		const double scale = kept.read(32).trimmed().toDouble(&said);
		if (said && scale >= 0.5 && scale <= 3.0) {
			return scale;
		}
		kept.close();
	}

	const QFileInfo style(style_path + QStringLiteral("/style.json"));
	if (!style.exists()) {
		return 1.0;
	}
	const bool made_now = qAbs(style.lastModified().secsTo(QDateTime::currentDateTime())) < 60;
	const double scale = made_now ? now : 1.0;
	if (!kept.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
	    kept.write(QByteArray::number(scale)) < 0) {
		qWarning("bbq-predictor: %s cannot be written (%s); the text may be the wrong size at the next start",
		         qUtf8Printable(beside), qUtf8Printable(kept.errorString()));
	}
	return scale;
}

void bbq_follow_text_size(QApplication &app) {
#ifdef Q_OS_ANDROID
	/*
	 * A file for each of light and dark, each made as it is first needed,
	 * so both are asked about whenever one may be new. The fonts are those
	 * of the one that held at the start, before any theme of ours.
	 */
	const auto kept = [](bool dark) {
		return bbq_style_text_scale(qEnvironmentVariable("ANDROID_STYLE_PATH") +
		                                    (dark ? QStringLiteral("/darkUiMode") : QString()),
		                            qtkit_system_text_scale());
	};
	const double light = kept(false);
	const double dark = kept(true);
	const double had = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark
	                           ? dark : light;
	qInfo("bbq-predictor: Qt's fonts have the text at %g times its size, and the phone says %g",
	      had, qtkit_system_text_scale());
	const auto follow = [had]() { qtkit_set_text_scale(qtkit_system_text_scale() / had); };
	follow();
	QObject::connect(&app, &QGuiApplication::applicationStateChanged, &app,
	                 [follow, kept](Qt::ApplicationState state) {
		if (state == Qt::ApplicationActive) {
			kept(false);
			kept(true);
			follow();
		}
	});
#else
	Q_UNUSED(app);
#endif
}
