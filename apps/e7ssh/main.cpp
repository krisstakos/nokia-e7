#include <QApplication>
#include <QDeclarativeView>
#include <QDeclarativeContext>
#include <QDeclarativeEngine>
#include <QTextCodec>
#include <QtDeclarative>
#include "manager.h"
#include "session.h"
#include "terminalitem.h"
#include "smoothview.h"
#include "sshclient.h"
#ifndef Q_OS_SYMBIAN
#include "testhook.h"
#endif

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QTextCodec::setCodecForCStrings(QTextCodec::codecForName("UTF-8"));
    QApplication::setOrganizationName("e7ssh");
    QApplication::setApplicationName("e7ssh");

    qmlRegisterType<TerminalItem>("E7Ssh", 1, 0, "TerminalView");
    qmlRegisterUncreatableType<Session>("E7Ssh", 1, 0, "Session", "from ssh.sessions");

    // For screenshots: --landscape, --portrait
    QStringList args = app.arguments();
    QString orientation;
    if (args.contains("--landscape")) orientation = "landscape";
    if (args.contains("--portrait")) orientation = "portrait";

    SshClient::log("---- app start");
    Manager mgr;
    QDeclarativeView view;
    setupSmoothView(view);
    mgr.setView(&view);
    view.rootContext()->setContextProperty("ssh", &mgr);
    view.rootContext()->setContextProperty("forcedOrientation", orientation);
    view.setResizeMode(QDeclarativeView::SizeRootObjectToView);
    view.setSource(QUrl("qrc:/qml/main.qml"));
    view.showFullScreen();
#ifndef Q_OS_SYMBIAN
    int th = args.indexOf("--testhook");
    if (th >= 0 && th + 1 < args.size()) new TestHook(&view, args.at(th + 1), &app);
#endif
    return app.exec();
}
