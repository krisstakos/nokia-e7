#include "ids.h"
// Diagnostic ECom factory only. No driver object, descriptor access or HID I/O.
#include <e32base.h>
#include <f32file.h>
#include <ecom/implementationproxy.h>

static void RecordAttempt()
{
    RFs fs;
    if (fs.Connect() != KErrNone) return;
    RFile file;
#define LOG_LITERAL(path) _LIT(KLog, path)
    LOG_LITERAL(E7_HID_PROBE_LOG);
#undef LOG_LITERAL
    TInt err = file.Open(fs, KLog, EFileWrite | EFileShareAny);
    if (err == KErrNotFound || err == KErrPathNotFound) {
        fs.MkDirAll(KLog);
        err = file.Create(fs, KLog, EFileWrite | EFileShareAny);
    }
    if (!err) {
        TInt end = 0;
        if (file.Seek(ESeekEnd, end) == KErrNone && end < 32768) {
            TBuf8<96> line;
            line.Format(_L8("tick %u bthidserver factory reached, declining device\r\n"),
                        User::TickCount());
            file.Write(line);
        }
        file.Close();
    }
    fs.Close();
}

static TAny* ProbeL(TAny*)
{
    if (RProcess().SecureId().iId == 0x2001e301) RecordAttempt();
    User::Leave(KErrNotSupported);
    return NULL;
}

static const TImplementationProxy KTable[] = {
    IMPLEMENTATION_PROXY_ENTRY(E7_HID_PROBE_IMPL, ProbeL)
};

EXPORT_C const TImplementationProxy* ImplementationGroupProxy(TInt& count)
{
    count = sizeof(KTable) / sizeof(KTable[0]);
    return KTable;
}
