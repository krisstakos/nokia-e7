// Headless check of SshClient: tests/sshtest host port user password "command"
#include <QCoreApplication>
#include <QStringList>
#include <QTimer>
#include <QFile>
#include <stdio.h>
#include "../src/sshclient.h"

class T : public QObject {
    Q_OBJECT
public:
    SshClient c; QString cmd; QByteArray all;
    T() {
        connect(&c, SIGNAL(hostKeyReceived(QString,QString,QByteArray)), this, SLOT(hk(QString,QString,QByteArray)));
        connect(&c, SIGNAL(dataReceived(QByteArray)), this, SLOT(data(QByteArray)));
        connect(&c, SIGNAL(closed(QString,int)), this, SLOT(done(QString,int)));
        connect(&c, SIGNAL(stateChanged(int)), this, SLOT(st(int)));
        connect(&c, SIGNAL(passwordNeeded(QString,bool)), this, SLOT(pw(QString,bool)));
    }
public slots:
    void hk(QString t, QString fp, QByteArray) { printf("hostkey %s %s\n", qPrintable(t), qPrintable(fp)); c.acceptHostKey(true); }
    void pw(QString p, bool retry) { printf("password prompt: %s retry=%d\n", qPrintable(p), retry); c.sendPassword(QString()); }
    void st(int s) { printf("state %d\n", s); if (s == SshClient::Ready) { printf("cipher %s\n", qPrintable(c.cipherInfo())); c.write(cmd.toUtf8() + "\n"); } }
    void data(QByteArray d) { fwrite(d.constData(), 1, d.size(), stdout); fflush(stdout); }
    void done(QString why, int st) { printf("\nclosed: %s (%d)\n", qPrintable(why), st); qApp->exit(st == 0 ? 0 : 1); }
};

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QStringList a = app.arguments();
    T t; t.cmd = a.value(5);
    if (a.value(6) == "key") { QFile f(a.value(7)); f.open(QIODevice::ReadOnly); t.c.setIdentity(f.readAll()); }
    else t.c.setPassword(a.value(4));
    t.c.connectToHost(a.value(1), a.value(2).toInt(), a.value(3), 80, 24);
    QTimer::singleShot(20000, &app, SLOT(quit()));
    return app.exec();
}
#include "sshtest.moc"
