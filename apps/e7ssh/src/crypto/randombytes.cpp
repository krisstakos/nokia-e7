// randombytes() for TweetNaCl: the kernel CSPRNG on Symbian (TRandom,
// random.lib), /dev/urandom elsewhere. Used for keys and packet padding.
#include <QtGlobal>
#include <string.h>

#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#include <random.h>

extern "C" void randombytes(unsigned char *out, unsigned long long n)
{
    while (n > 0) {
        TBuf8<256> buf;
        TInt chunk = n > 256 ? 256 : TInt(n);
        buf.SetLength(chunk);
        TRAPD(err, TRandom::RandomL(buf));
        if (err != KErrNone)
            qFatal("randombytes: TRandom::RandomL failed (%d)", err);
        memcpy(out, buf.Ptr(), chunk);
        out += chunk;
        n -= chunk;
    }
}
#else
#include <stdio.h>
#include <stdlib.h>

extern "C" void randombytes(unsigned char *out, unsigned long long n)
{
    static FILE *f = 0;
    if (!f) f = fopen("/dev/urandom", "rb");
    if (!f || fread(out, 1, size_t(n), f) != size_t(n))
        qFatal("randombytes: cannot read /dev/urandom");
}
#endif
