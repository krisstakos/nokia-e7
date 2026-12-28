// Platform hooks that mbedTLS needs on the E7 (see e7/mbedtls_e7_config.h).
// Shared with apps/moonlight (same file):
//   mbedtls_hardware_poll: entropy from the kernel CSPRNG (TRandom, random.lib)
//   mbedtls_ms_time:       a millisecond clock
// The Simulator/desktop build uses /dev/urandom and gettimeofday instead.
#include <QtGlobal>
#include <string.h>
#include <sys/time.h>
#include <mbedtls/build_info.h>
#include <mbedtls/platform_time.h>

#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#include <random.h>

extern "C" int mbedtls_hardware_poll(void *, unsigned char *out, size_t len, size_t *olen)
{
    size_t done = 0;
    while (done < len) {
        TBuf8<256> buf;
        TInt chunk = (len - done) > 256 ? 256 : TInt(len - done);
        buf.SetLength(chunk);
        TRAPD(err, TRandom::RandomL(buf));
        if (err != KErrNone)
            return -1;
        memcpy(out + done, buf.Ptr(), chunk);
        done += chunk;
    }
    *olen = done;
    return 0;
}
#else
#include <stdio.h>

extern "C" int mbedtls_hardware_poll(void *, unsigned char *out, size_t len, size_t *olen)
{
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f)
        return -1;
    size_t n = fread(out, 1, len, f);
    fclose(f);
    *olen = n;
    return n == len ? 0 : -1;
}
#endif

extern "C" mbedtls_ms_time_t mbedtls_ms_time(void)
{
    struct timeval tv;
    gettimeofday(&tv, 0);
    return mbedtls_ms_time_t(tv.tv_sec) * 1000 + tv.tv_usec / 1000;
}
