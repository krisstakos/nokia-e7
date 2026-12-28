#!/bin/sh
# Build an app for the Qt Simulator and run it there. Runs INSIDE nokia-sim.
#
#   sim-run.sh apps/<name> [app args...]
#
# Desktop (x86) build in /work/build-sim/<name>; then the Simulator window is
# started (if not already running) and the app connects to it.
set -e
APP=${1:?usage: sim-run.sh apps/<name> [app args...]}
shift
NAME=$(basename "$APP")
PRO=$(ls /work/"$APP"/*.pro | head -1)
B=/work/build-sim/$NAME
SIM=/opt/QtSDK/Simulator/Application

mkdir -p "$B"
cd "$B"
# Simulator Qt was built with GCC 4.x: keep the old libstdc++ ABI.
qmake "$PRO" QMAKE_CXXFLAGS+=-D_GLIBCXX_USE_CXX11_ABI=0
make -j"$(nproc)"

if ! pgrep -x simulator >/dev/null; then
    (cd "$SIM" && LD_LIBRARY_PATH="$SIM/lib" ./simulator >/tmp/simulator.log 2>&1 &)
    # Wait for the Simulator to come up before the app tries to connect.
    i=0; while [ $i -lt 30 ] && ! ls /tmp/QtSimulator* >/dev/null 2>&1; do sleep 1; i=$((i+1)); done
    sleep 2
fi
echo "==> running $NAME in the Simulator (close the app window or Ctrl-C to stop)"
exec "./$NAME" "$@"
