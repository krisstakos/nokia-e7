#include "upnp.h"
#include "httpclient.h"
#include <QEventLoop>
#include <QRegExp>
#include <QTimer>
#include <QUdpSocket>
#include <QUrl>
#include <QVariant>

namespace {
const char kDesc[] = "E7 Torrent";
const int kLease = 3600;                 // seconds; renewed every half lease

// <tag>value</tag>, ignoring an XML namespace prefix.
QString xmlValue(const QByteArray &xml, const char *tag, int from = 0)
{
    QRegExp re(QString("<(?:[A-Za-z0-9_]+:)?%1>\\s*([^<]*)\\s*</").arg(tag));
    int i = re.indexIn(QString::fromUtf8(xml), from);
    return i < 0 ? QString() : re.cap(1).trimmed();
}

QByteArray header(const QByteArray &msg, const QByteArray &name)
{
    foreach (const QByteArray &line, msg.split('\n')) {
        int c = line.indexOf(':');
        if (c > 0 && line.left(c).trimmed().toLower() == name) return line.mid(c + 1).trimmed();
    }
    return QByteArray();
}
}

Upnp::Upnp(QObject *parent)
    : QObject(parent), m_udp(0), m_searchTimer(new QTimer(this)), m_renewTimer(new QTimer(this)),
      m_state(Idle), m_port(0), m_searches(0), m_lease(kLease), m_fetching(false), m_deletes(0), m_lastReq(0), m_pending(0), m_tcpOk(false), m_udpOk(false)
{
    m_searchTimer->setSingleShot(true);
    connect(m_searchTimer, SIGNAL(timeout()), this, SLOT(onSearchTimeout()));
    connect(m_renewTimer, SIGNAL(timeout()), this, SLOT(renew()));
}

Upnp::~Upnp()
{
}

void Upnp::setState(State s, const QString &error)
{
    m_state = s;
    m_error = error;
    emit changed();
}

QString Upnp::status() const
{
    switch (m_state) {
    case Idle: return tr("Off");
    case Discovering: return tr("Looking for the router…");
    case Mapping: return tr("Opening port %1…").arg(m_port);
    case Mapped:
        return m_externalIp.isEmpty() ? tr("Port %1 open").arg(m_port)
                                      : tr("Port %1 open on %2").arg(m_port).arg(m_externalIp);
    case NoRouter: return tr("No UPnP router found");
    case Failed: return tr("Router refused: %1").arg(m_error);
    }
    return QString();
}

void Upnp::start(quint16 port)
{
    if (m_state == Mapped && port != m_port) stop();
    m_port = port;
    m_searches = 0;
    m_locations.clear();
    m_tried.clear();
    m_fetching = false;
    m_controlUrl.clear();
    m_externalIp.clear();
    m_lease = kLease;
    m_renewTimer->stop();
    if (!m_udp) {
        m_udp = new QUdpSocket(this);
        connect(m_udp, SIGNAL(readyRead()), this, SLOT(onDatagram()));
        m_udp->bind(QHostAddress(QHostAddress::Any), 0);
    }
    setState(Discovering);
    search();
}

void Upnp::search()
{
    // Ask for both IGD versions and the connection services directly: some
    // routers only answer one of them.
    static const char *targets[] = {
        "urn:schemas-upnp-org:device:InternetGatewayDevice:1",
        "urn:schemas-upnp-org:device:InternetGatewayDevice:2",
        "urn:schemas-upnp-org:service:WANIPConnection:1",
        "urn:schemas-upnp-org:service:WANPPPConnection:1",
    };
    for (unsigned i = 0; i < sizeof targets / sizeof *targets; ++i) {
        QByteArray msg = "M-SEARCH * HTTP/1.1\r\n"
                         "HOST: 239.255.255.250:1900\r\n"
                         "MAN: \"ssdp:discover\"\r\n"
                         "MX: 2\r\n"
                         "ST: ";
        msg += targets[i];
        msg += "\r\n\r\n";
        m_udp->writeDatagram(msg, QHostAddress("239.255.255.250"), 1900);
    }
    ++m_searches;
    m_searchTimer->start(2500);
}

void Upnp::onDatagram()
{
    while (m_udp && m_udp->hasPendingDatagrams()) {
        QByteArray d;
        d.resize(int(m_udp->pendingDatagramSize()));
        m_udp->readDatagram(d.data(), d.size());
        if (m_state != Discovering) continue;
        QByteArray loc = header(d, "location");
        QByteArray st = header(d, "st");
        if (loc.isEmpty() || !loc.startsWith("http://")) continue;
        if (!st.contains("InternetGatewayDevice") && !st.contains("WANIPConnection")
            && !st.contains("WANPPPConnection")) continue;
        QString l = QString::fromLatin1(loc);
        if (m_locations.contains(l) || m_tried.contains(l)) continue;
        m_locations << l;
        if (!m_fetching) {
            m_searchTimer->stop();
            tryNextLocation();
        }
    }
}

void Upnp::onSearchTimeout()
{
    if (m_state != Discovering || m_fetching || !m_locations.isEmpty()) return;
    if (m_searches < 3) { search(); return; }
    setState(NoRouter);
}

void Upnp::tryNextLocation()
{
    m_fetching = false;
    if (m_locations.isEmpty()) {
        // more answers may still come in while the search runs
        if (m_searches < 3 && !m_searchTimer->isActive()) m_searchTimer->start(2500);
        else if (!m_searchTimer->isActive()) setState(NoRouter);
        return;
    }
    QString loc = m_locations.takeFirst();
    m_tried << loc;
    m_fetching = true;
    HttpRequest *r = new HttpRequest(this);
    connect(r, SIGNAL(finished(HttpRequest*)), this, SLOT(onDescription(HttpRequest*)));
    r->get(loc.toLatin1(), 8000);
}

void Upnp::onDescription(HttpRequest *r)
{
    r->deleteLater();
    m_fetching = false;
    if (m_state != Discovering) return;
    const QByteArray xml = r->body();
    if (r->status() != 200 || xml.isEmpty()) { tryNextLocation(); return; }

    // Walk the <service> blocks; take the first WAN connection service.
    int pos = 0;
    QByteArray service, control;
    while ((pos = xml.indexOf("<service>", pos)) >= 0) {
        int end = xml.indexOf("</service>", pos);
        if (end < 0) break;
        QByteArray block = xml.mid(pos, end - pos);
        pos = end;
        QString type = xmlValue(block, "serviceType");
        if (type.startsWith("urn:schemas-upnp-org:service:WANIPConnection:")
            || type.startsWith("urn:schemas-upnp-org:service:WANPPPConnection:")) {
            service = type.toLatin1();
            control = xmlValue(block, "controlURL").toLatin1();
            if (type.contains("WANIPConnection")) break;   // prefer IP over PPP
        }
    }
    if (service.isEmpty() || control.isEmpty()) { tryNextLocation(); return; }

    // controlURL may be relative to URLBase or to the description's address.
    QUrl base(QString::fromLatin1(r->url()));
    QString urlBase = xmlValue(xml, "URLBase");
    if (!urlBase.isEmpty()) base = QUrl(urlBase);
    QUrl ctl = base.resolved(QUrl(QString::fromLatin1(control)));
    m_controlUrl = ctl.toEncoded();
    m_service = service;
    m_localIp = r->localAddress();
    m_routerName = xmlValue(xml, "friendlyName");
    if (m_localIp.isNull() || m_localIp.protocol() != QAbstractSocket::IPv4Protocol) {
        setState(Failed, tr("no local IPv4 address"));
        return;
    }
    m_searchTimer->stop();
    setState(Mapping);
    renew();
}

void Upnp::renew()
{
    if (m_controlUrl.isEmpty()) return;
    m_pending = 0;
    m_tcpOk = m_udpOk = false;
    m_error.clear();
    addMapping("TCP", m_lease);
    addMapping("UDP", m_lease);
    soap("GetExternalIPAddress", QByteArray(), "ip");
}

void Upnp::addMapping(const QByteArray &proto, int lease)
{
    QByteArray p = QByteArray::number(m_port);
    QByteArray args = "<NewRemoteHost></NewRemoteHost>"
                      "<NewExternalPort>" + p + "</NewExternalPort>"
                      "<NewProtocol>" + proto + "</NewProtocol>"
                      "<NewInternalPort>" + p + "</NewInternalPort>"
                      "<NewInternalClient>" + m_localIp.toString().toLatin1() + "</NewInternalClient>"
                      "<NewEnabled>1</NewEnabled>"
                      "<NewPortMappingDescription>" + QByteArray(kDesc) + "</NewPortMappingDescription>"
                      "<NewLeaseDuration>" + QByteArray::number(lease) + "</NewLeaseDuration>";
    soap("AddPortMapping", args, "add" + proto);
    m_lastReq->setProperty("upnpLease", lease);
}

void Upnp::soap(const QByteArray &action, const QByteArray &args, const QByteArray &tag)
{
    QByteArray body = "<?xml version=\"1.0\"?>\r\n"
                      "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                      "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>"
                      "<u:" + action + " xmlns:u=\"" + m_service + "\">" + args + "</u:" + action + ">"
                      "</s:Body></s:Envelope>\r\n";
    QByteArray headers = "Content-Type: text/xml; charset=\"utf-8\"\r\n"
                         "SOAPAction: \"" + m_service + "#" + action + "\"\r\n";
    HttpRequest *r = new HttpRequest(this);
    r->setProperty("upnpTag", tag);
    connect(r, SIGNAL(finished(HttpRequest*)), this, SLOT(onSoap(HttpRequest*)));
    m_lastReq = r;
    r->post(m_controlUrl, body, headers, 8000);
    if (tag.startsWith("add")) ++m_pending;
}

void Upnp::onSoap(HttpRequest *r)
{
    r->deleteLater();
    QByteArray tag = r->property("upnpTag").toByteArray();
    if (tag == "del") { if (--m_deletes <= 0) emit deletesDone(); return; }
    if (tag == "ip") {
        if (r->status() == 200) {
            m_externalIp = xmlValue(r->body(), "NewExternalIPAddress");
            emit changed();
        }
        return;
    }
    if (m_state != Mapping && m_state != Mapped) return;
    --m_pending;
    bool ok = r->status() == 200;
    if (!ok) {
        QString code = xmlValue(r->body(), "errorCode");
        QString desc = xmlValue(r->body(), "errorDescription");
        if (code == "725" && r->property("upnpLease").toInt() != 0) {
            // OnlyPermanentLeasesSupported: map without a lease (removed on exit).
            m_lease = 0;
            addMapping(tag.mid(3), 0);
            return;
        }
        if (m_error.isEmpty() || m_state != Failed)
            m_error = code.isEmpty() ? (r->error().isEmpty() ? QString("HTTP %1").arg(r->status()) : r->error())
                                     : (desc.isEmpty() ? code : code + " " + desc);
    }
    if (tag == "addTCP") m_tcpOk = ok;
    else m_udpOk = ok;
    if (m_pending > 0) return;
    if (m_tcpOk) {
        // TCP is what lets peers in; a failed UDP mapping only hurts DHT.
        setState(Mapped);
        if (m_lease > 0) m_renewTimer->start(m_lease * 1000 / 2);
    } else {
        setState(Failed, m_error);
    }
}

void Upnp::stop(int waitMs)
{
    m_searchTimer->stop();
    m_renewTimer->stop();
    if (!m_controlUrl.isEmpty() && (m_state == Mapped || m_state == Mapping)) {
        QByteArray p = QByteArray::number(m_port);
        static const char *protos[] = { "TCP", "UDP" };
        for (int i = 0; i < 2; ++i) {
            soap("DeletePortMapping",
                 "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + p + "</NewExternalPort>"
                 "<NewProtocol>" + QByteArray(protos[i]) + "</NewProtocol>", "del");
            ++m_deletes;
        }
        if (waitMs > 0) {
            QEventLoop loop;
            connect(this, SIGNAL(deletesDone()), &loop, SLOT(quit()));
            QTimer::singleShot(waitMs, &loop, SLOT(quit()));
            loop.exec();
        }
    }
    m_controlUrl.clear();
    m_externalIp.clear();
    if (m_udp) { m_udp->deleteLater(); m_udp = 0; }
    setState(Idle);
}
