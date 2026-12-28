#include "discovery.h"

#include <QByteArray>
#include <QMap>
#include <QStringList>
#include <QTime>
#include <errno.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <netinet/in.h>
#include <arpa/inet.h>

namespace {

const char *kService = "_nvstream._tcp.local";

enum { T_A = 1, T_PTR = 12, T_TXT = 16, T_SRV = 33 };

QByteArray buildQuery()
{
    QByteArray q;
    const char hdr[12] = { 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0 }; // id 0, flags 0, 1 question
    q.append(hdr, 12);
    foreach (const QByteArray &label, QByteArray(kService).split('.')) {
        q.append(char(label.size()));
        q.append(label);
    }
    q.append('\0');
    q.append('\0').append(char(T_PTR));
    q.append(char(0x80)).append(char(0x01)); // class IN, "unicast response" bit
    return q;
}

// Read a (possibly compressed) DNS name at *pos. Returns false on bad data.
bool readName(const QByteArray &m, int *pos, QString *out)
{
    QStringList labels;
    int p = *pos, jumps = 0;
    bool jumped = false;
    for (;;) {
        if (p >= m.size())
            return false;
        uchar len = uchar(m[p]);
        if (len == 0) {
            p++;
            break;
        }
        if ((len & 0xC0) == 0xC0) {
            if (p + 1 >= m.size() || ++jumps > 16)
                return false;
            int target = ((len & 0x3F) << 8) | uchar(m[p + 1]);
            if (!jumped)
                *pos = p + 2;
            jumped = true;
            p = target;
            continue;
        }
        if (p + 1 + len > m.size())
            return false;
        labels << QString::fromUtf8(m.constData() + p + 1, len);
        p += 1 + len;
    }
    if (!jumped)
        *pos = p;
    *out = labels.join(".");
    return true;
}

int u16(const QByteArray &m, int p) { return (uchar(m[p]) << 8) | uchar(m[p + 1]); }

struct Records {
    QStringList instances;            // from PTR
    QMap<QString, QString> srvTarget; // instance -> target host
    QMap<QString, int> srvPort;       // instance -> port
    QMap<QString, QString> addr;      // host -> IPv4
};

void parse(const QByteArray &m, Records *r)
{
    if (m.size() < 12)
        return;
    int qd = u16(m, 4), an = u16(m, 6), ns = u16(m, 8), ar = u16(m, 10);
    int pos = 12;
    QString name;
    for (int i = 0; i < qd; i++) {
        if (!readName(m, &pos, &name) || pos + 4 > m.size())
            return;
        pos += 4;
    }
    for (int i = 0; i < an + ns + ar; i++) {
        if (!readName(m, &pos, &name) || pos + 10 > m.size())
            return;
        int type = u16(m, pos);
        int rdlen = u16(m, pos + 8);
        int rd = pos + 10;
        if (rd + rdlen > m.size())
            return;
        QString lname = name.toLower();
        if (type == T_PTR && lname == kService) {
            int p = rd;
            QString inst;
            if (readName(m, &p, &inst) && !r->instances.contains(inst))
                r->instances << inst;
        } else if (type == T_SRV && rdlen >= 7) {
            int p = rd + 6;
            QString target;
            if (readName(m, &p, &target)) {
                r->srvTarget[name] = target.toLower();
                r->srvPort[name] = u16(m, rd + 4);
            }
        } else if (type == T_A && rdlen == 4) {
            r->addr[lname] = QString("%1.%2.%3.%4").arg(uchar(m[rd])).arg(uchar(m[rd + 1]))
                                 .arg(uchar(m[rd + 2])).arg(uchar(m[rd + 3]));
        }
        pos = rd + rdlen;
    }
}

} // namespace

QList<DiscoveredHost> discoverHosts(int timeoutMs, QString *error)
{
    QList<DiscoveredHost> hosts;
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) {
        *error = QString("socket() failed (%1)").arg(errno);
        return hosts;
    }
    struct sockaddr_in local;
    memset(&local, 0, sizeof local);
    local.sin_family = AF_INET;
    local.sin_port = 0; // ephemeral port: replies come back by unicast
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    bind(fd, reinterpret_cast<struct sockaddr *>(&local), sizeof local);

    struct sockaddr_in group;
    memset(&group, 0, sizeof group);
    group.sin_family = AF_INET;
    group.sin_port = htons(5353);
    group.sin_addr.s_addr = inet_addr("224.0.0.251");

    const QByteArray query = buildQuery();
    Records rec;
    QMap<QString, QString> sourceOf; // instance -> UDP source address (fallback for A)
    QTime clock;
    clock.start();
    int nextSend = 0, sent = 0;

    while (clock.elapsed() < timeoutMs) {
        if (clock.elapsed() >= nextSend && sent < 3) {
            if (sendto(fd, query.constData(), query.size(), 0,
                       reinterpret_cast<struct sockaddr *>(&group), sizeof group) < 0 && sent == 0) {
                *error = QString("mDNS send failed (errno %1)").arg(errno);
                ::close(fd);
                return hosts;
            }
            sent++;
            nextSend = clock.elapsed() + 1000;
        }
        fd_set r;
        FD_ZERO(&r);
        FD_SET(fd, &r);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 200 * 1000;
        if (select(fd + 1, &r, 0, 0, &tv) <= 0)
            continue;
        char buf[1500];
        struct sockaddr_in from;
        socklen_t fromLen = sizeof from;
        int n = recvfrom(fd, buf, sizeof buf, 0, reinterpret_cast<struct sockaddr *>(&from), &fromLen);
        if (n <= 0)
            continue;
        int before = rec.instances.size();
        parse(QByteArray(buf, n), &rec);
        QString src = QString::fromLatin1(inet_ntoa(from.sin_addr));
        for (int i = before; i < rec.instances.size(); i++)
            sourceOf[rec.instances[i]] = src;
    }
    ::close(fd);

    foreach (const QString &inst, rec.instances) {
        DiscoveredHost h;
        h.name = inst.section('.', 0, 0);
        QString target = rec.srvTarget.value(inst);
        h.address = rec.addr.value(target);
        if (h.address.isEmpty())
            h.address = sourceOf.value(inst);
        if (rec.srvPort.contains(inst))
            h.port = rec.srvPort.value(inst);
        bool dup = false;
        foreach (const DiscoveredHost &o, hosts)
            dup = dup || o.address == h.address;
        if (!h.address.isEmpty() && !dup)
            hosts << h;
    }
    return hosts;
}

bool wakeOnLan(const QString &mac, const QString &hostAddress, QString *error)
{
    QByteArray hw = QByteArray::fromHex(QString(mac).remove(':').remove('-').toLatin1());
    if (hw.size() != 6 || hw == QByteArray(6, '\0')) {
        *error = "the PC did not report a usable MAC address";
        return false;
    }
    QByteArray packet(6, char(0xFF));
    for (int i = 0; i < 16; i++)
        packet += hw;

    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) {
        *error = QString("socket failed (errno %1)").arg(errno);
        return false;
    }
    int on = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&on, sizeof(on));

    QStringList targets;
    targets << "255.255.255.255";
    QStringList oct = hostAddress.split('.');
    if (oct.size() == 4) {
        targets << QString("%1.%2.%3.255").arg(oct[0]).arg(oct[1]).arg(oct[2]);   // assumes a /24 LAN
        targets << hostAddress;
    }
    int sent = 0;
    foreach (const QString &t, targets) {
        const unsigned short ports[] = { 9, 7 };
        for (int k = 0; k < 2; k++) {
            sockaddr_in to;
            memset(&to, 0, sizeof(to));
            to.sin_family = AF_INET;
            to.sin_port = htons(ports[k]);
            to.sin_addr.s_addr = inet_addr(t.toLatin1().constData());
            if (sendto(s, packet.constData(), packet.size(), 0, (sockaddr *)&to, sizeof(to)) == packet.size())
                sent++;
        }
    }
    close(s);
    if (!sent) {
        *error = QString("could not send the wake packet (errno %1)").arg(errno);
        return false;
    }
    return true;
}
