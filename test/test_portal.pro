include(test_common.pri)
TARGET = test_portal

# The portal's dark or light (project.md sec 3.8.4), from a portal this
# test plays on a session bus of its own.
QT += gui widgets dbus

SOURCES += test_portal.cpp \
	$$PWD/../src/ui/desktop_portal.cpp \
	$$PWD/../src/ui/theme.cpp

HEADERS += \
	$$PWD/../src/ui/desktop_portal.h \
	$$PWD/../src/ui/theme.h
