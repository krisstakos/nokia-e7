// Headless driver for the E7 Torrent engine (desktop build of src/core).
//
//   torrentcli [options] <magnet | http(s) URL | .torrent path | 40-hex info-hash>
//   torrentcli --fetch <https URL>        one HTTP(S) GET, prints TLS version + status
//
// Options:
//   --out DIR       download folder (default ./dl)
//   --data DIR      session folder: resume files, DHT state (default ./session)
//   --ca FILE       PEM CA bundle (default: certs/cacert.pem next to the sources)
//   --insecure      don't verify server certificates
//   --seconds N     give up after N seconds (exit 2)
//   --no-dht        disable DHT
//   --limit-kib N   download limit
//   --stop-after-bytes N   exit 0 once N payload bytes arrived (smoke tests on big torrents)
//   --seed N        keep running N seconds after finishing (to serve other peers)
//   --sequential    sequential piece order
//   --encryption off|prefer|require   protocol encryption (MSE/PE), default prefer
//   --no-upnp       don't map the port on the router
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QStringList>
#include <QTimer>
#include <stdio.h>
#include "httpclient.h"
#include "session.h"
#include "torrent.h"

static QString human(double b)
{
    if (b < 1024) return QString::number(qint64(b)) + " B";
    if (b < 1048576) return QString::number(b / 1024, 'f', 1) + " KiB";
    if (b < 1073741824) return QString::number(b / 1048576, 'f', 1) + " MiB";
    return QString::number(b / 1073741824, 'f', 2) + " GiB";
}

class Cli : public QObject
{
    Q_OBJECT
public:
    Session *s;
    int seconds, elapsed, seedFor, finishedAt;
    qint64 stopAfter;
    QString lastTrackers;
    Cli() : s(0), seconds(0), elapsed(0), seedFor(0), finishedAt(-1), stopAfter(0) {}
public slots:
    void failed(const QString &e) { printf("ADD FAILED: %s\n", qPrintable(e)); fflush(stdout); if (!e.startsWith("Already")) qApp->exit(3); }
    void msg(const QString &m) { printf("[session] %s\n", qPrintable(m)); fflush(stdout); }
    void upnp() { printf("[upnp] %s\n", qPrintable(s->upnpStatus())); fflush(stdout); }
    void fetched(HttpRequest *r)
    {
        printf("status %d, %d bytes, %s%s\n", r->status(), r->body().size(),
               qPrintable(r->tlsVersion().isEmpty() ? QString("plain") : r->tlsVersion()),
               r->error().isEmpty() ? "" : qPrintable(" ERROR " + r->error()));
        printf("%s\n", r->body().left(300).constData());
        qApp->exit(r->status() ? 0 : 1);
    }
    void tick()
    {
        ++elapsed;
        foreach (Torrent *t, s->torrents()) {
            printf("%4ds %-17s %5.1f%% meta %3.0f%% down %9s/s up %9s/s peers %d (seeds %d, known %d) got %s %s | %s\n",
                   elapsed, qPrintable(t->stateText()), t->progress() * 100, t->metadataProgress() * 100,
                   qPrintable(human(t->downRate())), qPrintable(human(t->upRate())), t->connectedPeers(),
                   t->connectedSeeds(), t->knownPeers(), qPrintable(human(t->downloadedTotal())),
                   qPrintable(t->name().left(30)), qPrintable(s->statusLine()));
            QStringList tr;
            foreach (const QVariant &v, t->trackersInfo()) {
                QVariantMap m = v.toMap();
                tr << m["url"].toString().left(48) + " [" + m["status"].toString() + "] " + m["message"].toString();
            }
            QString all = tr.join("\n         ");
            if (all != lastTrackers) { printf("  trackers: %s\n", qPrintable(all)); lastTrackers = all; }
            if (t->state() == Torrent::Error) { printf("ERROR: %s\n", qPrintable(t->errorText())); qApp->exit(4); }
            if (stopAfter && t->downloadedTotal() >= stopAfter) {
                printf("RESULT: reached %s, stopping\n", qPrintable(human(t->downloadedTotal())));
                s->shutdown();
                qApp->exit(0);
                return;
            }
            if (t->state() == Torrent::Seeding && finishedAt < 0) {
                finishedAt = elapsed;
                printf("RESULT: finished %s in %d s\n", qPrintable(t->name()), elapsed);
                foreach (const QVariant &f, t->filesInfo())
                    printf("  file %s %s\n", qPrintable(f.toMap()["path"].toString()), qPrintable(human(f.toMap()["size"].toDouble())));
            }
        }
        fflush(stdout);
        if (finishedAt >= 0 && elapsed - finishedAt >= seedFor) { s->shutdown(); qApp->exit(0); }
        if (seconds && elapsed >= seconds) { printf("TIMEOUT\n"); s->shutdown(); qApp->exit(2); }
    }
};

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QStringList a = app.arguments();
    a.removeFirst();
    QString out = "dl", data = "session", ca = QString(SRCDIR) + "/../certs/cacert.pem", target, fetch;
    bool insecure = false, dht = true, seq = false;
    Cli cli;
    int limit = 0, enc = 1;
    bool upnp = true;
    for (int i = 0; i < a.size(); ++i) {
        QString o = a.at(i);
        if (o == "--out") out = a.value(++i);
        else if (o == "--data") data = a.value(++i);
        else if (o == "--ca") ca = a.value(++i);
        else if (o == "--insecure") insecure = true;
        else if (o == "--seconds") cli.seconds = a.value(++i).toInt();
        else if (o == "--no-dht") dht = false;
        else if (o == "--limit-kib") limit = a.value(++i).toInt();
        else if (o == "--stop-after-bytes") cli.stopAfter = a.value(++i).toLongLong();
        else if (o == "--seed") cli.seedFor = a.value(++i).toInt();
        else if (o == "--sequential") seq = true;
        else if (o == "--fetch") fetch = a.value(++i);
        else if (o == "--encryption") { QString e = a.value(++i); enc = e == "off" ? 0 : e == "require" ? 2 : 1; }
        else if (o == "--no-upnp") upnp = false;
        else target = o;
    }
    QFile caf(ca);
    if (caf.open(QIODevice::ReadOnly)) HttpRequest::setCaBundle(caf.readAll());
    HttpRequest::setVerifyPeer(!insecure);
    printf("%s\n", qPrintable(HttpRequest::tlsInfo()));

    if (!fetch.isEmpty()) {
        HttpRequest r;
        QObject::connect(&r, SIGNAL(finished(HttpRequest*)), &cli, SLOT(fetched(HttpRequest*)));
        r.get(fetch.toUtf8(), 20000);
        return app.exec();
    }
    if (target.isEmpty()) { fprintf(stderr, "usage: torrentcli [options] <magnet|url|file>\n"); return 64; }

    Session s(QDir(data).absolutePath());
    SessionSettings st = s.settings();
    st.downloadDir = QDir(out).absolutePath();
    st.dht = dht;
    st.downloadLimitKiB = limit;
    st.encryption = enc;
    st.upnp = upnp;
    s.setSettings(st);
    cli.s = &s;
    QObject::connect(&s, SIGNAL(addFailed(QString)), &cli, SLOT(failed(QString)));
    QObject::connect(&s, SIGNAL(message(QString)), &cli, SLOT(msg(QString)));
    QObject::connect(&s, SIGNAL(upnpChanged()), &cli, SLOT(upnp()));
    s.start();
    s.add(target);
    if (seq) foreach (Torrent *t, s.torrents()) t->setSequential(true);
    QTimer timer;
    QObject::connect(&timer, SIGNAL(timeout()), &cli, SLOT(tick()));
    timer.start(1000);
    return app.exec();
}

#include "torrentcli.moc"
