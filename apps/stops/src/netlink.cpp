#include "netlink.h"

#include <QtGlobal>
#ifdef Q_OS_SYMBIAN
#include <e32base.h>
#include <es_sock.h>
#include <connpref.h>
#include <extendedconnpref.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <net/if.h>
#include <string.h>

struct NetLink::Native
{
    RSocketServ server;
    RConnection connection;
    RTimer timer;
    bool ready, open;
};

NetLink::NetLink(const volatile bool *quit) : m_quit(quit), m_native(new Native)
{
    m_native->open = false;
    m_native->ready = m_native->server.Connect() == KErrNone && m_native->timer.CreateLocal() == KErrNone;
}

NetLink::~NetLink()
{
    close();
    m_native->timer.Close();
    m_native->server.Close();
    delete m_native;
}

void NetLink::close()
{
    if (m_native->open)
        m_native->connection.Close();
    m_native->open = false;
}

static void appendL(TConnPrefList &list, TExtendedConnPref &pref) { list.AppendL(&pref); }

int NetLink::ensure()
{
    Native &n = *m_native;
    if (!n.ready)
        return KErrNotReady;
    if (n.open)
        return KErrNone;
    TInt err = KErrGeneral;
    // the Internet destination (known Wi-Fi before mobile data) without any
    // question; if that fails the phone's default, which may ask
    for (int attempt = 0; attempt < 2 && !*m_quit; ++attempt) {
        err = n.connection.Open(n.server);
        if (err != KErrNone)
            return err;
        TConnPrefList list;
        TExtendedConnPref pref;
        pref.SetSnapPurpose(CMManager::ESnapPurposeInternet);
        pref.SetNoteBehaviour(TExtendedConnPref::ENoteBehaviourConnSilent);
        TRequestStatus done, tick;
        if (attempt == 0) {
            TRAP(err, appendL(list, pref));
            if (err != KErrNone) {
                n.connection.Close();
                continue;
            }
            n.connection.Start(list, done);
        } else {
            n.connection.Start(done);
        }
        int waited = 0;
        while (done == KRequestPending) {
            n.timer.After(tick, 250000);
            User::WaitForRequest(done, tick);
            if (tick == KRequestPending) {
                n.timer.Cancel();
                User::WaitForRequest(tick);
                break;              // done
            }
            waited += 250;
            if (done == KRequestPending && (*m_quit || waited > (attempt ? 60000 : 25000))) {
                n.connection.Stop();        // the only way to end a Start
                User::WaitForRequest(done);
                break;
            }
            if (done != KRequestPending) {  // both at once: take its signal too
                User::WaitForRequest(done);
                break;
            }
        }
        err = done.Int();
        if (err == KErrNone) {
            n.open = true;
            TBuf<128> name;
            if (n.connection.GetDesSetting(_L("IAP\\Name"), name) == KErrNone) {
                struct ifreq ifr;
                memset(&ifr, 0, sizeof ifr);
                TPtr8 to(reinterpret_cast<TUint8 *>(ifr.ifr_name), IFNAMSIZ - 1);
                to.Copy(name.Left(IFNAMSIZ - 1));
                setdefaultif(&ifr);
            }
            return KErrNone;
        }
        n.connection.Close();
    }
    return err;
}
#else
NetLink::NetLink(const volatile bool *quit) : m_quit(quit), m_native(0) {}
NetLink::~NetLink() {}
int NetLink::ensure() { return 0; }
void NetLink::close() {}
#endif
