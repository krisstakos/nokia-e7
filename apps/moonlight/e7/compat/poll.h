/* poll() for Open C, which only has select(). Enough for moonlight-common-c
 * (a handful of sockets per call). */
#ifndef E7_COMPAT_POLL_H
#define E7_COMPAT_POLL_H
#include <sys/types.h>
#include <sys/time.h>
#include <sys/select.h>

#define POLLIN     0x0001
#define POLLPRI    0x0002
#define POLLOUT    0x0004
#define POLLERR    0x0008
#define POLLHUP    0x0010
#define POLLNVAL   0x0020
#define POLLRDNORM 0x0040
#define POLLWRNORM POLLOUT

struct pollfd { int fd; short events; short revents; };
typedef unsigned int nfds_t;

static inline int poll(struct pollfd *fds, nfds_t n, int timeoutMs)
{
    fd_set r, w, e;
    struct timeval tv, *ptv = 0;
    int maxfd = -1, rc;
    nfds_t i;
    FD_ZERO(&r); FD_ZERO(&w); FD_ZERO(&e);
    for (i = 0; i < n; i++) {
        fds[i].revents = 0;
        if (fds[i].fd < 0) continue;
        if (fds[i].events & (POLLIN | POLLRDNORM | POLLPRI)) FD_SET(fds[i].fd, &r);
        if (fds[i].events & POLLOUT) FD_SET(fds[i].fd, &w);
        FD_SET(fds[i].fd, &e);
        if (fds[i].fd > maxfd) maxfd = fds[i].fd;
    }
    if (timeoutMs >= 0) {
        tv.tv_sec = timeoutMs / 1000;
        tv.tv_usec = (timeoutMs % 1000) * 1000;
        ptv = &tv;
    }
    rc = select(maxfd + 1, &r, &w, &e, ptv);
    if (rc <= 0) return rc;
    rc = 0;
    for (i = 0; i < n; i++) {
        if (fds[i].fd < 0) continue;
        if (FD_ISSET(fds[i].fd, &r)) fds[i].revents |= fds[i].events & (POLLIN | POLLRDNORM | POLLPRI);
        if (FD_ISSET(fds[i].fd, &w)) fds[i].revents |= POLLOUT;
        if (FD_ISSET(fds[i].fd, &e)) fds[i].revents |= POLLERR;
        if (fds[i].revents) rc++;
    }
    return rc;
}
#endif
