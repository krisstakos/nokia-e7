// Where the phone is: GPS, and until that has a good fix the Wi-Fi networks
// and the cell around it. Those are looked up in the phone's own list first
// (every place seen before, also learnt from the GPS), then at beaconDB.
#ifndef LOCATOR_H
#define LOCATOR_H

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QTimer>
#include "netscan.h"


class HttpJob;
class Gps;
class JobQueue;

struct Fix {
    enum Source { None, Saved, Cell, Wifi, Gps };
    Fix() : lat(0), lon(0), acc(0), source(None) {}
    double lat, lon;
    double acc;             // metres
    Source source;
    bool isValid() const { return source != None; }
};

class Locator : public QObject
{
    Q_OBJECT
public:
    enum { JobKind = 20 };
    Locator(JobQueue *net, const QString &cacheFile, QObject *parent = 0);
    ~Locator();
    void setSaved(double lat, double lon);      // the last place of the last run
    void start();
    void stop();                                // in the background
    void answer(HttpJob *job);                  // beaconDB's, a JobKind job
    const Fix &fix() const { return m_fix; }
    void save();
    // What the search is at, for the time without a fix: "GPS: 3 satellites"
    QString status() const;

signals:
    void changed();

private slots:
    void onGps(double lat, double lon, double acc);
    void onLastKnown(double lat, double lon, double acc, int age);
    void onScan();
    void tick();

private:
    struct Place { float lat, lon, acc; uint day; };
    typedef QHash<quint64, Place> Places;
    void combine();
    void setNet(double lat, double lon, double acc, Fix::Source s);
    void learn(quint64 key, double lat, double lon, double acc);
    bool lookUp(const Scan &s, Fix *out) const;
    void load();
    bool gpsFresh() const;

    JobQueue *m_net;
    QString m_file;
    Gps *m_gpsSource;
    NetScan *m_scan;
    QTimer m_timer;
    Fix m_fix, m_gps, m_netFix, m_saved;
    QElapsedTimer m_clock;
    qint64 m_gpsAt, m_netAt, m_scanAt, m_askedAt;
    Scan m_asked;           // the scan beaconDB was asked about
    bool m_asking, m_running, m_dirty;
    Places m_places;
    qint64 m_learnAt;
    QString m_fake;         // test hook: <data dir>/fake-position.txt
};

#endif
