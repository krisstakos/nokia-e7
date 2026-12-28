#include <QApplication>
#include <QBrush>
#include <QColor>
#include <QDeclarativeView>
#include <QDeclarativeContext>
#include <QDeclarativeEngine>
#include <QTextCodec>
#include "localsend.h"
#include "files.h"
#include "smoothview.h"
#ifndef Q_OS_SYMBIAN
#include "testhook.h"
#endif

int main(int argc, char *argv[])
{
#ifdef Q_OS_SYMBIAN
    QApplication::setGraphicsSystem("raster");
#endif
    QApplication app(argc, argv);
    QTextCodec::setCodecForCStrings(QTextCodec::codecForName("UTF-8"));
#ifndef Q_OS_SYMBIAN
    QTextCodec::setCodecForLocale(QTextCodec::codecForName("UTF-8"));   // file names (the container runs in the C locale)
#endif
    QApplication::setOrganizationName("e7localsend");
    QApplication::setApplicationName("localsend");

    // For screenshots: --tab receive|send|settings, --landscape, --portrait
    QStringList args = app.arguments();
    QString orientation, tab;
    if (args.contains("--landscape")) orientation = "landscape";
    if (args.contains("--portrait")) orientation = "portrait";
    int t = args.indexOf("--tab");
    if (t >= 0 && t + 1 < args.size()) tab = args.at(t + 1);

    LocalSend ls;
    Files files;
    QDeclarativeView view;
    setupSmoothView(view);
    view.setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
    view.setBackgroundBrush(QBrush(QColor("#0d1214")));
    QDeclarativeContext *ctx = view.rootContext();
    ctx->setContextProperty("ls", &ls);
    ctx->setContextProperty("files", &files);
    ctx->setContextProperty("forcedOrientation", orientation);
    ctx->setContextProperty("startTab", tab);
    view.setResizeMode(QDeclarativeView::SizeRootObjectToView);
    view.setSource(QUrl("qrc:/qml/main.qml"));
    view.showFullScreen();
    ls.start();
#ifndef Q_OS_SYMBIAN
    // Simulator only: --testhook <dir> runs QML expressions written to
    // <dir>/cmd and saves the view to <dir>/shot.png (for scripted tests).
    int th = args.indexOf("--testhook");
    if (th >= 0 && th + 1 < args.size()) new TestHook(&view, args.at(th + 1), &app);
#endif
    return app.exec();
}
