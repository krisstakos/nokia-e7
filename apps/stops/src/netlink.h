// The phone's internet connection, opened natively like S60Maps does it and
// not with Qt's QNetworkSession, whose configuration manager also asks the
// system's connection monitor, which our Wi-Fi scans need and which is often
// busy as it is (KErrServerBusy).
// Lives in the network thread. Elsewhere than on Symbian there is nothing to do.
#ifndef NETLINK_H
#define NETLINK_H

class NetLink
{
public:
    explicit NetLink(const volatile bool *quit);
    ~NetLink();
    // Connects if need be (blocks); 0 or a Symbian error. The process's
    // sockets use this connection afterwards.
    int ensure();
    void close();           // after sockets failed: the next ensure() connects anew
private:
    const volatile bool *m_quit;
    struct Native;
    Native *m_native;
};

#endif
