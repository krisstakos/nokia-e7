#!/bin/sh
# Entry point of the eka2l1 image. With XVFB=:N, starts a private X server on
# display :N first (screenshots: `import -window root` inside the container).
# Everything else is passed to EKA2L1. It keeps its data (config, installed
# devices, drives, log) in ~/.local/share/EKA2L1: mount a volume there.
set -e
if [ -n "$XVFB" ]; then
    Xvfb "$XVFB" -screen 0 1280x900x24 -nolisten tcp >/tmp/xvfb.log 2>&1 &
    export DISPLAY="$XVFB"
    sleep 1
fi
cd "$HOME"
exec /opt/eka2l1/eka2l1_qt "$@"
