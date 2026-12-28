#include "gps.h"

#ifdef Q_OS_SYMBIAN
#include <e32base.h>
#include <e32math.h>
#include <lbs.h>
#include <lbssatellite.h>

class GpsEngine : public CActive
{
public:
    explicit GpsEngine(Gps *owner) : CActive(EPriorityStandard), m_owner(owner), m_running(false), m_useSat(false), m_askedLast(false), m_last(false)
    {
        CActiveScheduler::Add(this);
        m_serverOpen = (m_owner->m_error = m_server.Connect()) == KErrNone;
        m_open = false;
    }
    ~GpsEngine()
    {
        stop();
        if (m_serverOpen)
            m_server.Close();
    }
    void start()
    {
        m_running = true;
        if (!m_serverOpen || IsActive())
            return;
        if (!m_open) {
            TPositionModuleId id;
            TInt err = m_server.GetDefaultModuleId(id);
            TPositionModuleInfo info;
            if (err == KErrNone)
                err = m_server.GetModuleInfoById(id, info);
            if (err == KErrNone)
                err = m_positioner.Open(m_server, id);
            if (err == KErrNone) {
                m_open = true;
                m_useSat = info.ClassesSupported(EPositionInfoFamily) & EPositionSatelliteInfoClass;
                err = m_positioner.SetRequestor(CRequestor::ERequestorService, CRequestor::EFormatApplication, _L("Stops"));
            }
            if (err == KErrNone) {
                TPositionUpdateOptions o;
                o.SetUpdateInterval(TTimeIntervalMicroSeconds(1000000));
                o.SetUpdateTimeOut(TTimeIntervalMicroSeconds(2000000));
                o.SetMaxUpdateAge(TTimeIntervalMicroSeconds(0));
                o.SetAcceptPartialUpdates(ETrue);
                err = m_positioner.SetUpdateOptions(o);
            }
            m_owner->m_error = err;
            if (err != KErrNone) {
                close();
                return;
            }
        }
        request();
    }
    void stop()
    {
        m_running = false;
        Cancel();
        close();                // lets the receiver sleep
        m_owner->m_satellites = 0;
    }

private:
    void close()
    {
        if (m_open)
            m_positioner.Close();
        m_open = false;
    }
    void request()
    {
        if (!m_askedLast) {     // first of all: where the phone was last
            m_askedLast = m_last = true;
            m_positioner.GetLastKnownPosition(m_plain, iStatus);
            SetActive();
            return;
        }
        if (m_useSat)
            m_positioner.NotifyPositionUpdate(m_sat, iStatus);
        else
            m_positioner.NotifyPositionUpdate(m_plain, iStatus);
        SetActive();
    }
    void RunL()
    {
        const TInt s = iStatus.Int();
        TPosition p;
        if (m_last) {
            m_last = false;
            if (s == KErrNone) {
                m_plain.GetPosition(p);
                TTime now;
                now.UniversalTime();
                TTimeIntervalSeconds age;
                const bool timed = now.SecondsFrom(p.Time(), age) == KErrNone && age.Int() >= 0;
                const TReal32 a = p.HorizontalAccuracy();
                if (!Math::IsNaN(p.Latitude()) && !Math::IsNaN(p.Longitude()))
                    emit m_owner->lastKnown(p.Latitude(), p.Longitude(), Math::IsNaN(a) || a <= 0 ? 100 : a,
                                            timed ? age.Int() : KMaxTInt);
            }
            if (m_running && !IsActive())
                request();
            return;
        }
        const bool got = s == KErrNone;
        if (got || s == KPositionPartialUpdate) {
            if (m_useSat)
                m_owner->m_satellites = m_sat.NumSatellitesInView();
            if (got) {
                if (m_useSat)
                    m_sat.GetPosition(p);
                else
                    m_plain.GetPosition(p);
            }
        }
        const bool lasting = s != KErrNone && s != KPositionPartialUpdate && s != KErrTimedOut && s != KPositionQualityLoss;
        m_owner->m_error = lasting ? s : KErrNone;
        if (lasting)
            close();            // Locator starts it again
        else if (m_running)
            request();
        if (got && !Math::IsNaN(p.Latitude()) && !Math::IsNaN(p.Longitude())) {
            const TReal32 a = p.HorizontalAccuracy();
            emit m_owner->position(p.Latitude(), p.Longitude(), Math::IsNaN(a) || a <= 0 ? 60 : a);
        }
    }
    void DoCancel()
    {
        m_positioner.CancelRequest(m_last ? EPositionerGetLastKnownPosition : EPositionerNotifyPositionUpdate);
        m_last = false;
    }

    Gps *m_owner;
    RPositionServer m_server;
    RPositioner m_positioner;
    TPositionSatelliteInfo m_sat;
    TPositionInfo m_plain;
    bool m_serverOpen, m_open, m_running, m_useSat, m_askedLast, m_last;
};

#else
class GpsEngine
{
public:
    explicit GpsEngine(Gps *) {}
    void start() {}
    void stop() {}
};
#endif

Gps::Gps(QObject *parent) : QObject(parent), m_error(0), m_satellites(0) { m_engine = new GpsEngine(this); }
Gps::~Gps() { delete m_engine; }
void Gps::start() { m_engine->start(); }
void Gps::stop() { m_engine->stop(); }
