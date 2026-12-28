#include <QApplication>
#include <QDeclarativeView>
#include <QDeclarativeContext>
#include <QTextCodec>
#include "streamengine.h"
#include "log.h"

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QTextCodec::setCodecForCStrings(QTextCodec::codecForName("UTF-8"));   // the sources are UTF-8
    StreamEngine engine;
    engine.startServer(8554);

    QDeclarativeView view;
#ifdef Q_OS_SYMBIAN
    view.setAttribute(Qt::WA_LockLandscapeOrientation, true);
#endif
    view.rootContext()->setContextProperty("engine", &engine);
    view.rootContext()->setContextProperty("appLog", Log::instance());
    view.setResizeMode(QDeclarativeView::SizeRootObjectToView);
    view.setSource(QUrl("qrc:/qml/main.qml"));
    view.showFullScreen();
    return app.exec();
}
