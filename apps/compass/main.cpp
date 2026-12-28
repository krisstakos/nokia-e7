#include <QApplication>
#include <QDeclarativeView>
#include <QDeclarativeContext>
#include <QDeclarativeEngine>
#include <QTextCodec>
#include "sensorhub.h"
#include "dialprovider.h"
#include "smoothview.h"
#include "e7brightness_qml.h"
#ifndef Q_OS_SYMBIAN
#include "testhook.h"
#endif

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QTextCodec::setCodecForCStrings(QTextCodec::codecForName("UTF-8"));
    QApplication::setOrganizationName("e7compass");
    QApplication::setApplicationName("compass");

    SensorHub hub;
    QDeclarativeView view;
    setupSmoothView(view);
    view.engine()->addImageProvider("dial", new DialProvider);
    view.rootContext()->setContextProperty("hub", &hub);
    view.rootContext()->setContextProperty("brightness", new E7BrightnessQml(&app));   // fixed while in front, Mid
    QObject::connect(view.engine(), SIGNAL(quit()), &app, SLOT(quit()));
    view.setResizeMode(QDeclarativeView::SizeRootObjectToView);
#ifdef Q_OS_SYMBIAN
    view.setSource(QUrl("qrc:/qml/SymbianWindow.qml"));
#else
    view.setSource(QUrl("qrc:/qml/main.qml"));
#endif
    view.showFullScreen();
#ifndef Q_OS_SYMBIAN
    QStringList args = app.arguments();
    int th = args.indexOf("--testhook");
    if (th >= 0 && th + 1 < args.size()) new TestHook(&view, args.at(th + 1), &app);
#endif
    return app.exec();
}
