#ifndef BBQ_UI_TEXT_SIZE_H
#define BBQ_UI_TEXT_SIZE_H

#include <QString>

class QApplication;

/*
 * The text as large as the phone's owner set it (project.md sec 11.21).
 * Nothing on a desktop, whose fonts have the size chosen there.
 */
void bbq_follow_text_size(QApplication &app);

/*
 * The scale that Qt's fonts have in them already. Qt takes Android's font
 * sizes once, at the first start on a screen of this density, with the
 * phone's scale in them, and keeps them in style.json without it. So it is
 * written down beside that file on that start, when `now` is what it was.
 *
 * A file older than that has none to tell: 1, the usual.
 */
double bbq_style_text_scale(const QString &style_path, double now);

#endif
