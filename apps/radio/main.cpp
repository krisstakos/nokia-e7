#include <QApplication>
#include <QDeclarativeView>
#include <QDeclarativeContext>
#include <QDeclarativeEngine>
#include <QTextCodec>
#include <QDir>
#include "streamplayer.h"
#include "fmtuner.h"
#include "fmtx.h"
#include "library.h"
#include "musicplayer.h"
#include "volumekeys.h"
#include "radiolog.h"
#include "smoothview.h"
#include "homewidget.h"
#include <QGraphicsObject>

#ifdef Q_OS_SYMBIAN
#include "tilesnapshot.h"

static const TileSnapshot::Config KTile = {
    "C:/Data/Radio", "radio-tile.png", "e7radio.tile.publisher",
    "Omni Radio", "e7radio", "Play, pause and skip stations from the home screen",
    "uid(0xE1A57007)", "publish-radio-tile"
};
#endif

// Qt and QML warnings (binding errors, failed imports) go to the phone log too.
static void logMessages(QtMsgType type, const char *msg)
{
    radioLog(QString(type == QtDebugMsg ? "debug: " : type == QtWarningMsg ? "warning: " : "FATAL: ") + QString::fromUtf8(msg));
}

int main(int argc, char *argv[])
{
#ifdef Q_OS_SYMBIAN
    // The widget publisher: a small background copy of the app (keeps the log intact).
    if (argc > 1 && qstrcmp(argv[1], KTile.publishArgument) == 0) {
        QCoreApplication app(argc, argv);
        return TileSnapshot::publishNative(KTile);
    }
#endif
    QApplication app(argc, argv);
    QTextCodec::setCodecForCStrings(QTextCodec::codecForName("UTF-8"));
#ifndef Q_OS_SYMBIAN
    QTextCodec::setCodecForLocale(QTextCodec::codecForName("UTF-8"));   // file names (the container runs in the C locale)
#endif
    QApplication::setOrganizationName("e7radio");
    QApplication::setApplicationName("radio");
    radioLogStart();
    qInstallMsgHandler(logMessages);

    // --landscape / --portrait lock the orientation. For screenshots:
    // --tab internet|fm|music, --nowplaying, --tx, --folders, --demo (start playing).
    QStringList args = app.arguments();
    QString orientation;
    if (args.contains("--landscape")) orientation = "landscape";
    if (args.contains("--portrait")) orientation = "portrait";

    radioLog("startup: stream");
    StreamPlayer stream;
    radioLog("startup: fm");
    FmTuner fm;
    radioLog("startup: fmtx");
    FmTx fmtx;
    radioLog("startup: library");
    Library library;
    radioLog("startup: music");
    MusicPlayer music;
    radioLog("startup: volume keys");
    VolumeKeys volumeKeys;
    radioLog("startup: view");

    QDeclarativeView view;
    setupSmoothView(view);
#ifdef Q_OS_SYMBIAN
    view.engine()->setOfflineStoragePath(QDir::currentPath());
#endif
    QDeclarativeContext *ctx = view.rootContext();
    ctx->setContextProperty("stream", &stream);
    ctx->setContextProperty("fm", &fm);
    ctx->setContextProperty("fmtx", &fmtx);
    ctx->setContextProperty("library", &library);
    ctx->setContextProperty("music", &music);
    ctx->setContextProperty("volumeKeys", &volumeKeys);
    ctx->setContextProperty("forcedOrientation", orientation);
    ctx->setContextProperty("startArgs", args);
#ifdef Q_OS_SYMBIAN
    TileSnapshot tileFile(KTile);
    ctx->setContextProperty("radioTileFile", &tileFile);
    ctx->setContextProperty("symbianBuild", QVariant(true));
#else
    ctx->setContextProperty("symbianBuild", QVariant(false));
#endif
    view.setResizeMode(QDeclarativeView::SizeRootObjectToView);
    radioLog("startup: loading QML");
    view.setSource(QUrl("qrc:/qml/main.qml"));
    radioLog(QString("startup: QML status %1").arg(int(view.status())));
    stream.setPageNetwork(view.engine()->networkAccessManager());
#ifdef Q_OS_SYMBIAN
    tileFile.listenForRefresh();   // a widget tap that started the app is handled now
#endif
    view.showFullScreen();
    radioLog("startup: shown");
    const int rc = app.exec();
    if (view.rootObject())
        QMetaObject::invokeMethod(view.rootObject(), "saveStoppedWidget");
    radioLog(QString("exit %1").arg(rc));
    return rc;
}
