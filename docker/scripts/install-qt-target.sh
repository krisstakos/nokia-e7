#!/bin/sh
# Install the prebuilt Qt 4.7.4 for Symbian target out of the (Windows) Qt SDK
# 1.2.1 offline installer, without running it.
#
#   install-qt-target.sh <QtSdk-offline-win-x86-v1.2.1.exe>
#
# The installer embeds its components as 7z archives; the "Qt 4.7.4 for Symbian
# Anna" and "... Belle" targets both use Symbian/cache/qt474_symbian.7z (Qt
# headers, mkspecs, epoc32/ import libs + qtmain.lib) plus two small patches,
# and Symbian/cache/symbian3_mobility_121.7z (Qt Mobility 1.2.1).
# Result:
#   /opt/symbian/qt        Qt tree (include/, mkspecs/, src/s60installs, bin/*.pl)
#   $EPOCROOT/epoc32/...   Qt's import libraries etc. merged into the SDK
set -e
EXE=${1:?usage: install-qt-target.sh <QtSdk-offline-win-x86-v1.2.1.exe>}
QT=/opt/symbian/qt
: "${EPOCROOT:?EPOCROOT not set}"
T=$(mktemp -d)

python3 -I /opt/symbian/scripts/carve-7z.py "$EXE" "$T/carved"
# Unpack only the component wrappers that carry the files we need.
PKGS="qt474_symbian qt474_symbian_patch symbian3_nativeapis symbian3_mobility_121"
RE=$(echo $PKGS | tr ' ' '|')
for a in "$T"/carved/*.7z; do
    if 7z l "$a" 2>/dev/null | grep -qE "Symbian/cache/($RE)\.7z"; then
        7z x -y -o"$T/c" "$a" >/dev/null
    fi
done
rm -rf "$T/carved"
C="$T/c/Symbian/cache"
for f in $PKGS; do
    [ -f "$C/$f.7z" ] || { echo "missing $f.7z in installer" >&2; exit 1; }
done

mkdir -p "$QT"
7z x -y -o"$QT" "$C/qt474_symbian.7z" >/dev/null
# The patches are laid out relative to the Qt root, and overwrite.
7z x -y -o"$QT" "$C/qt474_symbian_patch.7z" >/dev/null
7z x -y -o"$QT" "$C/symbian3_nativeapis.7z" >/dev/null
# Qt Mobility 1.2.1: flat headers into include/, libs into epoc32/, mobility.prf.
7z x -y -o"$QT" "$C/symbian3_mobility_121.7z" >/dev/null
rm -rf "$T"

# Qt's epoc32/ part belongs in the SDK.
cp -a "$QT/epoc32/." "$EPOCROOT/epoc32/"
rm -rf "$QT/epoc32"

# Windows-only bits; native tools are built by install-qt-host.sh.
rm -f "$QT"/bin/*.exe "$QT"/bin/*.bat "$QT/bin/qt.conf"
find "$QT/mkspecs" "$QT/bin" -type f \( -name '*.conf' -o -name '*.prf' -o -name '*.pri' -o -name '*.pl' \) \
    -exec sed -i 's/\r$//' {} +
chmod +x "$QT"/bin/*.pl
echo "Qt 4.7.4 + Qt Mobility 1.2.1 Symbian target installed in $QT"
