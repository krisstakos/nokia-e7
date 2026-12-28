// The phone's default positioning module, used as S60Maps does it: through
// the native API, so that satellites show before there is a fix. Elsewhere
// than on Symbian there is no GPS.
#ifndef GPS_H
#define GPS_H

#include <QObject>

class GpsEngine;

class Gps : public QObject
{
    Q_OBJECT
public:
    explicit Gps(QObject *parent = 0);
    ~Gps();
    void start();
    void stop();
    int error() const { return m_error; }       // Symbian code, 0: working
    int satellites() const { return m_satellites; }     // heard now
signals:
    void position(double lat, double lon, double acc);
    // once at the start: the place the phone (any app) was at last
    void lastKnown(double lat, double lon, double acc, int ageSecs);
private:
    friend class GpsEngine;
    GpsEngine *m_engine;
    int m_error, m_satellites;
};

#endif
