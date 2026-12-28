#include <QApplication>
#include <QDeclarativeView>
#include <QDeclarativeContext>
#include <QDeclarativeEngine>
#include <QTextCodec>
#include <QDir>
#include <qdeclarative.h>
#include "documents.h"
#include "smoothview.h"

#ifdef Q_OS_SYMBIAN
#include <QSystemDeviceInfo>
#endif

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QTextCodec::setCodecForCStrings(QTextCodec::codecForName("UTF-8"));
#ifndef Q_OS_SYMBIAN
    QTextCodec::setCodecForLocale(QTextCodec::codecForName("UTF-8"));   // file names (the container runs in the C locale)
#endif
    QApplication::setOrganizationName("e7docs");
    QApplication::setApplicationName("docs");
    qmlRegisterType<DocEditor>("Docs", 1, 0, "DocEditor");

    // For screenshots: --open <file>, --edit, --reading, --landscape, --tab recent|all|folders
    QStringList args = app.arguments();
    QString orientation;
    if (args.contains("--landscape")) orientation = "landscape";
    if (args.contains("--portrait")) orientation = "portrait";

    Documents docs;
#ifdef Q_OS_SYMBIAN
    QtMobility::QSystemDeviceInfo deviceInfo;
#endif
    QDeclarativeView view;
    setupSmoothView(view);
#ifdef Q_OS_SYMBIAN
    view.engine()->setOfflineStoragePath(QDir::currentPath());
    const bool async = false;
#else
    const bool async = true;
#endif
    view.engine()->addImageProvider("pdf", new PdfImageProvider(&docs));
    QDeclarativeContext *ctx = view.rootContext();
    ctx->setContextProperty("docs", &docs);
    ctx->setContextProperty("pdfAsync", async);
    ctx->setContextProperty("forcedOrientation", orientation);
#ifdef Q_OS_SYMBIAN
    ctx->setContextProperty("deviceInfo", &deviceInfo);
#else
    ctx->setContextProperty("deviceInfo", static_cast<QObject *>(0));
#endif
    ctx->setContextProperty("startArgs", args);
    view.setResizeMode(QDeclarativeView::SizeRootObjectToView);
    view.setSource(QUrl("qrc:/qml/main.qml"));
    view.showFullScreen();
    return app.exec();
}
