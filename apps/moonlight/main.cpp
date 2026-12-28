#include <QApplication>
#include <QDeclarativeContext>
#include <QDeclarativeView>
#include "smoothview.h"
#include "controller.h"

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setOrganizationName("moonlight");
    app.setApplicationName("moonlight");

    Controller controller;
    QDeclarativeView view;
    setupSmoothView(view);
    // Played in landscape (slider open): never rotate, whatever the sensor says.
    view.setAttribute(Qt::WA_LockLandscapeOrientation);
    view.rootContext()->setContextProperty("controller", &controller);
    view.setResizeMode(QDeclarativeView::SizeRootObjectToView);
    view.setSource(QUrl("qrc:/qml/main.qml"));
    controller.attachStreamView(&view);
    view.showFullScreen();
    return app.exec();
}
