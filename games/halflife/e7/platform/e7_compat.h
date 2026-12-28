/* Force-included into the engine C sources: fills gaps in Open C. */
#ifndef E7_COMPAT_H
#define E7_COMPAT_H
#include <signal.h>
#include <sys/types.h>
#include <netinet/in.h>
#if !E7PROF /* the profiler build runs on Linux, which has all of these */
/* no exec on Symbian (Sys_Restart falls through to its error path) */
#define execv( path, argv ) ( -1 )
/* raise() needs SYMBIAN_OE_POSIX_SIGNALS (Symbian^3 libc lacks it); only used for debug breaks */
#define raise( sig ) ( 0 )
/* declared by Open C's in6.h only for some feature sets and not exported */
static const struct in6_addr e7_in6addr_any;
#define in6addr_any e7_in6addr_any
#endif
#endif
