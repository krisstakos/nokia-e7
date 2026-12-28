# 32-bit x86 Debian for the host reference build of the translation (e7/host/Makefile).
# Runs headless: Xvfb is the display, xdotool drives the menus, imagemagick takes screenshots.
FROM i386/debian:bookworm
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    g++ make python3 libsdl2-dev libgles-dev libegl-dev libgl1-mesa-dri linux-perf binutils \
    xvfb xauth xdotool imagemagick \
 && rm -rf /var/lib/apt/lists/*
