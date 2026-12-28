# Desktop check of the timetable + live code: see tests/run.sh
TEMPLATE = app
TARGET = stopstest
CONFIG += console
QT -= gui
INCLUDEPATH += ../src
HEADERS += ../src/transit.h ../src/live.h
SOURCES += main.cpp ../src/transit.cpp ../src/live.cpp
