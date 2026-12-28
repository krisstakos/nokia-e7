#include <QCoreApplication>
#include <QStringList>
#include <QTextCodec>
#include "driver.h"

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QTextCodec::setCodecForCStrings(QTextCodec::codecForName("UTF-8"));   // the sources are UTF-8
    QStringList a = app.arguments();
    if (a.size() < 2) { fprintf(stderr, "usage: hosttest <hls-url> [variant-index|-1] [port] [generic]\n"); return 1; }
    StreamEngine engine;
    if (a.size() > 4 && a[4] == "generic") engine.setLatm(false);
    engine.startServer(a.size() > 3 ? a[3].toUShort() : 8554);
    Driver d(&engine, a.size() > 2 ? a[2].toInt() : -1);
    engine.load(a[1]);
    return app.exec();
}
