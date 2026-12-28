TEMPLATE = app
TARGET   = torrentcli
QT       = core network
CONFIG  += console
CONFIG  -= app_bundle
include(../core.pri)
DEFINES += SRCDIR=\\\"$$PWD\\\"
SOURCES += torrentcli.cpp
