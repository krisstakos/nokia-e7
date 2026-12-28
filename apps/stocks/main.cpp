#include <QApplication>
#include <QDeclarativeView>
#include <QDeclarativeContext>
#include <QDeclarativeEngine>
#include <QTextCodec>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QtDeclarative>
#include "homewidget.h"
#include "smoothview.h"
#include "src/history.h"
#include "src/linechart.h"
#include "src/marketdata.h"

#ifdef Q_OS_SYMBIAN
#include "tilesnapshot.h"

static const TileSnapshot::Config KTile = {
    "C:/Data/Stocks", "stocks-tile.png", "e7stocks.tile.publisher",
    "Stocks", "e7stocks", "Your top three stocks",
    "uid(0xE1A57005)", "publish-stocks-tile"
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
    QTextCodec::setCodecForCStrings(QTextCodec::codecForName("UTF-8"));
    QApplication::setOrganizationName("e7stocks");
    QApplication::setApplicationName("stocks");

    qmlRegisterType<LineChart>("E7Stocks", 1, 0, "LineChart");

    // --landscape / --portrait lock the orientation, --detail SYM opens a stock.
    QStringList args = app.arguments();
    QString orientation;
    if (args.contains("--landscape")) orientation = "landscape";
    if (args.contains("--portrait")) orientation = "portrait";
    QString detail;
    int di = args.indexOf("--detail");
    if (di >= 0 && di + 1 < args.size()) detail = args.at(di + 1).toUpper();

#ifdef Q_OS_SYMBIAN
    QString cacheDir = QDir::currentPath();               // the app's private dir
#else
    QString cacheDir = QDir::currentPath() + "/cache";
#endif
    QDir().mkpath(cacheDir);
    History history(cacheDir);
    MarketData marketData;

    HomeWidget widget("Stocks", "e7stocks", "Your top three stocks", QString(), "Stocks");
#ifdef Q_OS_SYMBIAN
    TileSnapshot tileFile(KTile);
#endif

    QDeclarativeView view;
    setupSmoothView(view);
#ifdef Q_OS_SYMBIAN
    view.engine()->setOfflineStoragePath(QDir::currentPath());
#endif
    QDeclarativeContext *ctx = view.rootContext();
    ctx->setContextProperty("history", &history);
    ctx->setContextProperty("marketData", &marketData);
    ctx->setContextProperty("homeWidget", &widget);
    ctx->setContextProperty("forcedOrientation", orientation);
    ctx->setContextProperty("startDetail", detail);
    ctx->setContextProperty("startHome", QVariant(bool(args.contains("--homescreen"))));
    // Home-screen preview: the weather app's widget PNG, if it has been run here.
    QString weatherPng = QDir::currentPath() + "/../weather/widget.png";
    ctx->setContextProperty("weatherWidgetImage",
        QFile::exists(weatherPng) ? QUrl::fromLocalFile(QFileInfo(weatherPng).absoluteFilePath()).toString() : QString());
#ifdef Q_OS_SYMBIAN
    ctx->setContextProperty("stockTileFile", &tileFile);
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
