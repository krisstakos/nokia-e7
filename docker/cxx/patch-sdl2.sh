#!/bin/bash
# Makes SDL 2.32's "minimal UNIX" build (dummy video/audio, pthreads) compile
# against Open C.  usage: patch-sdl2.sh <SDL source dir>
set -euo pipefail
cd "$1"
# select() and fd_set live in <sys/select.h> (Open C has no poll())
sed -i 's|^#include <sys/time.h>$|#include <sys/time.h>\n#include <sys/select.h>|' src/core/unix/SDL_poll.c
grep -q 'sys/select.h' src/core/unix/SDL_poll.c
# no processes to spawn a browser with
sed -i 's|^int SDL_SYS_OpenURL(const char \*url)$|int SDL_SYS_OpenURL(const char *url)\n#ifdef __SYMBIAN32__\n{ (void)url; return SDL_Unsupported(); }\n#else|' src/misc/unix/SDL_sysurl.c
echo '#endif' >> src/misc/unix/SDL_sysurl.c
grep -q '__SYMBIAN32__' src/misc/unix/SDL_sysurl.c
# no signals; only the SCHED_RR policy
sed -i 's|^#if !defined(__NACL__)$|#if !defined(__NACL__) \&\& !defined(__SYMBIAN32__)|' src/thread/pthread/SDL_systhread.c
sed -i 's|^#include "SDL_system.h"$|#include "SDL_system.h"\n#ifdef __SYMBIAN32__\n#ifndef SCHED_OTHER\n#define SCHED_OTHER SCHED_RR\n#endif\n#ifndef SCHED_FIFO\n#define SCHED_FIFO SCHED_RR\n#endif\n#endif|' src/thread/pthread/SDL_systhread.c
grep -q 'define SCHED_OTHER SCHED_RR' src/thread/pthread/SDL_systhread.c
grep -q 'defined(__NACL__) && !defined(__SYMBIAN32__)' src/thread/pthread/SDL_systhread.c
# Open C's ctype.h has no isblank()
sed -i 's|^#if defined(HAVE_CTYPE_H) && defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L$|& \&\& !defined(__SYMBIAN32__)|' src/stdlib/SDL_stdlib.c
grep -q '199901L && !defined(__SYMBIAN32__)' src/stdlib/SDL_stdlib.c
# Static only, no dlopen: without this every SDL file renames its functions
# SDL_Foo_REAL for a jump table that SDL_dynapi.c then doesn't build (it sees
# DYNAPI_NEEDS_DLOPEN without HAVE_DLOPEN), leaving SDL_Init & co undefined
sed -i 's|^#elif defined(__NGAGE__)$|#elif defined(__NGAGE__) \|\| defined(__SYMBIAN32__)|' src/dynapi/SDL_dynapi.h
grep -q 'defined(__NGAGE__) || defined(__SYMBIAN32__)' src/dynapi/SDL_dynapi.h
