// The cell the phone is on and the Wi-Fi networks it hears, without
// connecting to any (as S60Maps' NetLocator does it). Phone only; elsewhere
// a scan finds nothing.
#ifndef NETSCAN_H
#define NETSCAN_H

#include <QByteArray>
#include <QObject>
#include <QVector>

struct AccessPoint { quint64 mac; int dbm; };

struct Scan {
    Scan() : mcc(0), mnc(0), lac(0), cell(0), wcdma(false), wifiError(0) {}
    int mcc, mnc;
    uint lac, cell;                 // cell 0: none
    bool wcdma;
    QVector<AccessPoint> wifi;
    int wifiError;                  // Symbian code
    quint64 cellKey() const         // never equal to a MAC: bit 63
        { return cell ? (Q_UINT64_C(1) << 63) | (quint64(mcc * 1000 + mnc) << 44) | ((quint64(lac) << 28) ^ cell) : 0; }
};

class ScanEngine;

class NetScan : public QObject
{
    Q_OBJECT
public:
    explicit NetScan(QObject *parent = 0);
    ~NetScan();
    void start();                   // finished() follows; ignored while running
    const Scan &result() const { return m_result; }
signals:
    void finished();
private:
    friend class ScanEngine;
    void done(const Scan &s) { m_result = s; emit finished(); }
    Scan m_result;
    ScanEngine *m_engine;
};

#endif
