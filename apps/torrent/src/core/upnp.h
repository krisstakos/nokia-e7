// UPnP IGD port mapping: asks the Wi-Fi router to forward our listening port
// (TCP for peers, UDP for DHT) so other peers can connect to the phone.
//   SSDP M-SEARCH -> device description (LOCATION) -> WANIPConnection /
//   WANPPPConnection control URL -> SOAP AddPortMapping + GetExternalIPAddress.
// Mappings are leased for an hour and renewed every 30 minutes, so a crashed
// app doesn't leave a forward behind for long. (NAT-PMP/PCP would need the
// gateway address, which Qt 4 can't tell us.)
#ifndef UPNP_H
#define UPNP_H

#include <QObject>
#include <QHostAddress>
#include <QStringList>

class QUdpSocket;
class QTimer;
class HttpRequest;

class Upnp : public QObject
{
    Q_OBJECT
public:
    enum State { Idle, Discovering, Mapping, Mapped, NoRouter, Failed };

    explicit Upnp(QObject *parent = 0);
    ~Upnp();

    void start(quint16 port);     // discover + map; call again after a port change
    // Removes the mappings. waitMs > 0 waits that long for the router (use at exit,
    // when there is no event loop to deliver the requests later).
    void stop(int waitMs = 0);

    State state() const { return m_state; }
    QString status() const;       // one line for the UI
    QString externalIp() const { return m_externalIp; }
    QString routerName() const { return m_routerName; }

signals:
    void changed();
    void deletesDone();

private slots:
    void search();
    void onDatagram();
    void onSearchTimeout();
    void onDescription(HttpRequest *r);
    void onSoap(HttpRequest *r);
    void renew();

private:
    void setState(State s, const QString &error = QString());
    void addMapping(const QByteArray &proto, int lease);
    void soap(const QByteArray &action, const QByteArray &args, const QByteArray &tag);
    void tryNextLocation();

    QUdpSocket *m_udp;
    QTimer *m_searchTimer;
    QTimer *m_renewTimer;
    State m_state;
    quint16 m_port;
    int m_searches;
    int m_lease;
    QStringList m_locations;       // routers that answered, not tried yet
    QStringList m_tried;
    bool m_fetching;
    int m_deletes;                 // DeletePortMapping requests in flight
    QByteArray m_controlUrl;
    QByteArray m_service;
    QHostAddress m_localIp;
    QString m_externalIp;
    QString m_routerName;
    QString m_error;
    HttpRequest *m_lastReq;
    int m_pending;                 // SOAP requests in flight for this round
    bool m_tcpOk, m_udpOk;
};

#endif
