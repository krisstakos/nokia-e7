#include <QApplication>
#include <QDeclarativeView>
#include <QDeclarativeContext>
#include <QDeclarativeEngine>
#include <QTextCodec>
#include <QDir>
#include "homewidget.h"
#include "smoothview.h"

#ifdef Q_OS_SYMBIAN
#include "tilesnapshot.h"

static const TileSnapshot::Config KTile = {
    "C:/Data/Weather", "weather-tile.png", "e7weather.tile.publisher",
    "Weather", "e7weather.native", "Current weather and the next hours",
    "uid(0xE1A57004)", "publish-weather-tile"
};
#endif

int main(int argc, char *argv[])
{
#ifdef Q_OS_SYMBIAN
    if (argc > 1 && qstrcmp(argv[1], KTile.publishArgument) == 0) {
        QCoreApplication app(argc, argv);
        return TileSnapshot::publishNative(KTile);
    }
#endif
    QApplication app(argc, argv);
    // Sources are UTF-8 ("°", "…").
    QTextCodec::setCodecForCStrings(QTextCodec::codecForName("UTF-8"));
    QApplication::setOrganizationName("e7weather");
    QApplication::setApplicationName("weather");

    // --landscape / --portrait lock the orientation, --list opens the city list
    // (both handy for screenshots).
    QStringList args = app.arguments();
    QString orientation;
    if (args.contains("--landscape")) orientation = "landscape";
    if (args.contains("--portrait")) orientation = "portrait";

    // Keep the native publisher in the tile worker, outside the UI process.
    HomeWidget widget("Weather", "e7weather", "Current weather and the next hours",
                      QString(), "Weather");

#ifdef Q_OS_SYMBIAN
    TileSnapshot tileFile(KTile);
#endif
    QDeclarativeView view;
    setupSmoothView(view);
    // Saved cities and the forecast cache (QML offline storage).
#ifdef Q_OS_SYMBIAN
    view.engine()->setOfflineStoragePath(QDir::currentPath());   // the app's private dir
#endif
    QDeclarativeContext *ctx = view.rootContext();
    ctx->setContextProperty("homeWidget", &widget);
    ctx->setContextProperty("forcedOrientation", orientation);
    ctx->setContextProperty("startInList", QVariant(bool(args.contains("--list"))));
#ifdef Q_OS_SYMBIAN
    ctx->setContextProperty("weatherTileFile", &tileFile);
    ctx->setContextProperty("symbianBuild", QVariant(true));
#else
    ctx->setContextProperty("symbianBuild", QVariant(false));
#endif
    view.setResizeMode(QDeclarativeView::SizeRootObjectToView);
    view.setSource(QUrl("qrc:/qml/main.qml"));
#ifdef Q_OS_SYMBIAN
    tileFile.listenForRefresh();
#endif
    view.showFullScreen();
    return app.exec();
}
