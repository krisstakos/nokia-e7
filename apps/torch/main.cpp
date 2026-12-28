#include <QApplication>
#include <QDeclarativeView>
#include <QDeclarativeContext>
#include <QDeclarativeEngine>
#include <QTextCodec>
#include "homewidget.h"
#include "smoothview.h"
#include "torch.h"

#ifdef Q_OS_SYMBIAN
#include "tilesnapshot.h"

static const TileSnapshot::Config KTile = {
    "C:/Data/Torch", "torch-tile.png", "e7torch.tile.publisher",
    "Torch", "e7torch", "Tap to switch the light on or off",
    "uid(0xE1A5700A)", "publish-torch-tile"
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
    QApplication::setOrganizationName("e7torch");
    QApplication::setApplicationName("torch");

    Torch torch;
    HomeWidget widget("Torch", "e7torch", "Tap to switch the light on or off", QString(), "Torch");
#ifdef Q_OS_SYMBIAN
    TileSnapshot tileFile(KTile);
    QObject::connect(&tileFile, SIGNAL(refreshRequested()), &torch, SLOT(toggle()));
#endif

    QDeclarativeView view;
    setupSmoothView(view);
    QDeclarativeContext *ctx = view.rootContext();
    ctx->setContextProperty("torch", &torch);
    ctx->setContextProperty("homeWidget", &widget);
    ctx->setContextProperty("startArgs", app.arguments());   // --on: start lit (screenshots)
#ifdef Q_OS_SYMBIAN
    ctx->setContextProperty("torchTileFile", &tileFile);
    ctx->setContextProperty("symbianBuild", QVariant(true));
#else
    ctx->setContextProperty("symbianBuild", QVariant(false));
#endif
    QObject::connect(view.engine(), SIGNAL(quit()), &app, SLOT(quit()));   // Qt.quit() from Exit
    view.setResizeMode(QDeclarativeView::SizeRootObjectToView);
    view.setSource(QUrl("qrc:/qml/main.qml"));
#ifdef Q_OS_SYMBIAN
    tileFile.listenForRefresh();
#endif
    view.showFullScreen();
    return app.exec();
}
