# Desktop harness (no GUI): same engine, so ffprobe/ffmpeg can check the RTSP output.
#   qmake && make && ./hosttest <hls-url> [variant-index] [port]
TEMPLATE = app
TARGET   = hosttest
QT       = core network
CONFIG  += console
CONFIG  -= app_bundle
INCLUDEPATH += ../src
HEADERS += driver.h ../src/log.h ../src/aes128.h ../src/h264.h ../src/tsdemux.h ../src/hlsclient.h ../src/rtspserver.h ../src/streamengine.h
SOURCES += main.cpp ../src/log.cpp ../src/aes128.cpp ../src/h264.cpp ../src/tsdemux.cpp ../src/hlsclient.cpp ../src/rtspserver.cpp ../src/streamengine.cpp
