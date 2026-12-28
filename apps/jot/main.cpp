#include <QApplication>
#include <QDeclarativeView>
#include <QDeclarativeContext>
#include <QDeclarativeComponent>
#include <QDeclarativeItem>
#include <QGraphicsScene>
#include <QDeclarativeEngine>
#include <QDeclarativeError>
#include <QMessageBox>
#include <QTextCodec>
#include <QDir>
#include <QDebug>
#include "homewidget.h"
#include "smoothview.h"
#include "e7brightness_qml.h"

#ifdef Q_OS_SYMBIAN
#include <QSystemDeviceInfo>
#include "tilesnapshot.h"

static const TileSnapshot::Config KTile = {
    "C:/Data/Jot", "notes-tile.png", "e7jot.tile.publisher",
    "Notes", "e7jot", "A note or checklist", "uid(0xE1A57006)", "publish-notes-tile"
};

static QString widgetCatalogFolder()
{
    return QDir::currentPath() + "/widget-catalog";
}
#endif

int main(int argc, char *argv[])
{
#ifdef Q_OS_SYMBIAN
    if (argc > 1 && qstrcmp(argv[1], KTile.publishArgument) == 0) {
        QCoreApplication app(argc, argv);
        return TileSnapshot::publishNative(KTile, widgetCatalogFolder());
    }
#endif
    QApplication app(argc, argv);
    QTextCodec::setCodecForCStrings(QTextCodec::codecForName("UTF-8"));
    QApplication::setOrganizationName("e7jot");
    QApplication::setApplicationName("jot");

    // --landscape / --portrait lock the orientation; --edit N opens the Nth note,
    // --drawer opens the menu (both for screenshots).
    QStringList args = app.arguments();
    QString orientation;
    if (args.contains("--landscape")) orientation = "landscape";
    if (args.contains("--portrait")) orientation = "portrait";

    HomeWidget widget("Notes", "e7jot", "A note or checklist", QString(), "Jot");
#ifdef Q_OS_SYMBIAN
    TileSnapshot tileFile(KTile, widgetCatalogFolder());
    QtMobility::QSystemDeviceInfo deviceInfo;
#endif

    QDeclarativeView view;
    setupSmoothView(view);
#ifdef Q_OS_SYMBIAN
    view.engine()->setOfflineStoragePath(QDir::currentPath());   // the app's private dir
#endif
    QDeclarativeContext *ctx = view.rootContext();
    ctx->setContextProperty("homeWidget", &widget);
    ctx->setContextProperty("brightness", new E7BrightnessQml(&app));   // fixed while in front, Mid
    ctx->setContextProperty("forcedOrientation", orientation);
#ifdef Q_OS_SYMBIAN
    ctx->setContextProperty("deviceInfo", &deviceInfo);
#else
    ctx->setContextProperty("deviceInfo", static_cast<QObject *>(0));
#endif
    ctx->setContextProperty("startArgs", args);
    QObject::connect(view.engine(), SIGNAL(quit()), &app, SLOT(quit()));
#ifdef Q_OS_SYMBIAN
    ctx->setContextProperty("notesTileFile", &tileFile);
    ctx->setContextProperty("symbianBuild", QVariant(true));
#else
    ctx->setContextProperty("symbianBuild", QVariant(false));
#endif
    // Paint the horizontal widget in its own scene so display rotation never
    // affects the source rectangle or the layout of its published image.
    QGraphicsScene widgetScene;
    QDeclarativeComponent widgetComponent(view.engine(), QUrl("qrc:/qml/NoteWidget.qml"));
    QObject *widgetObject = widgetComponent.create();
    QDeclarativeItem *widgetTile = qobject_cast<QDeclarativeItem *>(widgetObject);
    if (widgetTile)
        widgetScene.addItem(widgetTile);
    else {
        delete widgetObject;
        qWarning() << "Could not load Notes widget" << widgetComponent.errors();
    }
    ctx->setContextProperty("widgetTile", widgetTile);

    view.setResizeMode(QDeclarativeView::SizeRootObjectToView);
    view.setSource(QUrl("qrc:/qml/main.qml"));
    if (view.status() == QDeclarativeView::Error) {
        QStringList details;
        foreach (const QDeclarativeError &error, view.errors())
            details << error.toString();
        QMessageBox::critical(0, "Notes could not open", details.join("\n"));
        return 1;
    }
    view.showFullScreen();
#ifdef Q_OS_SYMBIAN
    tileFile.listenForRefresh();
#endif
    return app.exec();
}
