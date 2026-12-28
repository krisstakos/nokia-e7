/* Debug aid (build with E7_NET_TRACE=1): logs the socket calls made by
 * moonlight-common-c/ENet to C:\Data\net-trace.txt, to find where the
 * stream setup stalls on a device or emulator. */
#ifndef E7_NETTRACE_H
#define E7_NETTRACE_H
#include <stdio.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/time.h>

static inline FILE *e7_trace_file(void)
{
    static FILE *f;
    if (!f) f = fopen("C:\\Data\\net-trace.txt", "a");
    return f;
}
static inline void e7_trace(const char *what, int fd, long arg, int rc)
{
    FILE *f = e7_trace_file();
    struct timeval tv;
    if (!f) return;
    gettimeofday(&tv, 0);
    fprintf(f, "%ld.%03ld %s fd=%d arg=%ld rc=%d errno=%d\n",
            (long)tv.tv_sec, (long)(tv.tv_usec / 1000), what, fd, arg, rc, rc < 0 ? errno : 0);
    fflush(f);
}
static inline ssize_t e7_sendto(int s, const void *b, size_t n, int fl, const struct sockaddr *a, socklen_t al)
{
    ssize_t rc;
    e7_trace("sendto>", s, (long)n, 0);
    rc = sendto(s, b, n, fl, a, al);
    e7_trace("sendto<", s, (long)n, (int)rc);
    return rc;
}
static inline ssize_t e7_recvfrom(int s, void *b, size_t n, int fl, struct sockaddr *a, socklen_t *al)
{
    ssize_t rc;
    e7_trace("recvfrom>", s, (long)n, 0);
    rc = recvfrom(s, b, n, fl, a, al);
    e7_trace("recvfrom<", s, (long)n, (int)rc);
    return rc;
}
static inline int e7_select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv)
{
    int rc;
    long ms = tv ? (long)(tv->tv_sec * 1000 + tv->tv_usec / 1000) : -1;
    e7_trace("select>", n - 1, ms, 0);
    rc = select(n, r, w, e, tv);
    e7_trace("select<", n - 1, ms, rc);
    return rc;
}
#define sendto e7_sendto
#define recvfrom e7_recvfrom
#define select e7_select
#endif
