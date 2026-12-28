#ifndef PEERADDR_H
#define PEERADDR_H

#include <QHostAddress>
#include <QList>
#include <QByteArray>
#include <QString>

struct PeerAddr {
    QHostAddress ip;
    quint16 port;
    PeerAddr() : port(0) {}
    PeerAddr(const QHostAddress &a, quint16 p) : ip(a), port(p) {}
    QString key() const { return ip.toString() + ":" + QString::number(port); }
    bool operator==(const PeerAddr &o) const { return port == o.port && ip == o.ip; }
};

// IPv4 "compact" peer list: 4 bytes address + 2 bytes port, big endian.
inline QList<PeerAddr> parseCompactPeers(const QByteArray &b)
{
    QList<PeerAddr> out;
    const uchar *p = reinterpret_cast<const uchar *>(b.constData());
    for (int i = 0; i + 6 <= b.size(); i += 6) {
        quint32 ip = (quint32(p[i]) << 24) | (quint32(p[i + 1]) << 16) | (quint32(p[i + 2]) << 8) | p[i + 3];
        quint16 port = quint16((p[i + 4] << 8) | p[i + 5]);
        if (ip && port) out << PeerAddr(QHostAddress(ip), port);
    }
    return out;
}

inline QByteArray compactPeer(const QHostAddress &a, quint16 port)
{
    quint32 ip = a.toIPv4Address();
    QByteArray b(6, 0);
    b[0] = char(ip >> 24); b[1] = char(ip >> 16); b[2] = char(ip >> 8); b[3] = char(ip);
    b[4] = char(port >> 8); b[5] = char(port);
    return b;
}

inline quint32 rd32(const char *p)
{
    const uchar *u = reinterpret_cast<const uchar *>(p);
    return (quint32(u[0]) << 24) | (quint32(u[1]) << 16) | (quint32(u[2]) << 8) | u[3];
}
inline void wr32(QByteArray &b, quint32 v)
{
    b += char(v >> 24); b += char(v >> 16); b += char(v >> 8); b += char(v);
}
inline void wr64(QByteArray &b, quint64 v)
{
    wr32(b, quint32(v >> 32)); wr32(b, quint32(v));
}

#endif
