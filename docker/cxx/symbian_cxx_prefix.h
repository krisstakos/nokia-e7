/*
 * Pre-include for building/using the hosted GCC 14 libstdc++ on Symbian^3 (Open C).
 * Use instead of (or before) epoc32/include/gcce/gcce.h:
 *   -include symbian_cxx_prefix.h
 */
#ifndef SYMBIAN_CXX_PREFIX_H
#define SYMBIAN_CXX_PREFIX_H

/* gthr-posix: Open C pthread functions are dllimport, no weak aliases */
#define _GLIBCXX_GTHREAD_USE_WEAK 0
/* Open C has no CLOCK_MONOTONIC: route through libsymcxx's fallback */
#ifndef SYMCXX_RT
#define clock_gettime symcxx_clock_gettime
/* Open C threads get a tiny default stack; libsymcxx's wrapper raises it */
#define pthread_create symcxx_pthread_create
#endif

/* sys/cdefs.h only enables the long long API (strtoll, llabs, lldiv, llround...)
   for ARMCC/WINSCW; GCC has long long too and libc.dso exports them */
#ifndef __LONG_LONG_SUPPORTED
#define __LONG_LONG_SUPPORTED
#endif

/* Open C stdint.h hides the limit/constant macros from C++ without these */
#ifndef __STDC_LIMIT_MACROS
#define __STDC_LIMIT_MACROS
#endif
#ifndef __STDC_CONSTANT_MACROS
#define __STDC_CONSTANT_MACROS
#endif

/* symcpp.h (pulled in by gcce.h) declares its own std::nothrow_t / std::nothrow,
   which clashes with libstdc++'s <new>; give Symbian's a different name. */
#define nothrow_t __symbian_nothrow_t
#define nothrow __symbian_nothrow
#include <gcce/gcce.h>
#undef nothrow_t
#undef nothrow

#include <stddef.h>
#include <stdarg.h>

/* Open C's assert.h predates C11's static_assert macro */
#if !defined(__cplusplus) && defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L && !defined(static_assert)
#define static_assert _Static_assert
#endif

/* Open C has no <alloca.h> and declares no alloca() */
#ifndef alloca
#define alloca __builtin_alloca
#endif

/* Open C's stddef.h predates C11 */
#if (defined(__cplusplus) && __cplusplus >= 201103L) || (defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L)
#ifndef _GCC_MAX_ALIGN_T
#define _GCC_MAX_ALIGN_T
typedef struct {
    long long __max_align_ll __attribute__((__aligned__(__alignof__(long long))));
    long double __max_align_ld __attribute__((__aligned__(__alignof__(long double))));
} max_align_t;
#endif
#endif

#include <stdapis/stdio.h>
/* stdio.h makes fileno() a macro too, which breaks ::fileno(f); the function exists */
#ifdef __cplusplus
#undef fileno
/* sys/types.h's BSD device-number macros clash with methods named major()/minor() */
#include <sys/types.h>
#undef major
#undef minor
#undef makedev
#endif
/* stdio.h: "#define vfscanf __vfscanf"; <cstdio> undefines it and then wants ::vfscanf */
#ifdef vfscanf
#undef vfscanf
#ifdef __cplusplus
extern "C" {
#endif
static inline int vfscanf(FILE *__restrict f, const char *__restrict fmt, va_list ap)
{
    return __vfscanf(f, fmt, ap);
}
#ifdef __cplusplus
}
#endif
#endif

#include <stdapis/math.h>
/* libm_aliases.h: "#define ldexpf scalbnf"; <cmath> undefines it and then wants ::ldexpf */
#ifdef ldexpf
#undef ldexpf
#ifdef __cplusplus
extern "C" {
#endif
static inline float ldexpf(float x, int e) { return scalbnf(x, e); }
#ifdef __cplusplus
}
#endif
#endif

/* C99 math functions Open C's libm lacks (and <cmath> brings into std::) */
#ifdef __cplusplus
extern "C" {
#endif
static inline double log2(double x) { return log(x) * 1.44269504088896340736; }
static inline float log2f(float x) { return (float)log2((double)x); }
static inline long double log2l(long double x) { return log2((double)x); }
static inline double nan(const char *s) { (void)s; return __builtin_nan(""); }
static inline float nanf(const char *s) { (void)s; return __builtin_nanf(""); }
static inline long double nanl(const char *s) { (void)s; return __builtin_nan(""); }
static inline double tgamma(double x)
{
    if (x < 0.5) /* reflection */
        return 3.14159265358979323846 / (sin(3.14159265358979323846 * x) * exp(lgamma(1.0 - x)));
    return exp(lgamma(x));
}
static inline float tgammaf(float x) { return (float)tgamma((double)x); }
static inline long double tgammal(long double x) { return tgamma((double)x); }

/* C99 long double variants: Open C has them under "#if 0" (or as macros that
   <cmath> undefines). long double == double on ARM EABI, so forward. */
#undef acoshl
#undef asinhl
#undef atanhl
#undef cbrtl
#undef erfl
#undef erfcl
#undef expm1l
#undef lgammal
#undef log1pl
#undef logbl
#undef nearbyintl
#undef rintl
#undef roundl
#undef fminl
#undef hypotl
#undef remainderl
#undef nextafterl
#undef exp2l
#undef fmal
#undef lrintl
#undef lroundl
#undef llrintl
#undef llroundl
#undef remquol
#undef scalbnl
#undef nexttoward
#undef nexttowardl
#define SYMCXX_LD1(n) static inline long double n##l(long double x) { return n((double)x); }
#define SYMCXX_LD2(n) static inline long double n##l(long double x, long double y) { return n((double)x, (double)y); }
SYMCXX_LD1(acosh) SYMCXX_LD1(asinh) SYMCXX_LD1(atanh) SYMCXX_LD1(cbrt)
SYMCXX_LD1(erf) SYMCXX_LD1(erfc) SYMCXX_LD1(expm1) SYMCXX_LD1(lgamma)
SYMCXX_LD1(log1p) SYMCXX_LD1(logb) SYMCXX_LD1(nearbyint) SYMCXX_LD1(rint) SYMCXX_LD1(round)
SYMCXX_LD2(fmin) SYMCXX_LD2(hypot) SYMCXX_LD2(remainder) SYMCXX_LD2(nextafter)
#undef SYMCXX_LD1
#undef SYMCXX_LD2
static inline long double exp2l(long double x) { return exp2((double)x); }
static inline long double fmal(long double x, long double y, long double z) { return fma((double)x, (double)y, (double)z); }
static inline long lrintl(long double x) { return lrint((double)x); }
static inline long lroundl(long double x) { return lround((double)x); }
static inline long long llrintl(long double x) { return llrint((double)x); }
static inline long long llroundl(long double x) { return llround((double)x); }
static inline long double remquol(long double x, long double y, int *q) { return remquo((double)x, (double)y, q); }
static inline long double scalbnl(long double x, int e) { return scalbn((double)x, e); }
static inline double nexttoward(double x, long double y) { return nextafter(x, (double)y); }
static inline long double nexttowardl(long double x, long double y) { return nextafter((double)x, (double)y); }
#ifdef __cplusplus
}
#endif

#endif
