// E7 Torrent: a BitTorrent client for the Nokia E7 (Symbian^3/Anna/Belle).
#include <QApplication>
#include <QDeclarativeContext>
#include <QDeclarativeView>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QTextCodec>
#include "httpclient.h"
#include "torrentapp.h"
#include "files.h"
#include "smoothview.h"

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QTextCodec::setCodecForCStrings(QTextCodec::codecForName("UTF-8"));
#ifndef Q_OS_SYMBIAN
    QTextCodec::setCodecForLocale(QTextCodec::codecForName("UTF-8"));
#endif
    QApplication::setOrganizationName("e7torrent");
    QApplication::setApplicationName("torrent");

    // Mozilla's CA roots (curl.se extract) for HTTPS trackers and .torrent URLs.
    QFile ca(":/certs/cacert.pem");
    if (ca.open(QIODevice::ReadOnly)) HttpRequest::setCaBundle(ca.readAll());

    // Symbian: C:/Private/<UID3>/ (data-caged). Desktop: ~/.local/share/data/...
    QString dataDir = QDesktopServices::storageLocation(QDesktopServices::DataLocation);
    QDir().mkpath(dataDir);

    TorrentApp ta(dataDir);
    app.installEventFilter(&ta);   // .torrent files opened from the browser / file manager
    Files files;

    QStringList args = app.arguments();
    QDeclarativeView view;
    setupSmoothView(view);
    view.rootContext()->setContextProperty("app", &ta);
    view.rootContext()->setContextProperty("torrents", ta.torrents());
    view.rootContext()->setContextProperty("files", &files);
    view.rootContext()->setContextProperty("forcedOrientation",
        args.contains("--portrait") ? QString("portrait") : args.contains("--landscape") ? QString("landscape") : QString());
    view.setResizeMode(QDeclarativeView::SizeRootObjectToView);
    view.setSource(QUrl("qrc:/qml/main.qml"));
    view.showFullScreen();
    ta.start();
    // A .torrent or magnet passed on the command line (desktop / Simulator).
    for (int i = 1; i < args.size(); ++i)
        if (!args.at(i).startsWith("--")) ta.add(args.at(i));
    return app.exec();
}
