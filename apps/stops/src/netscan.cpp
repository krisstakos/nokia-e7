#include "netscan.h"
#include <QTimer>

#ifdef Q_OS_SYMBIAN
#include <e32base.h>
#include <etel3rdparty.h>
#include <rconnmon.h>

class ScanEngine : public CActive
{
public:
    explicit ScanEngine(NetScan *owner)
        : CActive(EPriorityLow), m_owner(owner), m_state(Idle), m_tel(0), m_infoPckg(m_info),
          m_monOpen(false), m_wlan(0), m_ptr(0, 0)
    {
        CActiveScheduler::Add(this);
        // either source may be missing: the other one still works
        TRAPD(err, m_tel = CTelephony::NewL());
        if (err != KErrNone)
            m_tel = 0;
        TRAP(err, m_mon.ConnectL());
        m_monOpen = err == KErrNone;
        if (m_monOpen) {
            TRAP(err, m_wlan = new (ELeave) CConnMonWlanNetworksPtrArrayPckg(16 * 1024));
            if (err == KErrNone)
                m_ptr.Set(m_wlan->Buf()->Des());
        }
    }
    ~ScanEngine()
    {
        Cancel();
        delete m_wlan;
        if (m_monOpen)
            m_mon.Close();
        delete m_tel;
    }
    void start()
    {
        if (IsActive() || m_state != Idle)
            return;
        m_scan = Scan();
        if (m_tel) {
            m_state = Cell;
            m_tel->GetCurrentNetworkInfo(iStatus, m_infoPckg);
            SetActive();
        } else {
            scanWifi();
        }
    }

private:
    enum State { Idle, Cell, Wifi };

    void scanWifi()
    {
        if (m_monOpen && m_wlan) {
            m_state = Wifi;
            m_ptr.Zero();
            m_mon.GetPckgAttribute(EBearerIdWLAN, 0, KWlanNetworks, m_ptr, iStatus);
            SetActive();
        } else {
            finish();
        }
    }

    void finish()
    {
        m_state = Idle;
        m_owner->done(m_scan);
    }

    static int number(const TDesC &d)
    {
        TLex lex(d);
        TInt v = 0;
        return lex.Val(v) == KErrNone ? v : -1;
    }

    void readWifiL()
    {
        RConnMonWlanNetworksPtrArray nets;
        m_wlan->UnpackToL(nets);
        _LIT(KNoMap, "_nomap");
        for (TInt i = 0; i < nets.Count(); ++i) {
            CConnMonWlanNetwork *w = nets[i];
            const TBuf8<CConnMonWlanNetwork::KWlanBssId> mac = w->WlanBssid();
            // not: owners who opted out, phones' hotspots and made-up MACs
            if (mac.Length() == 6 && !(mac[0] & 2) && w->Name().Right(KNoMap().Length()).CompareF(KNoMap) != 0) {
                AccessPoint ap;
                ap.mac = 0;
                for (int k = 0; k < 6; ++k)
                    ap.mac = (ap.mac << 8) | mac[k];
                ap.dbm = -int(w->SignalStrength());
                m_scan.wifi.append(ap);
            }
        }
        nets.ResetAndDestroy();
        nets.Close();
    }

    void RunL()
    {
        if (m_state == Cell) {
            if (iStatus.Int() == KErrNone && m_info.iCellId != 0
                && (m_info.iMode == CTelephony::ENetworkModeGsm || m_info.iMode == CTelephony::ENetworkModeWcdma)) {
                const int mcc = number(m_info.iCountryCode), mnc = number(m_info.iNetworkId);
                if (mcc > 0 && mnc >= 0) {
                    m_scan.mcc = mcc;
                    m_scan.mnc = mnc;
                    m_scan.lac = m_info.iLocationAreaCode;
                    m_scan.cell = m_info.iCellId;
                    m_scan.wcdma = m_info.iMode == CTelephony::ENetworkModeWcdma;
                }
            }
            scanWifi();
        } else if (m_state == Wifi) {
            TInt err = iStatus.Int();
            if (err == KErrNone)
                TRAP(err, readWifiL());
            m_scan.wifiError = err;
            finish();
        }
    }
    void DoCancel()
    {
        if (m_state == Cell)
            m_tel->CancelAsync(CTelephony::EGetCurrentNetworkInfoCancel);
        else if (m_state == Wifi)
            m_mon.CancelAsyncRequest(EConnMonGetPckgAttribute);
    }
    TInt RunError(TInt) { finish(); return KErrNone; }

    NetScan *m_owner;
    State m_state;
    CTelephony *m_tel;
    CTelephony::TNetworkInfoV1 m_info;
    CTelephony::TNetworkInfoV1Pckg m_infoPckg;
    RConnectionMonitor m_mon;
    bool m_monOpen;
    CConnMonWlanNetworksPtrArrayPckg *m_wlan;
    TPtr m_ptr;
    Scan m_scan;
};
#else
class ScanEngine : public QObject
{
public:
    explicit ScanEngine(NetScan *owner) : m_owner(owner) {}
    void start() { m_owner->done(Scan()); }
    NetScan *m_owner;
};
#endif

NetScan::NetScan(QObject *parent) : QObject(parent), m_engine(0) {}
NetScan::~NetScan() { delete m_engine; }

void NetScan::start()
{
    if (!m_engine)
        m_engine = new ScanEngine(this);
    m_engine->start();
}
