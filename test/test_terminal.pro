include(test_common.pri)
TARGET = test_terminal

# The terminal view with qtty under it (project.md sec 4.4), drawn into
# cells in memory: no terminal is opened. Left out of the suite where the
# view is left out of the program (tests.pro).
QT += gui widgets dbus

INCLUDEPATH += $$PWD/../qtty/include
LIBS += $$BBQ_QTTY_LIB
PRE_TARGETDEPS += $$BBQ_QTTY_LIB

SOURCES += test_terminal.cpp \
	$$PWD/../src/graph/forecast_graph.cpp \
	$$PWD/../src/graph/simplify.cpp \
	$$PWD/../src/graph/text_graph.cpp \
	$$PWD/../src/tui/terminal.cpp \
	$$PWD/../src/ui/theme.cpp

HEADERS += \
	$$PWD/../src/graph/forecast_graph.h \
	$$PWD/../src/graph/simplify.h \
	$$PWD/../src/graph/text_graph.h \
	$$PWD/../src/tui/terminal.h \
	$$PWD/../src/ui/theme.h
