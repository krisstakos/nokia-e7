#include "live.h"

#include <QSet>
#include <QtAlgorithms>
#include <string.h>

namespace {

// Protocol buffers: just what the realtime feeds need. A damaged message
// ends the reader (ok = false).
class Pb
{
public:
    Pb(const char *p, int n) : m_p(reinterpret_cast<const uchar *>(p)), m_end(m_p + n), ok(true) {}
    explicit Pb(const QByteArray &b)
        : m_p(reinterpret_cast<const uchar *>(b.constData())), m_end(m_p + b.size()), ok(true) {}
    bool next()
    {
        if (!ok || m_p >= m_end)
            return false;
        const quint64 key = varint();
        field = int(key >> 3);
        wire = int(key & 7);
        quint64 len = 0;
        switch (wire) {
        case 0: value = varint(); return ok;
        case 1: len = 8; break;
        case 5: len = 4; break;
        case 2: len = varint(); break;
        default: ok = false;
        }
        if (!ok || len > quint64(m_end - m_p))
            return ok = false;
        data = reinterpret_cast<const char *>(m_p);
        size = int(len);
        m_p += size;
        return true;
    }
    Pb sub() const { return Pb(data, size); }
    QByteArray bytes() const { return QByteArray(data, size); }
    float number() const { float f; memcpy(&f, data, 4); return f; }

    int field, wire;
    quint64 value;
    const char *data;
    int size;
private:
    quint64 varint()
    {
        quint64 v = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (m_p >= m_end)
                break;
            const uchar b = *m_p++;
            v |= quint64(b & 0x7f) << shift;
            if (!(b & 0x80))
                return v;
        }
        ok = false;
        return 0;
    }
    const uchar *m_p, *m_end;
public:
    bool ok;
};

bool byTrip(const LiveTrip &a, const LiveTrip &b) { return a.trip < b.trip; }
bool byTime(const Departure &a, const Departure &b) { return a.time() < b.time(); }

int patternIndex(const Transit &t, int pattern, const QByteArray &stopId)
{
    const int n = t.patternStopCount(pattern);
    for (int i = 0; i < n; ++i)
        if (t.gtfsId(t.patternStop(pattern, i)) == stopId)
            return i;
    return -1;
}

int nearestBack(const Transit &t, int p, int tip, int idx, int at)
{
    return qAbs(at - t.schedAt(p, tip, idx, 1)) < qAbs(at - t.schedAt(p, tip, idx, 0)) ? 1 : 0;
}

// What one entity of the feed says
struct Seen {
    QByteArray tripId, stopId;
    qint64 time;        // POSIX
    int delay, status;
    bool hasDelay, update;
    int lat, lon;
};

void event(Pb e, qint64 &time, int &delay, bool &has)
{
    while (e.next()) {
        if (e.field == 2 && e.wire == 0)
            time = qint64(e.value);
        else if (e.field == 1 && e.wire == 0) {
            delay = int(qint32(quint32(e.value)));
            has = true;
        }
    }
}

void readEntity(Pb r, Seen &s)
{
    while (r.next()) {
        if (r.field == 1 && r.wire == 2) {
            Pb d = r.sub();
            while (d.next())
                if (d.field == 1 && d.wire == 2)
                    s.tripId = d.bytes();
        } else if (s.update && r.field == 2 && r.wire == 2 && s.stopId.isEmpty()) {
            Pb u = r.sub();     // the first stop_time_update: the next stop
            qint64 arr = 0, dep = 0;
            int dArr = 0, dDep = 0;
            bool hArr = false, hDep = false;
            while (u.next()) {
                if (u.wire != 2)
                    continue;
                if (u.field == 2) event(u.sub(), arr, dArr, hArr);
                else if (u.field == 3) event(u.sub(), dep, dDep, hDep);
                else if (u.field == 4) s.stopId = u.bytes();
            }
            s.time = dep ? dep : arr;
            s.hasDelay = !s.time && (hDep || hArr);
            s.delay = hDep ? dDep : dArr;
        } else if (!s.update) {
            if (r.field == 2 && r.wire == 2) {
                Pb p = r.sub();
                while (p.next()) {
                    if (p.wire == 5 && p.field == 1) s.lat = qRound(p.number() * 1e5f);
                    else if (p.wire == 5 && p.field == 2) s.lon = qRound(p.number() * 1e5f);
                }
            } else if (r.field == 4 && r.wire == 0)
                s.status = int(r.value);        // 0 incoming at, 1 stopped at, 2 in transit to
            else if (r.field == 5 && r.wire == 0)
                s.time = qint64(r.value);
            else if (r.field == 7 && r.wire == 2)
                s.stopId = r.bytes();
        }
    }
}

// The delay of trip `tip` of pattern p, heading for stop index j
void measure(const Transit &t, const Seen &s, int p, int tip, int j, int at, int now, LiveTrip &out)
{
    out.next = j;
    if (s.update) {
        out.back = nearestBack(t, p, tip, j, s.hasDelay ? now : at);
        out.delay = s.hasDelay ? s.delay : at - t.schedAt(p, tip, j, out.back);
        return;
    }
    out.back = nearestBack(t, p, tip, j, at);
    const int sj = t.schedAt(p, tip, j, out.back);
    if (s.status == 1 || j == 0) {      // waits at the stop / for the start
        out.delay = qMax(0, at - sj);
        return;
    }
    const int si = t.schedAt(p, tip, j - 1, out.back);
    double frac = 0.5;                  // between the stops: by the distances
    if (s.lat || s.lon) {
        const int a = t.patternStop(p, j - 1), c = t.patternStop(p, j);
        const double da = Transit::dist(t.lat(a), t.lon(a), s.lat, s.lon);
        const double dc = Transit::dist(t.lat(c), t.lon(c), s.lat, s.lon);
        if (da + dc > 1)
            frac = da / (da + dc);
    }
    out.delay = at - (si + int(frac * (sj - si)));
}

} // namespace

bool LiveData::parse(const QByteArray &feed, const Transit &t, int now, qint64 midnightUtc, int day)
{
    trips.clear();
    vehicles = guessed = 0;
    QVector<Seen> unknown;
    QSet<int> used;
    Pb f(feed);
    while (f.next()) {
        if (f.field != 2 || f.wire != 2)
            continue;                   // FeedMessage.entity
        Pb e = f.sub();
        while (e.next()) {
            if (e.wire != 2 || (e.field != 3 && e.field != 4))
                continue;               // trip_update (3), vehicle (4)
            Seen s;
            s.time = 0;
            s.delay = 0;
            s.status = 2;
            s.hasDelay = false;
            s.update = e.field == 3;
            s.lat = s.lon = 0;
            readEntity(e.sub(), s);
            if (s.tripId.isEmpty() || s.stopId.isEmpty() || (s.update && !s.time && !s.hasDelay))
                continue;
            ++vehicles;
            const int trip = t.findTrip(s.tripId);
            const int p = trip < 0 ? -1 : t.tripPattern(trip);
            const int j = p < 0 ? -1 : patternIndex(t, p, s.stopId);
            if (j < 0) {
                unknown.append(s);
                continue;
            }
            const int at = s.time ? int(s.time - midnightUtc) : now;
            LiveTrip l;
            l.trip = trip;
            l.lat = s.lat;
            l.lon = s.lon;
            measure(t, s, p, trip - t.patternTripStart(p), j, at, now, l);
            // hours off: a wrong match, or the phone's clock or time zone is wrong
            if (l.delay > 2 * 3600 || l.delay < -20 * 60 || used.contains(trip))
                continue;
            used.insert(trip);
            trips.append(l);
        }
    }
    if (!f.ok)
        return false;

    // Trips the city renumbered since our file was made (about a fifth after
    // a month): the trip of the same line through that stop nearest in time
    for (int u = 0; u < unknown.size(); ++u) {
        const Seen &s = unknown.at(u);
        const int dash = s.tripId.indexOf('-');
        if (dash <= 0)
            continue;
        int lo, hi;
        t.tripPrefixRange(s.tripId.left(dash + 1), &lo, &hi);
        const int at = s.time ? int(s.time - midnightUtc) : now;
        LiveTrip best;
        best.trip = -1;
        best.delay = 7 * 60;            // further off: not this one
        int lastPattern = -1, j = -1;
        for (int i = lo; i < hi; ++i) {
            const int trip = t.tripAtIndex(i), p = t.tripPattern(trip);
            if (p != lastPattern) {
                lastPattern = p;
                j = patternIndex(t, p, s.stopId);
            }
            if (j < 0)
                continue;
            const int tip = trip - t.patternTripStart(p);
            const int back = nearestBack(t, p, tip, j, at);
            if (qAbs(at - t.schedAt(p, tip, j, back)) > 15 * 60
                || !t.serviceOn(t.tripService(trip), day - back) || used.contains(trip))
                continue;
            LiveTrip l;
            l.trip = trip;
            l.lat = s.lat;
            l.lon = s.lon;
            measure(t, s, p, tip, j, at, now, l);
            if (qAbs(l.delay) < qAbs(best.delay))
                best = l;
        }
        if (best.trip >= 0) {
            used.insert(best.trip);
            trips.append(best);
            ++guessed;
        }
    }
    qSort(trips.begin(), trips.end(), byTrip);
    return true;
}

const LiveTrip *LiveData::find(int trip) const
{
    int lo = 0, hi = trips.size() - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const LiveTrip &l = trips.at(mid);
        if (l.trip == trip)
            return &l;
        if (l.trip < trip)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return 0;
}

void LiveData::departures(const Transit &t, int stop, int day, int from, int window,
                          QVector<Departure> &out) const
{
    // up to 45 min late from before the window, 15 min early from after it
    QVector<Departure> all;
    const bool live = !trips.isEmpty();
    t.departures(stop, day, live ? from - 45 * 60 : from, from + window + (live ? 15 * 60 : 0), all);
    out.clear();
    for (int i = 0; i < all.size(); ++i) {
        Departure d = all.at(i);
        const LiveTrip *l = live ? find(d.trip) : 0;
        if (l && l->back == d.back) {
            if (d.idx < l->next)
                continue;               // gone
            // never in the past: it is still on its way here
            d.live = qMax(from, d.sched + l->delay);
        }
        if (d.time() < from || d.time() > from + window)
            continue;
        out.append(d);
    }
    qStableSort(out.begin(), out.end(), byTime);
}
