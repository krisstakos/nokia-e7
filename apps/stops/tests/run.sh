#!/bin/sh
# Timetable + live parser check on the desktop, with the live feeds of now:
#   apps/stops/tests/run.sh      (needs the nokia-sim image)
set -e
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
B=$ROOT/build-sim/stopstest
mkdir -p "$B"
curl -sf -o "$B/vp.pb" https://gtfs.sofiatraffic.bg/api/v1/vehicle-positions
curl -sf -o "$B/tu.pb" https://gtfs.sofiatraffic.bg/api/v1/trip-updates
docker run --rm $(docker info -f "{{.SecurityOptions}}" | grep -q rootless || echo "-u $(id -u):$(id -g)") -e HOME=/tmp -e TZ=EET-2 -v "$ROOT":/work -w /work/build-sim/stopstest nokia-sim sh -c '
  qmake /work/apps/stops/tests/tests.pro QMAKE_CXXFLAGS+=-D_GLIBCXX_USE_CXX11_ABI=0 >/dev/null && make -s 2>&1 | grep -E "error" ;
  ./stopstest "${1:-/work/apps/stops/data/bulgaria.trn}" vp.pb tu.pb' sh "$1"
