TEMPLATE = app
TARGET = sshtest
QT = core network
CONFIG += console
INCLUDEPATH += ../src
SOURCES += sshtest.cpp ../src/sshclient.cpp ../src/crypto/sshcrypto.c ../src/crypto/tweetnacl.c ../src/crypto/randombytes.cpp
HEADERS += ../src/sshclient.h
