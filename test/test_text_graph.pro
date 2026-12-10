include(test_common.pri)
TARGET = test_text_graph

# The graph in characters (project.md sec 4.4): the canvas is asked for
# directly, and the widget for its keys and pointer. No terminal and no
# qtty; test_terminal has those.
QT += gui widgets

SOURCES += test_text_graph.cpp \
	$$PWD/../src/graph/forecast_graph.cpp \
	$$PWD/../src/graph/simplify.cpp \
	$$PWD/../src/graph/text_graph.cpp \
	$$PWD/../src/ui/theme.cpp

HEADERS += \
	$$PWD/../src/graph/forecast_graph.h \
	$$PWD/../src/graph/simplify.h \
	$$PWD/../src/graph/text_graph.h \
	$$PWD/../src/ui/theme.h
