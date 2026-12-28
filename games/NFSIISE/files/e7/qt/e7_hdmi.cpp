/* HDMI cable detection: see e7_hdmi.h */
#include "e7_hdmi.h"

#ifdef Q_OS_SYMBIAN
#include <e32base.h>
#include <accmonitor.h>
#include <accmonitorinfo.h>
#include <accmonitorcapabilities.h>

static CAccMonitor *g_mon = 0;
static bool g_failed = false;
static int g_err = 0;

static TBool isVideoOut(const CAccMonitorInfo *info)
{
    return info->AccPhysicalConnection() == KAccMonHDMI || info->Exists(KAccMonHDMI) ||
           info->Exists(KAccMonVideoOut);
}

int e7hdmi_connected()
{
    if (g_failed) return -1;
    if (!g_mon) {
        TRAPD(err, g_mon = CAccMonitor::NewL());
        if (err != KErrNone || !g_mon) { g_failed = true; g_err = err; g_mon = 0; return -1; }
    }
    RConnectedAccessories list;
    TInt n = 0;
    TRAPD(err, n = g_mon->GetConnectedAccessoriesL(list));
    int found = 0;
    if (err == KErrNone) {
        for (TInt i = 0; i < list.Count() && i < n; i++)
            if (list[i] && isVideoOut(list[i])) found = 1;
    } else if (err != KErrNotFound && err != KErrNotReady) {
        // KErrNotFound: nothing connected; KErrNotReady: try again later; anything else
        // (KErrPermissionDenied...) won't get better
        g_failed = true;
        g_err = err;
        found = -1;
    }
    list.ResetAndDestroy();
    return found;
}

int e7hdmi_error() { return g_err; }

#else
int e7hdmi_connected() { return 0; }
int e7hdmi_error() { return 0; }
#endif
