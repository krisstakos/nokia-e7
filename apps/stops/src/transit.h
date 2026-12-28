// Reader for the .trn public transport files of S60Maps (timetable + stops),
// made by sources/s60-maps/tools/transit/extract_transit.py; the format is
// described there. Everything stays in one block of memory, read in place.
#ifndef TRANSIT_H
#define TRANSIT_H

#include <QByteArray>
#include <QDate>
#include <QString>
#include <QVector>

enum Kind { Bus, Trolleybus, Tram, Metro, Train, OtherKind, KindCount };

struct Departure {
    int trip;       // global trip index
    int pattern;
    int stop;       // the platform (a stop of the group)
    int idx;        // of `stop` in the pattern
    int back;       // 1: a trip of yesterday's service day
    int sched;      // seconds after today's local midnight
    int live;       // same, NoTime: no live prediction
    enum { NoTime = -0x7fffffff };
    bool isLive() const { return live != NoTime; }
    int time() const { return isLive() ? live : sched; }
};

struct NearStop { int stop; int dist; };

class Transit
{
public:
    Transit() : m_base(0) {}

    // EFalse + *error when the file is unusable; safe to call in a thread
    bool load(const QString &path, QString *error);
    bool isLoaded() const { return m_base != 0; }
    // base day of a file without reading it all (0: not a .trn)
    static int peekBaseDay(const QString &path);

    int stopCount() const { return m_count[Stops]; }
    int lat(int s) const { return int(g32(stop(s))); }          // 1e-5 degrees
    int lon(int s) const { return int(g32(stop(s) + 4)); }
    QString name(int s) const;
    QString code(int s) const { return str(g32(stop(s) + 12)); }
    QByteArray gtfsId(int s) const { return raw(g32(stop(s) + 16)); }
    int group(int s) const;
    bool isMarker(int s) const { return group(s) == s; }
    int kinds(int s) const { return stop(s)[22]; }              // bit per Kind
    bool hasTimetable(int s) const { return stop(s)[23] != 255; }
    QString osmLines(int s) const { return str(g32(stop(s) + 36)); }
    // Stable id for favourites, survives a new file
    QString key(int s) const;
    int findKey(const QString &key) const;                      // -1
    int mainKind(int s) const;

    int route(int pattern) const { return g16(pat(pattern)); }
    QString headsign(int pattern) const { return str(g32(pat(pattern) + 4)); }
    QString line(int route) const { return str(g32(rt(route))); }
    int routeKind(int route) const { return rt(route)[8]; }
    quint32 routeColor(int route) const;                        // 0xRRGGBB
    quint32 routeTextColor(int route) const;

    int patternStopCount(int p) const { return g16(pat(p) + 2); }
    int patternStop(int p, int i) const
        { return g16(m_base + m_off[PStops] + 2 * (g32(pat(p) + 8) + i)); }
    int patternTripStart(int p) const { return int(g32(pat(p) + 12)); }
    int patternTripCount(int p) const { return g16(pat(p) + 16); }
    int tripPattern(int t) const { return g16(m_base + m_off[Trips] + 8 * t + 2); }
    int tripService(int t) const { return g16(m_base + m_off[Trips] + 8 * t); }
    int tripCount() const { return m_count[Trips]; }
    // seconds after today's midnight; tip: trip index in its pattern
    int schedAt(int p, int tip, int i, int back) const;
    bool serviceOn(int service, int day) const;

    int findTrip(const QByteArray &gtfsTripId) const;           // -1
    // [lo, hi) in the id-sorted trip index of the ids starting with prefix
    void tripPrefixRange(const QByteArray &prefix, int *lo, int *hi) const;
    int tripAtIndex(int i) const { return int(g32(m_base + m_off[TripIdx] + 4 * i)); }

    int dayIndex(const QDate &d) const;
    int dayCount() const { return m_days; }
    QDate baseDate() const;
    QByteArray realtimeUrl() const;                             // empty: none

    // Timetable departures of the whole stop group, from..to (seconds after
    // midnight of service day `day`), unsorted
    void departures(int s, int day, int from, int to, QVector<Departure> &out) const;
    // Marker stops around a point, nearest first
    QVector<NearStop> nearest(int lat, int lon, int maxDist, int maxCount) const;
    // Markers matching a name or code (Latin or Cyrillic input)
    QVector<int> search(const QString &text, int lat, int lon, int maxCount) const;

    static double dist(int lat1, int lon1, int lat2, int lon2); // metres
    static QByteArray latinKey(const QString &s);               // lower-case, transliterated

private:
    enum Section { Strings, Feeds, Services, Routes, Stops, Patterns, PStops, Trips,
                   Times, StopPat, Walks, TripIdx, ShapePts, PsShape, SectionCount };
    static unsigned g16(const uchar *p) { return p[0] | (p[1] << 8); }
    static quint32 g32(const uchar *p)
        { return p[0] | (p[1] << 8) | (p[2] << 16) | (quint32(p[3]) << 24); }
    const uchar *stop(int s) const { return m_base + m_off[Stops] + 40 * s; }
    const uchar *pat(int p) const { return m_base + m_off[Patterns] + 24 * p; }
    const uchar *rt(int r) const { return m_base + m_off[Routes] + 16 * r; }
    QByteArray raw(quint32 ref) const;
    const uchar *rawPtr(quint32 ref, int *len) const;
    QString str(quint32 ref) const;
    int compareId(int idxEntry, const QByteArray &id, int maxLen) const;

    QByteArray m_data;
    const uchar *m_base;
    quint32 m_off[SectionCount];
    int m_count[SectionCount];
    int m_baseDay, m_days, m_svcBytes;
    QVector<int> m_nextInGroup;     // platforms of a marker: a linked list
    QVector<QByteArray> m_searchKeys; // per marker, made in load()
};

#endif
