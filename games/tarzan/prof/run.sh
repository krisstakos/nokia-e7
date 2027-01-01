#!/bin/sh
# E7 workload profile of Tarzan. Runs inside nokia-sm64prof, from the repository root:
#   docker run --rm -v $PWD:/work -v ROMFILE:/rom.z64:ro -v /usr/include/GLES2:/gl/GLES2:ro -v /usr/include/KHR:/gl/KHR:ro \
#     nokia-sm64prof sh /work/games/tarzan/prof/run.sh FRAMES TAG [tarzan-host options]
# then: python3 games/tarzan/prof/analyze.py build/tarzan/prof/TAG
set -e
N=$1; TAG=$2; shift 2
G=/work/games/tarzan; B=/work/build/tarzan; O=$B/prof/obj; R=$B/prof/$TAG
mkdir -p $O $R
export CF="${OPT:--O2} -march=armv6 -mtune=arm1136j-s -mfpu=vfp -mfloat-abi=softfp -marm -g1 -std=gnu11 -fno-strict-aliasing -fwrapv -fomit-frame-pointer -w -I$G/rt -I$G/host -I/gl" O
python3 $G/prof/gen_gl_stubs.py /gl/GLES2/gl2.h /gl/GLES2/gl2ext.h > $O/gl_stubs.c
ls $B/gen/rc_*.c $G/rt/*.c $G/host/main.c $G/prof/prof_gl.c $O/gl_stubs.c | xargs -P $(nproc) -I{} sh -c '
  o=$O/$(basename {} .c).o; [ -f $o ] && [ $o -nt {} ] && [ $o -nt '$G'/rt/recomp.h ] && [ -z "$ALL" ] && exit 0
  x=-std=gnu11; case {} in *gl_stubs.c) x=-std=gnu2x;; esac; arm-linux-gnueabi-gcc $CF $x -c {} -o $o || exit 255'
L=""; for f in $B/gen/rc_*.c $G/rt/*.c; do L="$L $O/$(basename $f .c).o"; done
arm-linux-gnueabi-gcc -static -o $O/prof $L $O/main.o $O/prof_gl.o $O/gl_stubs.o -lm
gcc -O2 -shared -fPIC -I/opt/qemu/include $(pkg-config --cflags glib-2.0) -o $O/libe7insn.so $G/prof/e7insn.c $(pkg-config --libs glib-2.0)
arm-linux-gnueabi-nm -n --defined-only $O/prof > $R/syms.txt
a() { awk -v s=$1 '$3==s{print "0x"$1}' $R/syms.txt; }
M="m0=$(a e7prof_frame),m1=$(a tz_gfx_task),m2=$(a gl_flush),m3=$(a tz_audio_task)"
cd $R
HOT=""; [ -z "$FROM" ] || HOT=",hot=$R/hot.csv,hoton=$(a e7prof_hot_on)"
qemu-arm -cpu arm1136 -plugin "$O/libe7insn.so,$M,out=$R/insn.csv,icache=16,dcache=16$HOT" $O/prof /rom.z64 $N "$@" > $R/log.txt || { tail -5 $R/log.txt; exit 1; }
tail -2 $R/log.txt
