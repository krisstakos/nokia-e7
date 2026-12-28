#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QTextStream>
#include <QStringList>
#include <QtAlgorithms>
#include "live.h"

static QTextStream out(stdout);
static QByteArray readFile(const char *n) { QFile f(n); f.open(QIODevice::ReadOnly); return f.readAll(); }
static QString hm(int s) { s = (s + 86400) % 86400; return QString("%1:%2:%3").arg(s / 3600, 2, 10, QChar('0')).arg(s / 60 % 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0')); }

int main(int argc, char **argv)
{
    out.setCodec("UTF-8");
    Transit t;
    QString err;
    if (argc < 4 || !t.load(argv[1], &err)) { out << "load: " << err << endl; return 1; }
    const uint mtime = 0; Q_UNUSED(mtime);
    const QDateTime now = QDateTime::currentDateTime();
    const int secs = QTime(0, 0).secsTo(now.time());
    const qint64 midnight = qint64(now.toTime_t()) - secs;
    const int day = t.dayIndex(now.date());
    out << t.stopCount() << " stops, timetable " << t.baseDate().toString(Qt::ISODate) << " + " << t.dayCount()
        << " days, today " << day << ", url " << t.realtimeUrl() << endl;

    LiveData vp, tu;
    QElapsedTimer c; c.start();
    const bool a = vp.parse(readFile(argv[2]), t, secs, midnight, day);
    const int ms = c.restart();
    const bool b = tu.parse(readFile(argv[3]), t, secs, midnight, day);
    out << "positions ok " << a << " vehicles " << vp.vehicles << " trips " << vp.trips.size() << " guessed " << vp.guessed
        << " (" << ms << " ms); updates ok " << b << " trips " << tu.trips.size() << " guessed " << tu.guessed << endl;
    QVector<int> diff;
    for (int i = 0; i < vp.trips.size(); ++i)
        if (const LiveTrip *u = tu.find(vp.trips.at(i).trip))
            diff.append(qAbs(u->delay - vp.trips.at(i).delay));
    qSort(diff);
    if (diff.size())
        out << "delay from positions against the operator's prediction, s: median " << diff.at(diff.size() / 2)
            << ", 90% " << diff.at(diff.size() * 9 / 10) << " of " << diff.size() << endl;

    const int la = 4269770, lo = 2332190;       // centre of Sofia
    QVector<NearStop> near = t.nearest(la, lo, 600, 6);
    for (int i = 0; i < near.size(); ++i) {
        const int s = near.at(i).stop;
        QVector<Departure> d;
        c.restart();
        vp.departures(t, s, day, secs, 7200, d);
        out << near.at(i).dist << " m  " << t.name(s) << " (" << t.code(s) << ") " << d.size() << " departures in 2 h, "
            << c.elapsed() << " ms, key " << t.key(s) << " -> " << (t.findKey(t.key(s)) == s) << endl;
        for (int k = 0; k < qMin(5, d.size()); ++k)
            out << "    " << t.line(t.route(d.at(k).pattern)) << " -> " << t.headsign(d.at(k).pattern) << "  "
                << hm(d.at(k).sched) << (d.at(k).isLive() ? " live " + hm(d.at(k).live) : QString()) << endl;
    }
    const char *const q[] = { "slaveykov", "orlov most", "0574", "serdika", "ЛЪВОВ", "студентски" };
    for (int i = 0; i < 6; ++i) {
        const QVector<int> r = t.search(QString::fromUtf8(q[i]), la, lo, 3);
        out << QString::fromUtf8(q[i]) << ":";
        for (int k = 0; k < r.size(); ++k) out << "  " << t.name(r.at(k)) << " (" << t.code(r.at(k)) << ")";
        out << endl;
    }
    return 0;
}
