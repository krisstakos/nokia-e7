#!/bin/bash
# Builds a hosted GCC 14.2 libstdc++ for arm-none-symbianelf on top of Open C
# and installs it as a self-contained "C++ SDK" (used by docker/Dockerfile.cxx):
#
#   $PREFIX/lib/libsymcxx.a                 libstdc++ + Symbian runtime glue
#   $PREFIX/include/c++/...                 the C++ headers
#   $PREFIX/include/symbian_cxx_prefix.h    pre-include that reconciles Open C with them
#   (docker/Dockerfile.cxx adds the sym-gcc/sym-g++ drivers, symbian-cxx.mk and
#    the CMake toolchain file)
#
# usage: build-libstdcxx.sh <gcc-14.2.0 source dir> <prefix>   (inside nokia-qt)
#
# The toolchain's own libstdc++ is freestanding (no string/vector/thread...).
# This one is configured as a FreeBSD host (Open C is FreeBSD-derived) with
# posix gthreads over Open C's libpthread, and links test programs against the
# Open C import libraries so configure's link tests mean something.
set -euo pipefail
SRC=$(cd "$1" && pwd)
PREFIX=$2
HERE=$(cd "$(dirname "$0")" && pwd)
G=/opt/symbian/gcc
E=/opt/symbian/sdk/epoc32
B=$G/bin/arm-none-symbianelf-
WORK=$(mktemp -d)
JOBS=${JOBS:-$(nproc)}

# ---- source patches -----------------------------------------------------------
# FreeBSD's ctype headers (__istype, __maskrune) aren't in Open C: generic locale
sed -i '/^  freebsd\*)$/{n;s|os_include_dir="os/bsd/freebsd"|os_include_dir="os/generic"|}' \
    "$SRC/libstdc++-v3/configure.host"
grep -A1 '^  freebsd\*)$' "$SRC/libstdc++-v3/configure.host" | grep -q os/generic
# Open C's pthread functions are dllimport: no weak references to them
cat > "$SRC/libgcc/gthr-default.h" <<'EOF'
/* Symbian: Open C pthread functions are dllimport, so no weak aliases */
#undef GTHREAD_USE_WEAK
#define GTHREAD_USE_WEAK 0
#include "gthr-posix.h"
EOF
# long double == double here and Open C maps expl & co to the double versions
# with macros, which the stubs would collide with
: > "$SRC/libstdc++-v3/src/c++98/math_stubs_long_double.cc"

# ---- compiler wrappers ----------------------------------------------------------
mkdir -p "$PREFIX/include" "$PREFIX/lib"
cp "$HERE/symbian_cxx_prefix.h" "$PREFIX/include/"
SYMDEF="-D__SYMBIAN32__ -D__GCCE__ -D__EPOC32__ -D__MARM__ -D__EABI__ -D__MARM_ARMV5__ -D__MARM_INTERWORK__ -D__EXE__ -D__SUPPORT_CPP_EXCEPTIONS__"
SYMINC="-nostdinc -include $PREFIX/include/symbian_cxx_prefix.h -isystem $E/include/stdapis -isystem $E/include -isystem $E/include/variant -isystem $E/include/platform -isystem $G/lib/gcc/arm-none-symbianelf/14.2.0/include"
ARCH="-march=armv6 -mfpu=vfp -mfloat-abi=softfp -marm -mthumb-interwork -fsigned-char"
mkdir -p "$WORK/wrap"
for t in gcc g++; do
cat > "$WORK/wrap/arm-$t" <<EOF
#!/bin/sh
# report a posix thread model so libstdc++ uses gthr-posix (Open C has pthreads)
for a in "\$@"; do [ "\$a" = "-v" ] && [ \$# -eq 1 ] && { ${B}$t -v 2>&1 | sed 's/Thread model: single/Thread model: posix/' >&2; exit 0; }; done
link=1
for a in "\$@"; do case "\$a" in -c|-E|-S|-M|-MM) link=0;; esac; done
if [ \$link = 1 ]; then
  # link test programs as a shared object against the Open C import libraries:
  # an undefined symbol still fails, as configure expects
  exec ${B}$t $ARCH $SYMDEF $SYMINC "\$@" -nostdlib -shared -Wl,--no-undefined -Wl,--entry=main \\
    -L$E/release/armv5/lib -l:libc.dso -l:libm.dso -l:libpthread.dso -l:euser.dso -l:drtaeabi.dso -l:dfpaeabi.dso -l:scppnwdl.dso -lgcc
fi
exec ${B}$t $ARCH $SYMDEF $SYMINC "\$@"
EOF
chmod +x "$WORK/wrap/arm-$t"
done

# ---- configure + build ------------------------------------------------------------
# Open C has the double math functions; configure can't see the long double
# ones because they are macros. Tell it they exist.
CACHE=()
for f in acos asin atan2 atan ceil cos cosh exp fabs floor fmod frexp sqrt hypot ldexp log log10 modf pow sin sinh tan tanh; do
    CACHE+=("glibcxx_cv_func_${f}l_use=yes" "ac_cv_func_${f}l=yes")
done
mkdir -p "$WORK/build" && cd "$WORK/build"
env "${CACHE[@]}" CC="$WORK/wrap/arm-gcc" CXX="$WORK/wrap/arm-g++" AR=${B}ar RANLIB=${B}ranlib NM=${B}nm AS=${B}as \
    CFLAGS="-O2 -g0" CXXFLAGS="-O2 -g0" \
  "$SRC/libstdc++-v3/configure" --host=arm-unknown-freebsd6 --build=x86_64-pc-linux-gnu \
    --prefix="$PREFIX" --disable-shared --enable-static --disable-multilib --enable-threads=posix \
    --disable-libstdcxx-pch --disable-nls --disable-libstdcxx-verbose --enable-clocale=generic \
    --disable-libstdcxx-filesystem-ts --disable-libstdcxx-backtrace --with-gxx-include-dir="$PREFIX/include/c++" \
    --disable-symvers --disable-wchar_t --disable-libstdcxx-dual-abi --with-default-libstdcxx-abi=new \
    > configure.log 2>&1 || { tail -40 configure.log; exit 1; }
grep -q "checking for gthreads library... yes" configure.log || { echo "gthreads not detected"; exit 1; }
# std::strtoll, std::round & co need these (see the prefix header's fixes)
for c in "ISO C99 support in <stdlib.h> for C++11... yes" "ISO C99 function support for C++11 in <math.h>... yes"; do
    grep -qF "$c" configure.log || { echo "configure: missing '$c'"; grep -n 'C99' configure.log; exit 1; }
done
make -j"$JOBS" > make.log 2>&1 || { grep -m20 -B2 -A5 "error" make.log; exit 1; }
make install > install.log 2>&1 || { tail -30 install.log; exit 1; }

# ---- libsymcxx.a ------------------------------------------------------------------
# Under its own name: qmake puts the toolchain's lib dir (with the freestanding
# libstdc++.a) first on the link line, so -lstdc++ would pick the wrong one.
#  - symcxx_rt.o adds __cxa_atexit/__dso_handle, a working clock_gettime and
#    definitions for the weak undefined refs elf2e32 crashes on.
#  - It is linked into cow-stdexcept.o (the object holding the weak _ITM_*
#    refs) because weak refs alone never pull an archive member in.
#  - Every clock_gettime call is redirected to symcxx_clock_gettime, every
#    pthread_create to symcxx_pthread_create (bigger default stack).
#  - symcxx_extra.o (own member) has the libatomic calls ARMv6 needs (1/2/8-byte
#    and generic atomics). There is no thread pointer: thread_local doesn't link.
L=$PREFIX/lib
${B}gcc $ARCH $SYMDEF $SYMINC -DSYMCXX_RT -O2 -c "$HERE/symcxx_rt.c" -o "$WORK/symcxx_rt.o"
mkdir -p "$WORK/ar" && (cd "$WORK/ar" && ${B}ar x "$L/libstdc++.a" cow-stdexcept.o)
${B}ld -r "$WORK/ar/cow-stdexcept.o" "$WORK/symcxx_rt.o" -o "$WORK/cow-rt.o"
${B}objcopy --redefine-sym clock_gettime=symcxx_clock_gettime --redefine-sym pthread_create=symcxx_pthread_create "$L/libstdc++.a" "$L/libsymcxx.a"
${B}ar d "$L/libsymcxx.a" cow-stdexcept.o
cp "$WORK/cow-rt.o" "$WORK/ar/cow-stdexcept.o"
${B}ar rs "$L/libsymcxx.a" "$WORK/ar/cow-stdexcept.o"
# Throwing is Symbian's (drtaeabi.dso: __cxa_throw/__cxa_rethrow with its own
# unwinder). libsupc++'s eh_throw.o would override those as soon as anything
# pulls it in (std::make_exception_ptr does, via __cxa_init_primary_exception),
# and it needs an _Unwind_RaiseException nothing provides.
${B}ar d "$L/libsymcxx.a" eh_throw.o
# __terminate_handler (= &abort, an import elf2e32 can't relocate in .data) moves to symcxx_extra.o
${B}ar d "$L/libsymcxx.a" eh_term_handler.o
# globals_io.o (iostream init, init_priority 90) emits a writable
# .init_array.00090; merged into .init_array it makes the whole section RW, and
# elf2e32 then relocates the constructor table wrongly (crash in
# __cpp_initialize__aeabi_). Clear the write flag like every other .init_array
# (objcopy can't without dropping the section's relocation).
(cd "$WORK/ar" && ${B}ar x "$L/libsymcxx.a" globals_io.o \
  && python3 "$HERE/elf-readonly-section.py" globals_io.o .init_array.00090 \
  && ${B}ar r "$L/libsymcxx.a" globals_io.o)
# libatomic calls + EH stubs, as their own member (see symcxx_extra.c)
${B}gcc $ARCH $SYMDEF $SYMINC -DSYMCXX_RT -O2 -c "$HERE/symcxx_extra.c" -o "$WORK/ar/symcxx_extra.o"
${B}ar rs "$L/libsymcxx.a" "$WORK/ar/symcxx_extra.o"
# only libsymcxx.a is meant to be linked
rm -f "$L"/libstdc++* "$L"/libsupc++* "$L"/*.la
rm -rf "$PREFIX/share"
rm -rf "$WORK"
echo "libsymcxx installed in $PREFIX"
