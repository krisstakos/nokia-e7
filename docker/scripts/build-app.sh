#!/bin/sh
# Build one qmake project into a self-signed .sis. Runs INSIDE the container.
#
#   build-app.sh <folder>/<name>    (path relative to /work)
#
# Shadow-builds in /work/build/<name>; the package lands in /work/out/<name>.sis.
# If /work/keys/selfsigned.{cer,key} exist they are used for signing, otherwise
# Qt's bundled self-signed certificate is.
set -e
APP=${1:?usage: build-app.sh apps/<name>}
NAME=$(basename "$APP")
PRO=$(ls /work/"$APP"/*.pro | head -1)
B=/work/build/$NAME
mkdir -p "$B" /work/out
cd "$B"
qmake "$PRO"
make
if [ -f /work/keys/selfsigned.key ]; then
    make sis QT_SIS_CERTIFICATE=/work/keys/selfsigned.cer QT_SIS_KEY=/work/keys/selfsigned.key
else
    make sis
fi
cp "$B/$NAME.sis" /work/out/
echo "==> out/$NAME.sis"
