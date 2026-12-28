// Finds GameStream/Sunshine hosts on the LAN with mDNS, the way Moonlight
// does: a PTR query for _nvstream._tcp.local. The query goes to 224.0.0.251
// from an ordinary port, which makes responders answer by unicast (RFC 6762
// "legacy unicast"), so no multicast group membership is needed: Open C's
// multicast support is not something to rely on. Blocking; worker thread.
#ifndef DISCOVERY_H
#define DISCOVERY_H

#include <QList>
#include <QString>

struct DiscoveredHost {
    QString name;     // mDNS instance name, usually the PC name
    QString address;  // IPv4
    int port;         // HTTP port (47989 by default)
    DiscoveredHost() : port(47989) {}
};

QList<DiscoveredHost> discoverHosts(int timeoutMs, QString *error);

// Wake-on-LAN magic packet for `mac` ("aa:bb:cc:dd:ee:ff"), sent as a
// broadcast and to the host's last address, on UDP ports 9 and 7.
bool wakeOnLan(const QString &mac, const QString &hostAddress, QString *error);

#endif
