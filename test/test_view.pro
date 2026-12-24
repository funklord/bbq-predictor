include(test_common.pri)
TARGET = test_view

# The only test that needs widgets: it drives the graph's own gesture
# handlers, so the widget has to exist and be paintable. Offscreen, and
# the binary sets that itself rather than trusting the environment.
QT += gui widgets

SOURCES += test_view.cpp \
	$$PWD/../src/graph/forecast_graph.cpp \
	$$PWD/../src/graph/simplify.cpp \
	$$PWD/../src/graph/sweep.cpp \
	$$PWD/../src/model/band_file.cpp \
	$$PWD/../src/ui/theme.cpp \
	$$PWD/../qtkit/src/qtkit_value_guard.cpp

HEADERS += \
	$$PWD/../src/graph/forecast_graph.h \
	$$PWD/../src/graph/simplify.h \
	$$PWD/../src/graph/sweep.h \
	$$PWD/../src/model/band_file.h \
	$$PWD/../src/ui/theme.h \
	$$PWD/../qtkit/include/qtkit/qtkit_value_guard.h
INCLUDEPATH += $$PWD/../qtkit/include
