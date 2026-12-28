#!/bin/sh
# Host (x86) build of Ship of Harkinian's asset tools, in the nokia-skprof image.
#   host-tools.sh              soh.o2r only (the port's own assets: no ROM data)
#   host-tools.sh <rom|dir>    also oot.o2r / oot-mq.o2r from your own ROM(s)
# Output: /work/build/soh-tools/soh/. The ROM archives are for the phone's data
# folder (E:\data\Shipwright), never for the app package.
set -e
# SoH's CMake asks lsb_release about the distro (only for packaging metadata)
mkdir -p /tmp/bin
printf '%s\n' '#!/bin/sh' \
  'case "$*" in *-i*|*--id*) echo Debian;; *-r*|*--release*) echo 13;; *-c*|*--codename*) echo trixie;; *) echo Debian;; esac' \
  > /tmp/bin/lsb_release
chmod +x /tmp/bin/lsb_release
export PATH=/tmp/bin:$PATH
B=/work/build/soh-tools
ROM=${1:-/work/build/soh-rom}
cmake -S /work/sources/Shipwright -B $B -DSOH_TOOLS_ONLY=ON -DCMAKE_BUILD_TYPE=Release -DSOH_ROM_PATH="$ROM"
cmake --build $B -j"$(nproc)" --target soh-torch soh-o2r-packer
cmake --build $B --target GenerateSohOtr
if [ -n "$1" ]; then
  cmake --build $B --target ExtractAssets
fi
ls -la $B/soh/
