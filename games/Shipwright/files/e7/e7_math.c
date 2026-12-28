/* sinf/cosf/sqrtf/sqrt for the E7 (-Wl,--wrap=..., see Shipwright.pro).
 *
 * The phone's libm.dll works in software doubles (dfpaeabi.dll), and Kokiri
 * Forest alone takes ~190 sines a tick for its 64 fairies: 6-10% of the game
 * thread (on-phone samples, 2026-12-22). The ARM1136 has a hardware VFP with
 * double precision, so do the same work there: pi/2 reduction and the
 * FreeBSD/musl __sindf/__cosdf polynomials, under 1 ulp.
 */
#include <math.h>
#include <stdint.h>

extern float __real_sinf(float);
extern float __real_cosf(float);

static inline uint32_t bits(float x)
{
    union { float f; uint32_t u; } v = { x };
    return v.u & 0x7fffffff;
}

/* |x| <= ~pi/4 */
static inline float ksin(double x)
{
    const double z = x * x, w = z * z, s = z * x;
    const double r = -0x1a00f9e2cae774.0p-65 + z * 0x16cd878c3b46a7.0p-71;
    return (float)((x + s * (-0x15555554cbac77.0p-55 + z * 0x111110896efbb2.0p-59)) + s * w * r);
}
static inline float kcos(double x)
{
    const double z = x * x, w = z * z;
    const double r = -0x16c087e80f1e27.0p-62 + z * 0x199342e0ee5069.0p-68;
    return (float)(((1.0 + z * -0x1ffffffd0c5e81.0p-54) + w * 0x155553e1053a42.0p-57) + (w * z) * r);
}

/* x - n*pi/2 in *y, returns n. |x| < 2^17: n fits and n*PIO2_1 is exact. */
static inline int reduce(float x, double *y)
{
    const double t = (double)x * 6.36619772367581382433e-01;
    const int n = (int)(t >= 0 ? t + 0.5 : t - 0.5);
    const double fn = n;
    *y = ((double)x - fn * 1.57079631090164184570e+00) - fn * 1.58932547735281966916e-08;
    return n;
}

float __wrap_sinf(float x)
{
    const uint32_t ix = bits(x);
    double y;
    if (ix >= 0x48000000) return __real_sinf(x);    /* >= 2^17, inf, nan */
    if (ix < 0x39800000) return x;                  /* < 2^-12 */
    if (ix <= 0x3f490fda) return ksin(x);
    switch (reduce(x, &y) & 3) {
        case 0: return ksin(y);
        case 1: return kcos(y);
        case 2: return -ksin(y);
        default: return -kcos(y);
    }
}

float __wrap_cosf(float x)
{
    const uint32_t ix = bits(x);
    double y;
    if (ix >= 0x48000000) return __real_cosf(x);
    if (ix <= 0x3f490fda) return kcos(x);
    switch (reduce(x, &y) & 3) {
        case 0: return kcos(y);
        case 1: return -ksin(y);
        case 2: return -kcos(y);
        default: return ksin(y);
    }
}

float __wrap_sqrtf(float x)
{
#ifdef __arm__
    __asm__("fsqrts %0, %1" : "=t"(x) : "t"(x));
    return x;
#else
    return sqrtf(x);
#endif
}

double __wrap_sqrt(double x)
{
#ifdef __arm__
    __asm__("fsqrtd %P0, %P1" : "=w"(x) : "w"(x));
    return x;
#else
    return sqrt(x);
#endif
}
