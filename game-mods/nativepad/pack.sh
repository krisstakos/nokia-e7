#!/bin/sh
# Pack and sign inside nokia-qt: pack.sh DIR(with game.pkg) OUT.sis
set -eu; export PATH=/opt/symbian/eka2/bin:$PATH; cd "$1"
K=/opt/symbian/qt/src/s60installs/selfsigned
makesis game.pkg unsigned.sis; signsis unsigned.sis "$2" $K.cer $K.key; rm unsigned.sis
