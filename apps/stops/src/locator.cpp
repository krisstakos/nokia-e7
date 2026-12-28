#include "locator.h"
#include "gps.h"
#include "jobs.h"

#include <QDataStream>
#include <QDate>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <math.h>
#include "transit.h"

static const double kGoodGps = 35;      // m: no need for the network then
static const int kGpsMaxAge = 20000;    // ms
static const int kNetMaxAge = 120000;
static const int kMaxPlaces = 6000;

static uint today() { return uint(QDate(2020, 1, 1).daysTo(QDate::currentDate())); }
static double metres(const Fix &a, const Fix &b)
{
    return Transit::dist(int(a.lat * 1e5), int(a.lon * 1e5), int(b.lat * 1e5), int(b.lon * 1e5));
}

Locator::Locator(JobQueue *net, const QString &cacheFile, QObject *parent)
    : QObject(parent), m_net(net), m_file(cacheFile), m_gpsSource(0), m_scan(new NetScan(this)),
      m_gpsAt(0), m_netAt(0), m_scanAt(-1000000), m_askedAt(-1000000), m_asking(false), m_running(false), m_dirty(false),
      m_learnAt(-1000000)
{
    m_clock.start();
    connect(m_scan, SIGNAL(finished()), this, SLOT(onScan()));
    connect(&m_timer, SIGNAL(timeout()), this, SLOT(tick()));
    load();
    m_fake = QFileInfo(cacheFile).path() + "/fake-position.txt";
}

Locator::~Locator() { save(); }

void Locator::setSaved(double lat, double lon)
{
    m_saved.lat = lat;
    m_saved.lon = lon;
    m_saved.acc = 3000;
    m_saved.source = Fix::Saved;
    combine();
}

void Locator::start()
{
    if (m_running)
        return;
    m_running = true;
    if (!m_gpsSource) {
        m_gpsSource = new Gps(this);
        connect(m_gpsSource, SIGNAL(position(double,double,double)), this, SLOT(onGps(double,double,double)));
        connect(m_gpsSource, SIGNAL(lastKnown(double,double,double,int)), this, SLOT(onLastKnown(double,double,double,int)));
    }
    m_gpsSource->start();
    m_scanAt = -1000000;        // look around now
    m_timer.start(2000);
    tick();
}

void Locator::onLastKnown(double lat, double lon, double acc, int age)
{
    if (age < 120 && !m_netFix.isValid())
        setNet(lat, lon, acc + 1.5 * age, Fix::Wifi);
    else if (m_fix.source < Fix::Cell)
        setSaved(lat, lon);
}

void Locator::stop()
{
    if (!m_running)
        return;
    m_running = false;
    m_timer.stop();
    if (m_gpsSource)
        m_gpsSource->stop();
    save();
}

bool Locator::gpsFresh() const
{
    return m_gps.isValid() && m_clock.elapsed() - m_gpsAt < kGpsMaxAge;
}

void Locator::tick()
{
    QFile f(m_fake);
    if (f.exists() && f.open(QIODevice::ReadOnly)) {    // "lat lon accuracy": tests in the emulator
        const QStringList w = QString::fromLatin1(f.readAll()).simplified().split(' ');
        if (w.size() >= 3) {
            m_gps.lat = w.at(0).toDouble();
            m_gps.lon = w.at(1).toDouble();
            m_gps.acc = w.at(2).toDouble();
            m_gps.source = Fix::Gps;
            m_gpsAt = m_clock.elapsed();
        }
    }
    if (m_gpsSource && m_gpsSource->error())
        m_gpsSource->start();   // positioning may have been turned on meanwhile
    // Quickly until something is found, then every 12 s without the GPS, 45 s
    // beside a weak one. A good one teaches us where the networks around are.
    const bool fresh = gpsFresh();
    const int every = !fresh ? (m_fix.source < Fix::Cell ? 4000 : 12000) : m_gps.acc > kGoodGps ? 45000 : 30000;
    if (m_clock.elapsed() - m_scanAt >= every) {
        m_scanAt = m_clock.elapsed();
        m_scan->start();
    }
    combine();
    if (m_fix.source < Fix::Cell)
        emit changed();         // the status text
}

void Locator::onGps(double lat, double lon, double acc)
{
    m_gps.lat = lat;
    m_gps.lon = lon;
    m_gps.acc = acc;
    m_gps.source = Fix::Gps;
    m_gpsAt = m_clock.elapsed();
    if (acc <= kGoodGps && m_gpsAt - m_learnAt > 60000) {
        m_learnAt = m_gpsAt;
        m_scanAt = m_gpsAt;
        m_scan->start();        // remember the networks here for the next time
    }
    combine();
}

void Locator::onScan()
{
    const Scan &s = m_scan->result();
    if (s.wifiError == -16)
        // the system's scanner was busy: again with the next tick, or a bit
        // later when there is a place to show already
        m_scanAt = m_fix.source < Fix::Cell ? -1000000 : m_clock.elapsed() - 6000;
    if (gpsFresh() && m_gps.acc <= kGoodGps) {
        for (int i = 0; i < s.wifi.size(); ++i)
            learn(s.wifi.at(i).mac, m_gps.lat, m_gps.lon, qMax(40.0, m_gps.acc));
        if (s.cell)
            learn(s.cellKey(), m_gps.lat, m_gps.lon, 700);
        return;
    }
    Fix known;
    if (lookUp(s, &known)) {
        setNet(known.lat, known.lon, known.acc, known.source);
        if (known.source == Fix::Wifi)
            return;             // as good as what the server would say
    }
    if (m_asking && m_clock.elapsed() - m_askedAt < 40000)
        return;
    if (s.wifi.size() < 2 && (!s.cell || known.isValid()))
        return;                 // nothing (new) to ask
    QByteArray json = "{\"considerIp\":false";
    if (s.wifi.size() >= 2) {
        json += ",\"wifiAccessPoints\":[";
        for (int i = 0; i < s.wifi.size() && i < 20; ++i) {
            const AccessPoint &a = s.wifi.at(i);
            QByteArray mac;
            for (int k = 5; k >= 0; --k)
                mac += QByteArray::number(int((a.mac >> (8 * k)) & 255), 16).rightJustified(2, '0') + (k ? ":" : "");
            json += (i ? ",{\"macAddress\":\"" : "{\"macAddress\":\"") + mac + "\",\"signalStrength\":"
                + QByteArray::number(a.dbm) + "}";
        }
        json += "]";
    }
    if (s.cell)
        json += QByteArray(",\"cellTowers\":[{\"radioType\":\"") + (s.wcdma ? "wcdma" : "gsm")
            + "\",\"mobileCountryCode\":" + QByteArray::number(s.mcc)
            + ",\"mobileNetworkCode\":" + QByteArray::number(s.mnc)
            + ",\"locationAreaCode\":" + QByteArray::number(s.lac)
            + ",\"cellId\":" + QByteArray::number(s.cell) + "}]";
    json += "}";
    HttpJob *j = new HttpJob(JobKind, 20, "https://api.beacondb.net/v1/geolocate");
    j->postBody = json;
    j->timeoutMs = 10000;
    m_asked = s;
    m_asking = true;
    m_askedAt = m_clock.elapsed();
    m_net->add(j);
}

static double jsonNumber(const QByteArray &json, const char *name)
{
    int at = json.indexOf(QByteArray("\"") + name + "\"");
    if (at < 0)
        return 1e9;
    at = json.indexOf(':', at) + 1;
    int end = at;
    while (end < json.size() && json.at(end) != ',' && json.at(end) != '}')
        ++end;
    bool ok;
    const double v = json.mid(at, end - at).trimmed().toDouble(&ok);
    return at > 0 && ok ? v : 1e9;
}

void Locator::answer(HttpJob *job)
{
    m_asking = false;
    if (job->status != 200)
        return;
    const double lat = jsonNumber(job->body, "lat"), lon = jsonNumber(job->body, "lng"),
                 acc = jsonNumber(job->body, "accuracy");
    if (qAbs(lat) > 90 || qAbs(lon) > 180 || acc <= 0 || acc > 50000)
        return;
    // A radius of kilometres is the cell's, whatever was sent
    const bool wifi = m_asked.wifi.size() >= 2 && acc < 500;
    if (wifi)
        for (int i = 0; i < m_asked.wifi.size(); ++i)
            learn(m_asked.wifi.at(i).mac, lat, lon, acc);
    else if (m_asked.cell)
        learn(m_asked.cellKey(), lat, lon, acc);
    setNet(lat, lon, acc, wifi ? Fix::Wifi : Fix::Cell);
}

QString Locator::status() const
{
    if (m_gpsSource && m_gpsSource->error())
        return QString("GPS is off (%1)").arg(m_gpsSource->error());
    const int sat = m_gpsSource ? m_gpsSource->satellites() : 0;
    return sat > 0 ? QString::fromUtf8("Finding you… %1 sat.").arg(sat) : QString::fromUtf8("Finding you…");
}

void Locator::setNet(double lat, double lon, double acc, Fix::Source s)
{
    m_netFix.lat = lat;
    m_netFix.lon = lon;
    m_netFix.acc = acc;
    m_netFix.source = s;
    m_netAt = m_clock.elapsed();
    combine();
}

// GPS and network fix weighted by their accuracy when they agree, the more
// accurate one when they don't
void Locator::combine()
{
    Fix f;
    const bool gps = gpsFresh();
    const bool net = m_netFix.isValid() && m_clock.elapsed() - m_netAt < kNetMaxAge;
    if (gps) {
        f = m_gps;
        const double a = m_gps.acc, b = net ? m_netFix.acc : 0;
        if (net && a > b / 2) {
            if (metres(m_gps, m_netFix) <= a + b) {
                const double w = b * b / (a * a + b * b);
                f.lat = w * m_gps.lat + (1 - w) * m_netFix.lat;
                f.lon = w * m_gps.lon + (1 - w) * m_netFix.lon;
                f.acc = a * b / sqrt(a * a + b * b);
            } else if (b < a) {
                f = m_netFix;
            }
        }
    } else if (net) {
        f = m_netFix;
    } else if (m_fix.source >= Fix::Cell) {
        return;                 // nothing newer: stay
    } else {
        f = m_saved;
    }
    if (!f.isValid() || (f.source == m_fix.source && qAbs(f.acc - m_fix.acc) < 1 && metres(f, m_fix) < 1))
        return;
    m_fix = f;
    emit changed();
}

void Locator::learn(quint64 key, double lat, double lon, double acc)
{
    Places::iterator it = m_places.find(key);
    Place p;
    p.lat = float(lat);
    p.lon = float(lon);
    p.acc = float(acc);
    p.day = today();
    if (it != m_places.end()) {
        const Place &o = it.value();
        // heard from several spots: drift to their middle; moved house: start over
        if (Transit::dist(int(o.lat * 1e5), int(o.lon * 1e5), int(lat * 1e5), int(lon * 1e5)) < 2 * (o.acc + acc)) {
            p.lat = float(o.lat * 0.7 + lat * 0.3);
            p.lon = float(o.lon * 0.7 + lon * 0.3);
            p.acc = float(qMin(double(o.acc), acc));
        }
        it.value() = p;
    } else {
        if (m_places.size() >= kMaxPlaces) {    // the ones not seen for long go
            QList<uint> days;
            foreach (const Place &q, m_places)
                days.append(q.day);
            qSort(days);
            const uint limit = days.at(days.size() / 4);
            for (Places::iterator i = m_places.begin(); i != m_places.end();)
                if (i.value().day <= limit && m_places.size() > kMaxPlaces / 2) i = m_places.erase(i);
                else ++i;
        }
        m_places.insert(key, p);
    }
    m_dirty = true;
}

bool Locator::lookUp(const Scan &s, Fix *out) const
{
    // the known networks, the loud ones count more
    double sw = 0, la = 0, lo = 0, acc = 0;
    int n = 0;
    const uint day = today();
    QVector<Place> seen;
    for (int i = 0; i < s.wifi.size(); ++i) {
        Places::const_iterator it = m_places.constFind(s.wifi.at(i).mac);
        if (it == m_places.constEnd() || day - it.value().day > 120)
            continue;
        const Place &p = it.value();
        const double w = pow(10.0, (s.wifi.at(i).dbm + 100) / 30.0) / p.acc;
        sw += w;
        la += w * p.lat;
        lo += w * p.lon;
        acc += w * p.acc;
        seen.append(p);
        ++n;
    }
    if (n >= 2 && n * 3 >= s.wifi.size()) {
        Fix f;
        f.lat = la / sw;
        f.lon = lo / sw;
        double spread = 0;
        for (int i = 0; i < seen.size(); ++i)
            spread = qMax(spread, Transit::dist(int(f.lat * 1e5), int(f.lon * 1e5),
                                                int(seen.at(i).lat * 1e5), int(seen.at(i).lon * 1e5)));
        if (spread < 400) {
            f.acc = qMax(40.0, qMax(acc / sw, spread / 2));
            f.source = Fix::Wifi;
            *out = f;
            return true;
        }
    }
    Places::const_iterator it = s.cell ? m_places.constFind(s.cellKey()) : m_places.constEnd();
    if (it == m_places.constEnd())
        return false;
    out->lat = it.value().lat;
    out->lon = it.value().lon;
    out->acc = it.value().acc;
    out->source = Fix::Cell;
    return true;
}

void Locator::load()
{
    QFile f(m_file);
    if (!f.open(QIODevice::ReadOnly))
        return;
    QDataStream s(&f);
    s.setVersion(QDataStream::Qt_4_7);
    s.setFloatingPointPrecision(QDataStream::SinglePrecision);
    quint32 magic = 0, n = 0;
    s >> magic >> n;
    if (magic != 0x53544f50)
        return;
    for (quint32 i = 0; i < n && s.status() == QDataStream::Ok && i < quint32(kMaxPlaces); ++i) {
        quint64 key;
        Place p;
        quint32 day;
        s >> key >> p.lat >> p.lon >> p.acc >> day;
        p.day = day;
        if (s.status() == QDataStream::Ok)
            m_places.insert(key, p);
    }
}

void Locator::save()
{
    if (!m_dirty)
        return;
    const QString tmp = m_file + ".new";
    QFile f(tmp);
    if (!f.open(QIODevice::WriteOnly))
        return;
    QDataStream s(&f);
    s.setVersion(QDataStream::Qt_4_7);
    s.setFloatingPointPrecision(QDataStream::SinglePrecision);
    s << quint32(0x53544f50) << quint32(m_places.size());
    for (Places::const_iterator i = m_places.constBegin(); i != m_places.constEnd(); ++i)
        s << i.key() << i.value().lat << i.value().lon << i.value().acc << quint32(i.value().day);
    f.close();
    if (f.error() != QFile::NoError)
        return;
    QFile::remove(m_file);
    QFile::rename(tmp, m_file);
    m_dirty = false;
}
