#include "transit.h"

#include <QFile>
#include <QtAlgorithms>
#include <math.h>
#include <string.h>

static const int kRec[] = { 1, 8, 0, 16, 40, 24, 2, 8, 2, 4, 4, 4, 8, 4 };

int Transit::peekBaseDay(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return 0;
    const QByteArray h = f.read(32);
    if (h.size() < 32 || !h.startsWith("TRN1"))
        return 0;
    return int(g32(reinterpret_cast<const uchar *>(h.constData()) + 24));
}

bool Transit::load(const QString &path, QString *error)
{
    m_base = 0;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        *error = f.errorString();
        return false;
    }
    m_data = f.readAll();
    const int size = m_data.size();
    const uchar *b = reinterpret_cast<const uchar *>(m_data.constData());
    *error = "Damaged timetable file";
    if (size < 32 + 8 * (TripIdx + 1) || memcmp(b, "TRN1", 4))
        return false;
    m_baseDay = int(g32(b + 24));
    m_days = g16(b + 28);
    m_svcBytes = g16(b + 30);
    const int sections = qMin(int(SectionCount), int(g16(b + 6) - 32) / 8);
    if (sections <= TripIdx)
        return false;
    for (int i = 0; i < SectionCount; ++i) {
        m_off[i] = 0;
        m_count[i] = 0;
        if (i >= sections)
            continue;
        m_off[i] = g32(b + 32 + 8 * i);
        m_count[i] = int(g32(b + 36 + 8 * i));
        const int rec = i == Services ? m_svcBytes : kRec[i];
        if (m_count[i] < 0 || m_off[i] > quint32(size)
            || qint64(m_count[i]) * rec > qint64(size) - m_off[i])
            return false;
    }
    m_base = b;

    const int n = stopCount();
    m_nextInGroup.fill(-1, n);
    m_searchKeys.clear();
    m_searchKeys.resize(n);
    for (int s = n - 1; s >= 0; --s) {
        const int g = group(s);
        if (g != s) {
            m_nextInGroup[s] = m_nextInGroup[g];
            m_nextInGroup[g] = s;
        } else {
            m_searchKeys[s] = latinKey(name(s));
        }
    }
    error->clear();
    return true;
}

const uchar *Transit::rawPtr(quint32 ref, int *len) const
{
    *len = 0;
    if (!m_base || ref == 0 || ref >= quint32(m_count[Strings]))
        return 0;
    const uchar *p = m_base + m_off[Strings] + ref;
    *len = qMin(int(p[0]), int(m_count[Strings] - ref - 1));
    return p + 1;
}

QByteArray Transit::raw(quint32 ref) const
{
    int len;
    const uchar *p = rawPtr(ref, &len);
    return p ? QByteArray(reinterpret_cast<const char *>(p), len) : QByteArray();
}

QString Transit::str(quint32 ref) const
{
    int len;
    const uchar *p = rawPtr(ref, &len);
    return p ? QString::fromUtf8(reinterpret_cast<const char *>(p), len) : QString();
}

int Transit::mainKind(int s) const
{
    const int k = kinds(s);
    static const int order[] = { Metro, Train, Tram, Trolleybus, Bus, OtherKind };
    for (int i = 0; i < 6; ++i)
        if (k & (1 << order[i]))
            return order[i];
    return Bus;
}

QString Transit::name(int s) const
{
    QString n = str(g32(stop(s) + 8));
    if (n.isEmpty()) {
        static const char *const names[] = { "Bus stop", "Trolleybus stop", "Tram stop",
                                             "Metro station", "Train station", "Stop" };
        n = QLatin1String(names[mainKind(s)]);
    }
    // "Сердика Ii": a Roman number the feed wrote as a word
    const int sp = n.lastIndexOf(' ') + 1;
    const QString last = n.mid(sp);
    if (last == "Ii" || last == "Iii" || last == "Iv")
        n = n.left(sp) + last.toUpper();
    return n;
}

int Transit::group(int s) const
{
    const int g = g16(stop(s) + 20);
    return g < stopCount() ? g : s;
}

QString Transit::key(int s) const
{
    const QByteArray id = gtfsId(s);
    if (!id.isEmpty())
        return QString::fromUtf8(id);
    return QString("osm:%1,%2").arg(lat(s)).arg(lon(s));
}

int Transit::findKey(const QString &key) const
{
    for (int s = 0; s < stopCount(); ++s) {
        if (!isMarker(s))
            continue;
        if (key.startsWith("osm:")) {
            if (!hasTimetable(s) && this->key(s) == key)
                return s;
            continue;
        }
        for (int m = s; m >= 0; m = m_nextInGroup[m])
            if (QString::fromUtf8(gtfsId(m)) == key)
                return s;
    }
    return -1;
}

quint32 Transit::routeColor(int r) const
{
    const uchar *p = rt(r) + 9;
    return (p[0] << 16) | (p[1] << 8) | p[2];
}

quint32 Transit::routeTextColor(int r) const
{
    const uchar *p = rt(r) + 12;
    return (p[0] << 16) | (p[1] << 8) | p[2];
}

int Transit::schedAt(int p, int tip, int i, int back) const
{
    const uchar *r = pat(p);
    const int n = g16(r + 2);
    const uchar *t = m_base + m_off[Times] + 2 * (g32(r + 20) + tip * n + i);
    return int(g16(t)) * 60 - back * 86400;
}

bool Transit::serviceOn(int service, int day) const
{
    if (day < 0 || day >= m_days || service >= m_count[Services])
        return false;
    const uchar *p = m_base + m_off[Services] + service * m_svcBytes;
    return (p[day >> 3] >> (day & 7)) & 1;
}

int Transit::compareId(int i, const QByteArray &id, int maxLen) const
{
    const int trip = tripAtIndex(i);
    int len;
    const uchar *p = rawPtr(g32(m_base + m_off[Trips] + 8 * trip + 4), &len);
    len = qMin(len, maxLen);
    const int c = memcmp(p, id.constData(), qMin(len, id.size()));
    return c ? c : len - id.size();
}

int Transit::findTrip(const QByteArray &id) const
{
    int lo = 0, hi = m_count[TripIdx] - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const int c = compareId(mid, id, 255);
        if (c == 0)
            return tripAtIndex(mid);
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

void Transit::tripPrefixRange(const QByteArray &prefix, int *lo, int *hi) const
{
    for (int k = 0; k < 2; ++k) {
        int a = 0, b = m_count[TripIdx];
        while (a < b) {
            const int mid = (a + b) / 2;
            const int c = compareId(mid, prefix, prefix.size());
            if (c < 0 || (k && c == 0))
                a = mid + 1;
            else
                b = mid;
        }
        *(k ? hi : lo) = a;
    }
}

QDate Transit::baseDate() const { return QDate(1970, 1, 1).addDays(m_baseDay); }
int Transit::dayIndex(const QDate &d) const { return QDate(1970, 1, 1).daysTo(d) - m_baseDay; }

QByteArray Transit::realtimeUrl() const
{
    for (int i = 0; m_base && i < m_count[Feeds]; ++i) {
        const QByteArray u = raw(g32(m_base + m_off[Feeds] + 8 * i + 4));
        if (!u.isEmpty())
            return u;
    }
    return QByteArray();
}

void Transit::departures(int s, int day, int from, int to, QVector<Departure> &out) const
{
    for (int m = group(s); m >= 0; m = m_nextInGroup[m]) {
        const uchar *rec = stop(m);
        const quint32 sp0 = g32(rec + 24);
        const int spn = g16(rec + 28);
        for (int k = 0; k < spn; ++k) {
            const uchar *sp = m_base + m_off[StopPat] + 4 * (sp0 + k);
            const int p = g16(sp), idx = g16(sp + 2);
            if (idx >= patternStopCount(p) - 1)
                continue;       // the last stop: arrivals only
            const int t0 = patternTripStart(p), tn = patternTripCount(p);
            for (int t = 0; t < tn; ++t) {
                const int day0 = schedAt(p, t, idx, 0);
                for (int back = -1; back <= 1; ++back) {    // also tomorrow's, late in the evening
                    const int secs = day0 - back * 86400;
                    if (secs < from || secs > to || !serviceOn(tripService(t0 + t), day - back))
                        continue;
                    Departure d;
                    d.trip = t0 + t;
                    d.pattern = p;
                    d.stop = m;
                    d.idx = idx;
                    d.back = back;
                    d.sched = secs;
                    d.live = Departure::NoTime;
                    out.append(d);
                }
            }
        }
    }
}

double Transit::dist(int lat1, int lon1, int lat2, int lon2)
{
    const double c = cos(lat1 * 1e-5 * 3.14159265358979 / 180);
    const double dy = (lat1 - lat2) * 1.11195, dx = (lon1 - lon2) * 1.11195 * c;
    return sqrt(dx * dx + dy * dy);
}

static bool nearer(const NearStop &a, const NearStop &b) { return a.dist < b.dist; }

QVector<NearStop> Transit::nearest(int la, int lo, int maxDist, int maxCount) const
{
    QVector<NearStop> out;
    if (!m_base)
        return out;
    const double c = cos(la * 1e-5 * 3.14159265358979 / 180);
    const int dLat = int(maxDist / 1.11195) + 1, dLon = int(maxDist / (1.11195 * qMax(0.1, c))) + 1;
    for (int s = 0; s < stopCount(); ++s) {
        if (qAbs(lat(s) - la) > dLat || qAbs(lon(s) - lo) > dLon || !isMarker(s))
            continue;
        const double d = dist(la, lo, lat(s), lon(s));
        if (d > maxDist)
            continue;
        NearStop n;
        n.stop = s;
        n.dist = int(d);
        out.append(n);
    }
    qStableSort(out.begin(), out.end(), nearer);
    if (out.size() > maxCount)
        out.resize(maxCount);
    return out;
}

// Bulgarian transliteration (the official one), so the E7's Latin keyboard
// finds Cyrillic names
QByteArray Transit::latinKey(const QString &s)
{
    static const char *const abc[32] = {
        "a", "b", "v", "g", "d", "e", "zh", "z", "i", "y", "k", "l", "m", "n", "o", "p",
        "r", "s", "t", "u", "f", "h", "ts", "ch", "sh", "sht", "a", "y", "y", "e", "yu", "ya" };
    QByteArray out;
    out.reserve(s.size() + 8);
    bool space = true;
    for (int i = 0; i < s.size(); ++i) {
        const ushort c = s.at(i).toLower().unicode();
        if (c >= 0x430 && c <= 0x44f) {
            out += abc[c - 0x430];
            space = false;
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            out += char(c == 'w' ? 'v' : c);
            space = false;
        } else if (!space) {
            out += ' ';
            space = true;
        }
    }
    return out;
}

namespace {
struct Match { int stop; int rank; double dist; };
bool better(const Match &a, const Match &b)
{
    return a.rank != b.rank ? a.rank < b.rank : a.dist < b.dist;
}
}

QVector<int> Transit::search(const QString &text, int la, int lo, int maxCount) const
{
    QVector<int> out;
    const QByteArray q = latinKey(text).trimmed();
    if (!m_base || q.isEmpty())
        return out;
    bool digits = true;
    for (int i = 0; i < q.size(); ++i)
        digits = digits && q.at(i) >= '0' && q.at(i) <= '9';
    QVector<Match> found;
    for (int s = 0; s < stopCount(); ++s) {
        if (!isMarker(s))
            continue;
        Match m;
        m.stop = s;
        m.rank = -1;
        if (digits) {           // stop codes: "0786", also typed as "786"
            QByteArray code = this->code(s).toLatin1();
            if (code == q)
                m.rank = 0;
            else {
                while (code.startsWith('0')) code.remove(0, 1);
                QByteArray qq = q;
                while (qq.startsWith('0')) qq.remove(0, 1);
                if (!qq.isEmpty() && code == qq) m.rank = 0;
                else if (!code.isEmpty() && this->code(s).toLatin1().startsWith(q)) m.rank = 2;
            }
        }
        if (m.rank < 0) {
            const QByteArray &k = m_searchKeys.at(s);
            const int at = k.indexOf(q);
            if (at < 0)
                continue;
            m.rank = at == 0 ? 1 : k.at(at - 1) == ' ' ? 2 : 3;
        }
        if (!hasTimetable(s))
            m.rank += 4;        // the ones with departures first
        m.dist = dist(la, lo, lat(s), lon(s));
        found.append(m);
    }
    qSort(found.begin(), found.end(), better);
    for (int i = 0; i < found.size() && i < maxCount; ++i)
        out.append(found.at(i).stop);
    return out;
}
