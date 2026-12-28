# Small helper images without a Dockerfile (commands taken from docker history, 2026-12-24)

## nokia-sim-xvfb
    RUN /bin/sh -c apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq xvfb x11-apps xdotool libjpeg62 >/dev/null && rm -rf /var/lib/apt/lists/*

## nokia-svg
    RUN /bin/sh -c apk add --no-cache rsvg-convert imagemagick font-dejavu
    ADD alpine-minirootfs-3.20.10-x86_64.tar.gz /

## nokia-im
    RUN /bin/sh -c apk add --no-cache imagemagick
    ADD alpine-minirootfs-3.20.10-x86_64.tar.gz /

## eka2l1-gdb
    RUN /bin/sh -c apt-get update -qq && apt-get install -y -qq gdb && rm -rf /var/lib/apt/lists/*

## e7ssh-sshd
    RUN /bin/sh -c apk add --no-cache openssh htop vim tmux ncurses bash && ssh-keygen -A  && adduser -D -s /bin/bash demo && echo demo:demo | chpasswd  && sed -i 's/^#\?PasswordAuthentication.*/PasswordAuthentication yes/' /etc/ssh/sshd_config
    ADD alpine-minirootfs-3.20.10-x86_64.tar.gz /

nokia-sim-xvfb is FROM nokia-sim, eka2l1-gdb is FROM eka2l1, nokia-svg and nokia-im are FROM alpine:3.20.
