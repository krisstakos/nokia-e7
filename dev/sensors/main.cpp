#include <QApplication>
#include <QDeclarativeView>
#include <QDeclarativeContext>
#include "sensorbridge.h"

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    SensorBridge sensors;
    QDeclarativeView view;
    view.rootContext()->setContextProperty("sensors", &sensors);
    view.setResizeMode(QDeclarativeView::SizeRootObjectToView);
    view.setSource(QUrl("qrc:/qml/main.qml"));
    view.showFullScreen();
    return app.exec();
}
