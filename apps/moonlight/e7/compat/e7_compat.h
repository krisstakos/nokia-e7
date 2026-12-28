/* Force-included into moonlight-common-c, enet and nanors for the E7 build. */
#ifndef E7_COMPAT_H
#define E7_COMPAT_H
#include <stdlib.h>
#include <sys/types.h>
#include <sys/select.h>

/* nanors' oblas_lite has no SIMD, so heap alignment (8) is enough, and its
 * obl_free() releases the block with plain free(). */
static inline void *aligned_alloc(size_t alignment, size_t size)
{
    (void)alignment;
    return malloc(size);
}
/* Open C declares in6addr_any only for kernel builds. */
#include <netinet/in.h>
static const struct in6_addr e7_in6addr_any = {{{0}}};
#define in6addr_any e7_in6addr_any

/* moonlight-common-c ignores SIGPIPE with sigaction() and treats failure as
 * fatal. Open C does not deliver SIGPIPE (a write to a closed socket returns
 * EPIPE), and its sigaction() fails, so accept that call as a no-op. Only the
 * function-like use is replaced; "struct sigaction" is left alone. */
#include <signal.h>
static inline int e7_sigaction(int sig, const struct sigaction *act, struct sigaction *old)
{
    (void)act; (void)old;
    return sig == SIGPIPE ? 0 : -1;
}
#define sigaction(s, a, o) e7_sigaction(s, a, o)

/* Open C defines MSG_NOSIGNAL (0x20000) but the Symbian socket server does not
 * know the flag; there is no SIGPIPE to suppress anyway. */
#include <sys/socket.h>
#undef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0

#if defined(E7_NET_TRACE) && E7_NET_TRACE
#include "e7_nettrace.h"
#endif
#endif
