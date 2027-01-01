/* What the recompiled game code is written in (see tools/recomp.py). */
#ifndef TZ_RECOMP_H
#define TZ_RECOMP_H
#include <stdint.h>
#include <string.h>

typedef uint8_t u8; typedef int8_t s8; typedef uint16_t u16; typedef int16_t s16;
typedef uint32_t u32; typedef int32_t s32; typedef uint64_t u64; typedef int64_t s64;
typedef union { float f; double d; } tz_fpr;

#ifdef __cplusplus
extern "C" {
#endif

#define TZ_RAM_SIZE 0x400000u
/* 4 MB of N64 RAM as native 32-bit words: word at a, half at a^2, byte at a^3 */
extern u32 tz_ram[TZ_RAM_SIZE / 4 + 64];
extern u32 tz_sp;                         /* N64 stack pointer of the running thread */
extern tz_fpr tz_f0, tz_f12, tz_f14;      /* FP result and arguments */

#ifdef TZ_CHECK                           /* host debug build: bounds and alignment */
u32 tz_check(u32 a, u32 n);
#define TZ_P(a, n) ((u8 *)tz_ram + tz_check((a), (n)))
#else
#define TZ_P(a, n) ((u8 *)tz_ram - 0x80000000u + (uintptr_t)(u32)(a))
#endif

#define LW(a)  (*(u32 *)TZ_P(a, 4))
#define LH(a)  ((u32)(s32)*(s16 *)TZ_P((a) ^ 2, 2))
#define LHU(a) ((u32)*(u16 *)TZ_P((a) ^ 2, 2))
#define LB(a)  ((u32)(s32)*(s8 *)TZ_P((a) ^ 3, 1))
u32 tz_text(u32 str);
extern int tz_level_done;
#define LBU(a) ((u32)*(u8 *)TZ_P((a) ^ 3, 1))
#define SW(a, v) (*(u32 *)TZ_P(a, 4) = (v))
#define SH(a, v) (*(u16 *)TZ_P((a) ^ 2, 2) = (u16)(v))
#define SB(a, v) (*(u8 *)TZ_P((a) ^ 3, 1) = (u8)(v))
#define LF(a)  (*(float *)TZ_P(a, 4))
#define SF(a, v) (*(float *)TZ_P(a, 4) = (v))

static inline u32 F2I(float f) { u32 u; memcpy(&u, &f, 4); return u; }
static inline float I2F(u32 u) { float f; memcpy(&f, &u, 4); return f; }
static inline u64 D2L(double d) { u64 u; memcpy(&u, &d, 8); return u; }
static inline double L2D(u64 u) { double d; memcpy(&d, &u, 8); return d; }
#define HI(d) ((u32)(D2L(d) >> 32))
#define LO(d) ((u32)D2L(d))
#define SETHI(d, v) L2D((D2L(d) & 0xffffffffu) | (u64)(u32)(v) << 32)
#define SETLO(d, v) L2D((D2L(d) & ~(u64)0xffffffffu) | (u32)(v))
static inline double LD(u32 a) { return L2D((u64)LW(a) << 32 | LW(a + 4)); }
static inline void SD(u32 a, double d) { u64 u = D2L(d); SW(a, (u32)(u >> 32)); SW(a + 4, (u32)u); }

static inline u32 LWL(u32 r, u32 a) { u32 s = (a & 3) * 8; return LW(a & ~3u) << s | (s ? r & ((1u << s) - 1) : 0); }
static inline u32 LWR(u32 r, u32 a) { u32 s = (3 - (a & 3)) * 8; return LW(a & ~3u) >> s | (s ? r & ~(0xffffffffu >> s) : 0); }
static inline void SWL(u32 a, u32 v) { u32 s = (a & 3) * 8, w = LW(a & ~3u); SW(a & ~3u, v >> s | (s ? w & ~(0xffffffffu >> s) : 0)); }
static inline void SWR(u32 a, u32 v) { u32 s = (3 - (a & 3)) * 8, w = LW(a & ~3u); SW(a & ~3u, v << s | (s ? w & ((1u << s) - 1) : 0)); }

#ifdef __arm__                            /* vcvt saturates like the N64's trunc.w */
#define TRUNCW(x) ((u32)(s32)(x))
#else
static inline u32 TRUNCW(double x) { return x >= 2147483648.0 || x != x ? 0x7fffffffu : x < -2147483648.0 ? 0x80000000u : (u32)(s32)x; }
#endif
#define FLOORW(x) TRUNCW(__builtin_floor(x))
#define CEILW(x) TRUNCW(__builtin_ceil(x))
#define ROUNDW(x) TRUNCW(__builtin_floor((x) + 0.5))
#define SQRTF(x) __builtin_sqrtf(x)
#define SQRT(x) __builtin_sqrt(x)
#define FABSF(x) __builtin_fabsf(x)
#define FABS(x) __builtin_fabs(x)
#define UNORD(a, b) __builtin_isunordered(a, b)

#define DIV(a, b) do { s32 x = (s32)(a), y = (s32)(b); \
	if (y == 0) { lo = x < 0 ? 1u : ~0u; hi = (u32)x; } \
	else if (y == -1) { lo = 0u - (u32)x; hi = 0; } \
	else { s32 q = x / y; lo = (u32)q; hi = (u32)(x - q * y); } } while (0)
#define DIVU(a, b) do { u32 x = (a), y = (b); \
	if (y == 0) { lo = ~0u; hi = x; } else { u32 q = x / y; lo = q; hi = x - q * y; } } while (0)
#define RET64(v0, v1) ((u64)(v1) << 32 | (v0))

/* calls through pointers and into overlays */
#define TZ_MAIN_BASE 0x80000400u
#define TZ_MAIN_SIZE 0x48000u
extern void *tz_main_fn[TZ_MAIN_SIZE / 4];
void *tz_fn_slow(u32 a);
static inline void *tz_fn(u32 a)
{
	u32 o = a - TZ_MAIN_BASE;
	void *f;
	if (o < TZ_MAIN_SIZE && (f = tz_main_fn[o >> 2]) != 0) return f;
	return tz_fn_slow(a);
}
#define TZ_FN(rt, a) ((rt (*)(u32, u32, u32, u32))tz_fn(a))

void tz_break(u32 pc);
void tz_bad_jump(u32 a) __attribute__((noreturn));
void tz_lowlevel(const char *name);
void tz_idle(void) __attribute__((noreturn));   /* for (;;) {} */
void tz_poll(void);
#define TZ_POLL() tz_poll()

#ifdef TZ_TRACE
void tz_enter(u32 pc);
#define TZ_ENTER(pc) tz_enter(pc)
#else
#define TZ_ENTER(pc) do { } while (0)
#endif
#define TZ_SITE(pc) do { } while (0)

#ifdef __cplusplus
}
#endif
#endif
