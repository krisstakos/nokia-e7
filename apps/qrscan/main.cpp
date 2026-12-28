#include <QApplication>
#include <QDeclarativeView>
#include <QDeclarativeContext>
#include <QDeclarativeEngine>
#include <QTextCodec>
#include <QtDeclarative>
#include "smoothview.h"
#include "scanner.h"
#include "qrtools.h"
#include "safety.h"

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QTextCodec::setCodecForCStrings(QTextCodec::codecForName("UTF-8"));
    QApplication::setOrganizationName("e7qrscan");
    QApplication::setApplicationName("qrscan");
    safetyStartup();

    qmlRegisterType<ScannerItem>("QrScan", 1, 0, "QrScanner");
    QrTools tools;

    QDeclarativeView view;
    setupSmoothView(view);
#ifdef Q_OS_SYMBIAN
    // The camera sensor runs along the phone's length: keep the frame landscape.
    view.setAttribute(Qt::WA_LockLandscapeOrientation, true);
#endif
    view.rootContext()->setContextProperty("qr", &tools);
    view.rootContext()->setContextProperty("startArgs", app.arguments());
    QObject::connect(view.engine(), SIGNAL(quit()), &app, SLOT(quit()));
    view.setResizeMode(QDeclarativeView::SizeRootObjectToView);
    view.setSource(QUrl("qrc:/qml/main.qml"));
    qrLog(view.status() == QDeclarativeView::Ready ? "ui: loaded" : "ui: failed to load");
    view.showFullScreen();
    return app.exec();
}
