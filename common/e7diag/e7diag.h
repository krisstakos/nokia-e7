/*
 * Crash/hang diagnostics for the game ports, written to one log file:
 *   - at start: the main thread's real stack size and the free RAM;
 *   - every 2 s, from its own thread: "alive" with uptime and free RAM, so a
 *     log that keeps ticking after the game's last line means stuck/slow, and
 *     one that stops means the whole app died;
 *   - an exception the main thread can still handle (bad access, divide...)
 *     is logged before the app dies; a stack overflow usually can't be;
 *   - E7Diag::exit() at a normal exit.
 * Usage: E7Diag::start(dir + "/diag.log") right after QApplication.
 */
#ifndef E7DIAG_H
#define E7DIAG_H
#include <QThread>
#include <QFile>
#include <QTime>
#include <QElapsedTimer>
#include <QString>
#include <QDir>
#include <QFileInfo>
#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#include <hal.h>
#endif

namespace E7Diag {

inline QString &logPath() { static QString p; return p; }
inline QElapsedTimer &clock() { static QElapsedTimer t; return t; }

inline void line(const QByteArray &s)
{
    QFile f(logPath());
    if (f.open(QIODevice::WriteOnly | QIODevice::Append))
        f.write(QTime::currentTime().toString("hh:mm:ss.zzz ").toLatin1() + s + "\n");
}

inline QByteArray freeRam()
{
#ifdef Q_OS_SYMBIAN
    TInt freeB = 0;
    HAL::Get(HALData::EMemoryRAMFree, freeB);
    TInt cells = 0, heap = 0;
    cells = User::AllocSize(heap);
    return "free RAM " + QByteArray::number(freeB / (1024 * 1024)) + " MB, heap used "
           + QByteArray::number(heap / (1024 * 1024)) + " MB in " + QByteArray::number(cells) + " cells";
#else
    return "";
#endif
}

class Beat : public QThread
{
public:
    void run()
    {
        for (;;) {
            msleep(2000);
            line("alive " + QByteArray::number(clock().elapsed() / 1000) + " s, " + freeRam());
        }
    }
};

#ifdef Q_OS_SYMBIAN
// The call chain: words on the stack within 8 MB of a known function (the
// anchor given to start()), logged raw with the anchor's own address; map
// them with the build's .sym file (value - anchor + the anchor's symbol).
inline const void *&anchor() { static const void *a = 0; return a; }
inline void logCodeAddresses()
{
    const TUint32 a = (TUint32)anchor();
    TThreadStackInfo si;
    if (RThread().StackInfo(si) != KErrNone) { line("no stack info"); return; }
    TUint32 here = 0;
    const TUint32 *p = (const TUint32 *)(((TUint32)&here) & ~3u);
    const TUint32 *end = (const TUint32 *)si.iBase;
    QByteArray out = "anchor " + QByteArray::number((uint)a, 16) + " sp " + QByteArray::number((uint)(TUint32)p, 16)
                     + " base " + QByteArray::number((uint)(TUint32)end, 16) + "; stack words near code:";
    int n = 0;
    for (; p < end && n < 120; ++p) {
        const TUint32 v = *p;
        if (a && v + 0x800000 > a && v < a + 0x800000 && (v & 1 || (v & 3) == 0)) {
            out += " " + QByteArray::number((uint)v, 16);
            ++n;
        }
    }
    line(out);
}

inline void onException(TExcType t)
{
    line("EXCEPTION type " + QByteArray::number((int)t) + " in the main thread (see TExcType)");
    logCodeAddresses();
    User::Panic(_L("E7DIAG"), t);
}
#endif

inline void start(const QString &path, const void *codeAnchor = 0)
{
#ifdef Q_OS_SYMBIAN
    anchor() = codeAnchor;
#endif
    logPath() = path;
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile::remove(path);
    clock().start();
    QByteArray stack = "?";
#ifdef Q_OS_SYMBIAN
    TThreadStackInfo si;
    if (RThread().StackInfo(si) == KErrNone)
        stack = QByteArray::number(int(si.iBase - si.iLimit) / 1024) + " KB";
    User::SetExceptionHandler(onException, KExceptionAbort | KExceptionKill | KExceptionUserInterrupt
                              | KExceptionFpe | KExceptionFault | KExceptionInteger | KExceptionDebug);
#endif
    line("start: main thread stack " + stack + ", " + freeRam());
    Beat *b = new Beat;
    b->setStackSize(16 * 1024);
    b->start(QThread::LowPriority);
}

inline void exit() { line("normal exit after " + QByteArray::number(clock().elapsed() / 1000) + " s"); }

} // namespace E7Diag
#endif
