#!/bin/sh
# Pack and sign. Run inside nokia-qt: pack.sh DIR (with NFSShift.exe, NFSShift.s3e, e7p.dll) SRC
set -eu; export PATH=/opt/symbian/eka2/bin:$PATH; cd "$1"; cp "$2/nfspad.pkg" .
K=/opt/symbian/qt/src/s60installs/selfsigned
makesis nfspad.pkg nfspad-unsigned.sis; signsis nfspad-unsigned.sis NFSShift-ds3-update.sis $K.cer $K.key
