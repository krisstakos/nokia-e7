#!/bin/sh
# Small update over an installed full package: update.sh WORKDIR NAME UID VERSION EXE DLL OUT.sis (inside nokia-qt)
# Replaces only the exe and the pad DLL; the game's data and the save stay. NAME and UID as in the full package.
here=$(cd "$(dirname "$0")" && pwd); set -eu; cd "$1"; e=$(basename "$5"); d=$(basename "$6")
cat > game.pkg <<X
&EN
#{"$2"},($3),$4,TYPE=PU
%{"Personal mod"}
:"Personal mod"
[0x20022E6D], 0, 0, 0, {"Series60ProductID"}
"$5"-"!:\\sys\\bin\\$e"
"$6"-"!:\\sys\\bin\\$d"
X
sh "$here/pack.sh" "$1" "$7"
