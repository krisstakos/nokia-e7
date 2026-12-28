#!/bin/sh
# Adapt Qt 4.7.4's symbian-gcce makespec (written for GCCE 4.4) to modern GCC.
# Appends an override block; idempotent.
set -e
CONF=${1:-/opt/symbian/qt/mkspecs/symbian-gcce/qmake.conf}
MARK="# --- nokia-qt: modern GCC overrides ---"
grep -qF "$MARK" "$CONF" && exit 0
cat >> "$CONF" <<'EOF'

# --- nokia-qt: modern GCC overrides ---
# -mapcs (APCS frames) and -fno-unit-at-a-time are gone from modern GCC.
QMAKE_CFLAGS   -= -mapcs -fno-unit-at-a-time
QMAKE_CXXFLAGS -= -mapcs -fno-unit-at-a-time
# Symbian/Qt 4 headers predate C++11 (dynamic exception specs, 'register').
QMAKE_CXXFLAGS += -std=gnu++98 -Wno-deprecated-copy -Wno-class-memaccess \
                  -Wno-ctor-dtor-privacy -Wno-invalid-offsetof -Wno-cast-function-type \
                  -Wno-unused-local-typedefs -Wno-misleading-indentation \
                  -Wno-return-local-addr -Wno-c++11-compat -Wno-parentheses \
                  -Wno-narrowing
# Nokia's RVCT-built libs are tagged variable-size enums; the Symbian ABI uses
# int-sized enums, same as GCC, so the warning is noise.
QMAKE_LFLAGS   += --no-enum-size-warning
EOF
# GnuPoc's elf2e32 has no bytepair compression; it warns and falls back.
# Ask for inflate (deflate) explicitly instead.
sed -i 's/--compressionmethod bytepair/--compressionmethod inflate/' \
    "$(dirname "$CONF")/../common/symbian/symbian-makefile.conf"
echo "patched $CONF"
