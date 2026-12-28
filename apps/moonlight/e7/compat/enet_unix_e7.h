/* Force-included into enet/unix.c only.
 *
 * ENet drains its UDP socket with recvfrom() until it gets EWOULDBLOCK, so it
 * relies on O_NONBLOCK. Open C's non-blocking mode depends on the socket
 * server (EKA2L1 ignores it, and recvfrom() then waits for the next packet,
 * which stalls the ENet handshake). Poll with a zero-timeout select() first
 * instead: that works everywhere. */
#ifndef E7_ENET_UNIX_H
#define E7_ENET_UNIX_H
#include <errno.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/time.h>

static inline ssize_t e7_enet_recvfrom(int s, void *b, size_t n, int fl,
                                       struct sockaddr *a, socklen_t *al)
{
    fd_set r;
    struct timeval tv = { 0, 0 };
    FD_ZERO(&r);
    FD_SET(s, &r);
    if (select(s + 1, &r, 0, 0, &tv) <= 0) {
        errno = EWOULDBLOCK;
        return -1;
    }
    return recvfrom(s, b, n, fl, a, al);
}
#undef recvfrom
#define recvfrom e7_enet_recvfrom
#endif
