// Stops: public transport stops around you, with live departures. Nokia E7.
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QTextCodec>
#include "src/ui.h"
#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#endif

static QString dataDir()
{
#ifdef Q_OS_SYMBIAN
    static const char *const dirs[] = { "E:/data/Stops", "C:/data/Stops" };
    for (int i = 0; i < 2; ++i) {
        QDir().mkpath(dirs[i]);
        QFile f(QString(dirs[i]) + "/.write");
        if (f.open(QIODevice::WriteOnly)) {
            f.close();
            f.remove();
            return dirs[i];
        }
    }
#endif
    QDir().mkpath("data");
    return QDir::currentPath() + "/data";
}

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QTextCodec::setCodecForCStrings(QTextCodec::codecForName("UTF-8"));
    QApplication::setApplicationName("Stops");

    QGLFormat f;
    f.setDepth(false);
    f.setStencil(false);
    f.setAlpha(false);
    f.setDoubleBuffer(true);
    f.setSwapInterval(1);
    Ui *ui = new Ui(f, dataDir());
    ui->setWindowTitle("Stops");
    ui->showFullScreen();
    const int result = app.exec();
    delete ui;              // saves, and waits for the threads
#ifdef Q_OS_SYMBIAN
    // Qt's own clean-up after this can hang (seen in EKA2L1), which would
    // leave a dead app in the task list
    RProcess().Kill(result);
#endif
    return result;
}
