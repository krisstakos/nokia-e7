#!/bin/sh
# Build native Linux qmake/moc/uic/rcc from the matching Qt source release and
# drop them into the Symbian Qt tree, with a qt.conf pointing at that tree.
#
#   install-qt-host.sh <qt-everywhere-opensource-src-4.7.4.tar.gz> <qt-dir>
set -e
TARBALL=${1:?usage: install-qt-host.sh <qt-src.tar.gz> <qt-dir>}
QT=${2:?usage: install-qt-host.sh <qt-src.tar.gz> <qt-dir>}
SRC=$(mktemp -d)
tar -xzf "$TARBALL" -C "$SRC" --strip-components=1 \
    --exclude='*/src/3rdparty/webkit' --exclude='*/examples' --exclude='*/demos' --exclude='*/doc'
cd "$SRC"
# -embedded: avoids needing X11 headers just to get the host tools built.
./configure -opensource -confirm-license -fast -embedded -prefix "$QT" \
    -no-webkit -no-qt3support -no-script -no-declarative -no-phonon -no-multimedia \
    -nomake examples -nomake demos -nomake docs >/tmp/qt-configure.log 2>&1 \
    || { tail -40 /tmp/qt-configure.log; exit 1; }
# bootstrap first: the sub-* targets don't depend on it, so -j would race.
{ make -j"$(nproc)" sub-tools-bootstrap && make -j"$(nproc)" sub-moc sub-rcc sub-uic; } \
    >/tmp/qt-make.log 2>&1 || { grep -E 'error|Error' /tmp/qt-make.log | head -20; exit 1; }
mkdir -p "$QT/bin"
cp bin/qmake bin/moc bin/uic bin/rcc "$QT/bin/"
# Unix front-ends of the Symbian packaging/link scripts (the SDK only ships .bat).
for f in elf2e32_qtwrapper elf2e32_qtwrapper.pl createpackage createpackage.pl \
         patch_capabilities patch_capabilities.pl; do
    cp "bin/$f" "$QT/bin/$f" && chmod +x "$QT/bin/$f"
done
cd / && rm -rf "$SRC"

cat > "$QT/bin/qt.conf" <<EOF
[Paths]
Prefix = $QT
Headers = $QT/include
Data = $QT
Binaries = $QT/bin
EOF
echo "native Qt tools installed in $QT/bin"
