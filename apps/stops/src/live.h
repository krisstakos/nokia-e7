// The vehicles on the road, from the city's GTFS-realtime feed: a delay per
// running trip. Works with vehicle positions (Sofia: ~45 KB; the delay is
// where the vehicle is against the timetable) and with trip updates (~600 KB:
// the operator's own prediction).
#ifndef LIVE_H
#define LIVE_H

#include <QByteArray>
#include <QVector>
#include "transit.h"

struct LiveTrip {
    int trip;
    int next;       // pattern index of the next stop; the ones before are passed
    int delay;      // seconds
    int back;       // 1: the trip of yesterday's service day
    int lat, lon;   // 1e-5 degrees, 0/0: unknown
};

class LiveData
{
public:
    LiveData() : vehicles(0), guessed(0) {}
    // nowSecs: local seconds after midnight, midnightUtc: POSIX time of it,
    // day: service day index of today
    bool parse(const QByteArray &feed, const Transit &t, int nowSecs, qint64 midnightUtc, int day);
    const LiveTrip *find(int trip) const;
    // Departures of a stop from `from` on for `window` seconds with the live
    // times in, sorted; vehicles that have passed are out, late ones are in
    void departures(const Transit &t, int stop, int day, int from, int window,
                    QVector<Departure> &out) const;

    QVector<LiveTrip> trips;    // sorted by trip
    int vehicles;               // in the feed
    int guessed;                // matched by line and time: the id is not in our file
};

#endif
