# The BitTorrent engine (src/core) + mbedTLS. Used by torrent.pro (the app)
# and tests/torrentcli.pro (headless test tool).
#   Symbian: mbedTLS is prebuilt by Makefile.symbian into build-symbian/libmbedtls-e7.a
#   desktop/Simulator: mbedTLS sources are compiled in directly.
include(httpclient.pri)
DEPENDPATH += $$PWD/src/core

HEADERS += $$PWD/src/core/bencode.h $$PWD/src/core/metainfo.h $$PWD/src/core/peeraddr.h \
           $$PWD/src/core/tracker.h $$PWD/src/core/storage.h \
           $$PWD/src/core/peerconnection.h $$PWD/src/core/torrent.h $$PWD/src/core/dht.h \
           $$PWD/src/core/session.h $$PWD/src/core/mse.h $$PWD/src/core/upnp.h
SOURCES += $$PWD/src/core/bencode.cpp $$PWD/src/core/metainfo.cpp \
           $$PWD/src/core/tracker.cpp $$PWD/src/core/storage.cpp $$PWD/src/core/peerconnection.cpp \
           $$PWD/src/core/torrent.cpp $$PWD/src/core/dht.cpp $$PWD/src/core/session.cpp $$PWD/src/core/mse.cpp $$PWD/src/core/upnp.cpp
