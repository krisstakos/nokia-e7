/* The N-Gage platform as the game sees it: C library, objects with virtual
 * functions (display, input, files, saves, audio), and the game's own stack. */
#include "bb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>

static char saveDir[200];
const char *bb_save_dir(void) { return saveDir; }

void bb_log(const char *fmt, ...) {
    char b[400]; va_list a;
    va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a);
    host_log(b);
}

/* ---------------------------------------------------------------- memory */
/* The game reads the word before a block as its size, as Symbian's heap has it. */
u32 bb_heap_lo = 0xffffffffu, bb_heap_hi = 0;
#define MAGIC 0xB0B0CE11u
void *bb_i_malloc(u32 n) {
    if (!n) n = 8;
    n = (n + 7) & ~7u;
    u32 *p = malloc(n + 8);
    if (!p) { bb_log("out of memory: %u", (unsigned)n); return 0; }
    p[0] = MAGIC; p[1] = n;
    memset(p + 2, 0, n);
    if ((u32)p < bb_heap_lo) bb_heap_lo = (u32)p;
    if ((u32)p + n + 8 > bb_heap_hi) bb_heap_hi = (u32)p + n + 8;
    return p + 2;
}
void bb_i_free(void *q) {
    if (!q) return;
    u32 *p = (u32 *)q - 2;
    if (((u32)q & 7) || p[0] != MAGIC) { bb_log("free of a stranger %p", q); return; }
    if (p[1] >= 512) tex_forget((u32)q, (u32)q + p[1]);
    p[0] = 0;
    free(p);
}

/* ---------------------------------------------------- compiler's helpers */
void bb_i_memcpy(void *d, const void *s, u32 n) { memcpy(d, s, n); }
void bb_i_memmove(void *d, const void *s, u32 n) { memmove(d, s, n); }
void bb_i_memclr(void *d, u32 n) { memset(d, 0, n); }
void bb_i_memset_aeabi(void *d, u32 n, int v) { memset(d, v, n); }
float bb_i_ul2f(unsigned long long v) { return (float)v; }

typedef void (*vf1)(u32); typedef void (*vf2)(u32, u32);
u32 bb_i_cxa_vec_ctor(u32 p, u32 n, u32 size, u32 ctor, u32 dtor) {
    (void)dtor;
    if (ctor) for (u32 i = 0; i < n; i++) ((vf1)ctor)(p + i * size);
    return p;
}
u32 bb_i_vec_ctor_nocookie_nodtor(u32 p, u32 ctor, u32 size, u32 n) { return bb_i_cxa_vec_ctor(p, n, size, ctor, 0); }
u32 bb_i_cxa_vec_dtor(u32 p, u32 n, u32 size, u32 dtor) {
    if (dtor) while (n--) ((vf1)dtor)(p + n * size);
    return p;
}
u32 bb_i_cxa_vec_cctor(u32 d, u32 s, u32 n, u32 size, u32 cctor, u32 dtor) {
    (void)dtor;
    if (!cctor) memcpy((void *)d, (void *)s, n * size);
    else for (u32 i = 0; i < n; i++) ((vf2)cctor)(d + i * size, s + i * size);
    return d;
}
u32 bb_i_cxa_vec_new2(u32 n, u32 size, u32 pad, u32 ctor, u32 dtor) {
    u32 b = (u32)bb_i_malloc(n * size + pad);
    if (!b) return 0;
    b += pad;
    if (pad) { R32(b - 8) = size; R32(b - 4) = n; }
    return bb_i_cxa_vec_ctor(b, n, size, ctor, dtor);
}
u32 bb_i_vec_delete(u32 p, u32 dtor) {
    if (!p) return 0;
    bb_i_cxa_vec_dtor(p, R32(p - 4), R32(p - 8), dtor);
    bb_i_free((void *)(p - 8));
    return p;
}
int bb_i_cxa_guard_acquire(u32 *g) { return !(*g & 1); }
void bb_i_cxa_guard_release(u32 *g) { *g |= 1; }
u32 bb_i_dummy_typeinfo[4];

static void dead(const char *what, u32 a, u32 b, u32 from);
#define FROM ((u32)__builtin_return_address(0))
void bb_i_unwind_pr(void) { }
u32  bb_i_cxa_allocate_exception(u32 n) { return (u32)bb_i_malloc(n + 128); }
void bb_i_cxa_throw(u32 obj, u32 type) { dead("throw", obj, type, FROM); }
void bb_i_cxa_begin_catch(void) { }
void bb_i_cxa_end_catch(void) { }
void bb_i_cxa_call_unexpected(void) { dead("unexpected exception", 0, 0, FROM); }
void bb_i_cxa_end_cleanup(void) { dead("end cleanup", 0, 0, FROM); }
void bb_i_cxa_pure_virtual(void) { dead("pure virtual", 0, 0, FROM); }
void bb_i_exit(int n) { dead("exit", (u32)n, 0, FROM); }
void bb_i_panic(u32 a, u32 b) { dead("panic", a, b, FROM); }
void bb_i_ll_addls(u32 a, u32 b) { dead("ll_addls", a, b, FROM); }
void bb_i_ll_cmpge(u32 a, u32 b) { dead("ll_cmpge", a, b, FROM); }
void bb_i_ll_cmpu(u32 a, u32 b) { dead("ll_cmpu", a, b, FROM); }

/* ------------------------------------------------------------- C library */
int bb_i_isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int bb_i_isdigit(int c) { return c >= '0' && c <= '9'; }
int bb_i_islower(int c) { return c >= 'a' && c <= 'z'; }
int bb_i_isupper(int c) { return c >= 'A' && c <= 'Z'; }
int bb_i_isspace(int c) { return c == ' ' || (c >= 9 && c <= 13); }
int bb_i_tolower(int c) { return bb_i_isupper(c) ? c + 32 : c; }
int bb_i_toupper(int c) { return bb_i_islower(c) ? c - 32 : c; }
int bb_i_memcmp(const void *a, const void *b, u32 n) { return memcmp(a, b, n); }
int bb_i_strcmp(const char *a, const char *b) { return strcmp(a, b); }
int bb_i_strncmp(const char *a, const char *b, u32 n) { return strncmp(a, b, n); }
int bb_i_strcasecmp(const char *a, const char *b) {
    int x, y;
    do { x = bb_i_tolower((u8)*a++); y = bb_i_tolower((u8)*b++); } while (x && x == y);
    return x - y;
}
char *bb_i_strcat(char *a, const char *b) { return strcat(a, b); }
char *bb_i_strcpy(char *a, const char *b) { return strcpy(a, b); }
char *bb_i_strchr(const char *a, int c) { return strchr(a, c); }
char *bb_i_strrchr(const char *a, int c) { return strrchr(a, c); }
u32 bb_i_strlen(const char *a) { return strlen(a); }
char *bb_i_strtok(char *a, const char *b) { return strtok(a, b); }
long bb_i_strtol(const char *a, char **e, int b) { return strtol(a, e, b); }
unsigned long bb_i_strtoul(const char *a, char **e, int b) { return strtoul(a, e, b); }
int bb_i_sprintf(char *o, const char *f, ...) {
    va_list a; va_start(a, f); int n = vsprintf(o, f, a); va_end(a); return n;
}
/* wide characters are 16 bits here */
u32 bb_i_wcslen(const u16 *s) { u32 n = 0; while (s[n]) n++; return n; }
u16 *bb_i_wcscpy(u16 *d, const u16 *s) { u16 *r = d; while ((*d++ = *s++)) { } return r; }
u16 *bb_i_wcscat(u16 *d, const u16 *s) { bb_i_wcscpy(d + bb_i_wcslen(d), s); return d; }
int bb_i_swprintf(u16 *o, u32 cap, const u16 *f, ...) {
    /* the few formats it uses: a word at a time, through the 8-bit printf */
    va_list a; va_start(a, f);
    u32 n = 0;
#define PUT(c) do { if (n + 1 < cap) o[n] = (u16)(c); n++; } while (0)
    while (*f) {
        if (*f != '%') { PUT(*f); f++; continue; }
        char spec[16], b[64]; int k = 0, big = 0;
        spec[k++] = '%'; f++;
        while (*f && strchr("-+ #0123456789.lhL", (char)*f) && k < 14) { if (*f != 'l' && *f != 'h') spec[k++] = (char)*f; else big++; f++; }
        const char c = (char)*f; if (!c) break;
        f++; spec[k++] = c; spec[k] = 0;
        if (c == '%') PUT('%');
        else if (c == 'c') PUT(va_arg(a, int));
        else if (c == 's' || c == 'S') { const u16 *s = va_arg(a, const u16 *); while (s && *s) { PUT(*s); s++; } }
        else {
            if (c == 'f' || c == 'g' || c == 'e') snprintf(b, sizeof b, spec, va_arg(a, double));
            else snprintf(b, sizeof b, spec, va_arg(a, int));
            for (char *p = b; *p; p++) PUT(*p);
        }
        (void)big;
    }
    va_end(a);
    if (cap) o[n < cap ? n : cap - 1] = 0;
    return n < cap ? (int)n : -1;
}
static u32 seed = 1;
int bb_i_rand(void) { seed = seed * 1103515245u + 12345u; return (int)((seed >> 1) & 0x7fffffff); }
u32 bb_i_time(u32 *t) { u32 v = (u32)(1700000000u + host_time_us() / 1000000u); if (t) *t = v; return v; }
static int brokenTime[12];
int *bb_i_localtime(void) { return brokenTime; }
char *bb_i_asctime(void) { return (char *)"E7\n"; }
void *bb_i_fopen(const char *n) { bb_log("fopen %s", n); return 0; }
int bb_i_fclose(void) { return 0; }
u32 bb_i_crc32(u32 c, const u8 *p, u32 n) {
    if (!p) return 0;
    c = ~c;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1))); }
    return ~c;
}

/* --------------------------------------------------------------- maths */
double bb_i_infinite(double x) { (void)x; return HUGE_VAL; }
double bb_i_atan2(double a, double b) { return atan2(a, b); }
double bb_i_fmod(double a, double b) { return b != 0 ? fmod(a, b) : 0; }
double bb_i_pow(double a, double b) { return pow(a, b); }
double bb_i_sin(double a) { return sin(a); }
double bb_i_sqrt(double a) { return a > 0 ? sqrt(a) : 0; }
float bb_i_floorf(float x) {
    if (!(x > -8388608.0f && x < 8388608.0f)) return x;
    float t = (float)(int)x;
    return t > x ? t - 1.0f : t;
}
float bb_i_fmodf(float a, float b) {
    if (b == 0) return 0;
    if (b < 0) b = -b;
    float s = a < 0 ? -a : a, q = s / b;
    if (q > 65536.0f) return fmodf(a, b);
    s -= (float)(int)q * b;
    if (s < 0) s += b; else if (s >= b) s -= b;
    return a < 0 ? -s : s;
}
/* sin on [-pi/2, pi/2], enough for float */
static float sinpoly(float x) {
    const float z = x * x;
    return x + x * z * (-1.6666654611e-1f + z * (8.3321608736e-3f + z * -1.9515295891e-4f));
}
static float cospoly(float x) {
    const float z = x * x;
    return 1.0f - 0.5f * z + z * z * (4.166664568298827e-2f + z * (-1.388731625493765e-3f + z * 2.443315711809948e-5f));
}
static float sincos1(float x, int add) {
    if (!(x > -100000.0f && x < 100000.0f)) return add ? cosf(x) : sinf(x);
    const float k = x * 0.636619772f;
    const int q = (int)(k + (k < 0 ? -0.5f : 0.5f));
    const float y = ((x - q * 1.5703125f) - q * 4.837512969970703125e-4f) - q * 7.54978995489188216e-8f;
    const int n = q + add;
    const float r = (n & 1) ? cospoly(y) : sinpoly(y);
    return (n & 2) ? -r : r;
}
float bb_i_sinf(float x) { return sincos1(x, 0); }
float bb_i_cosf(float x) { return sincos1(x, 1); }
float bb_i_tanf(float x) { const float c = bb_i_cosf(x); return c != 0 ? bb_i_sinf(x) / c : HUGE_VALF; }
float bb_i_atanf(float x) {
    const float a = x < 0 ? -x : x;
    float t = a, y = 0;
    if (a > 2.414213562373095f) { y = 1.5707963267948966f; t = -1.0f / a; }
    else if (a > 0.4142135623730950f) { y = 0.7853981633974483f; t = (a - 1.0f) / (a + 1.0f); }
    const float z = t * t;
    y += (((8.05374449538e-2f * z - 1.38776856032e-1f) * z + 1.99777106478e-1f) * z - 3.33329491539e-1f) * z * t + t;
    return x < 0 ? -y : y;
}
float bb_i_atan2f(float y, float x) {
    if (x == 0) return y > 0 ? 1.5707963267948966f : y < 0 ? -1.5707963267948966f : 0;
    const float a = bb_i_atanf(y / x);
    return x > 0 ? a : y < 0 ? a - 3.141592653589793f : a + 3.141592653589793f;
}
float bb_i_acosf(float x) {
    if (x >= 1) return 0;
    if (x <= -1) return 3.141592653589793f;
    return bb_i_atan2f(sqrtf(1.0f - x * x), x);
}

/* ------------------------------------------------- the game's own stack */
extern void bb_switch(void **save, void *to);
#define STACK (256 * 1024)
static void *hostSp, *gameSp;
static int inGame, ended;
void bb_yield(void) { inGame = 0; bb_switch(&gameSp, hostSp); inGame = 1; }
static void dead(const char *what, u32 a, u32 b, u32 from) {
    bb_log("game stopped: %s %x %x from %x", what, a, b, (from - (u32)bb_code) < 0xED87C ? from - (u32)bb_code + 0x8000 : from);
    /* what may be return addresses, for finding out who did it */
    char line[300]; int n = 0; const u32 *sp = (const u32 *)__builtin_frame_address(0);
    for (int i = 0; i < 300 && n < 250; i++) {
        const u32 v = sp[i] - (u32)bb_code + 0x8000;
        if (v > 0x8000 && v < 0xEB000) n += snprintf(line + n, sizeof line - n, " %x", (unsigned)v);
    }
    bb_log("stack:%s", line);
    ended = 1;
    for (;;) bb_yield();
}
static void game_main(void) {
    inGame = 1;
    CALL(G(0x80C8), 0, 0, 0, 0);            /* its static constructors */
    CALL(G(0x5A240), 0, 0, 0, 0);
    bb_log("the game returned");
    ended = 1;
    for (;;) bb_yield();
}
int bb_frame(void) {
    if (ended) return 0;
    frame_start();
    bb_switch(&hostSp, gameSp);
    frame_finish();
    return !ended;
}
/* its loader thread runs to the end where it is started */
int bb_i_pthread_create(u32 *h, void *attr, u32 start, u32 arg) {
    (void)attr;
    if (h) *h = 1;
    CALL(start, arg, 0, 0, 0);
    return 0;
}
void bb_i_nanosleep(void) { bb_yield(); }
unsigned long long bb_i_ngi_time_us(void) { return host_time_us(); }
unsigned long long hook_frame_end(void) { bb_yield(); return host_time_us(); }

/* -------------------------------------------------------------- objects */
typedef struct Obj { void **vt; int refs; u32 id, pad; u32 pos, size, x, y; } Obj;
static void *noopTable[32];
static Obj objs[40]; static void *tables[40][32]; static int nobj;
#define M static u32
M noop(void) { return 0; }
M one(void) { return 1; }
M add_ref(Obj *o) { return o ? (u32)++o->refs : 0; }
M release(Obj *o) { if (o && o->refs) o->refs--; return 0; }
static Obj *make(u32 id) {
    if (nobj >= 40) return &objs[39];
    Obj *o = &objs[nobj]; o->vt = tables[nobj++]; o->refs = 1; o->id = id;
    for (int i = 0; i < 32; i++) o->vt[i] = (void *)noop;
    o->vt[1] = (void *)add_ref; o->vt[2] = (void *)release;
    return o;
}
#define SLOT(o, n, f) ((o)->vt[n] = (void *)(f))

static Obj *inputDev, *display, *config, *backbuffer, *stream, *abuf, *pfile, *sfile;
static u32 displayInfo[4] = { 0, SCR_W, SCR_H, 0 };
u32 bb_framebuffer;

/* the game's idle call: its window comes up and is active from the start */
M idle_pump(void) {
    const u32 sys = R32(R32(G(0x5A668)));
    if (!sys || !R8(sys + 0x18)) return 0;
    if (!R32(sys + 0x2C) || !R32(sys + 0x3C))
        for (u32 o = 0; o < 4; o++) { R32(sys + 0x2C + o * 4) = K_JUMP; R32(sys + 0x3C + o * 4) = K_FORM; }
    if (!R8(sys + 0x19)) { if (R32(sys + 0x20)) CALL(G(0x5B630), sys, 0, 0, 0); R8(sys + 0x19) = 1; }
    if (R8(sys + 0x1A)) { R8(sys + 0x1A) = 0; R8(sys + 0x1B) = 0; }     /* N-Gage Arena is gone */
    return 0;
}
M dev_status(u32 o, u32 i, u32 *out) { (void)o; if (!i && out) *out = 1; return i ? ~0u : 0; }
M dev_create(u32 o, u32 i, Obj **out) { (void)o; if (!i && out) *out = inputDev; return i ? ~0u : 0; }
M keypad_get(u32 o, u32 k, u32 *a, u32 *b) { (void)o; (void)k; if (a) *a = 0; if (b) *b = 0; return 0; }
M keypad_map(u32 o, u32 k) { (void)o; return k == 0x1000 ? 9 : k == 0x2000 ? 10 : 0; }
M display_create(u32 o, u32 i, Obj **out) { (void)o; if (!i && out) *out = display; return i ? ~0u : 0; }
M config_get(u32 o, u32 i, Obj **out) { (void)o; if (!i && out) *out = config; return i ? ~0u : 0; }
M size_out(u32 *out) { if (out) { out[0] = SCR_W; out[1] = SCR_H; } return 0; }
M format(void) { return 0x10010; }              /* RGB565 */
M window_create(u32 o, u32 a, Obj **out) { (void)o; (void)a; if (out) *out = backbuffer; return 0; }
M window_size(u32 o, u32 *w, u32 *h) { (void)o; if (w) *w = SCR_W; if (h) *h = SCR_H; return 0; }
M bb_create(u32 a, u32 b, u32 c, u32 d, u32 e, Obj **out) { (void)a; (void)b; (void)c; (void)d; (void)e; if (out) *out = backbuffer; return 0; }
M bb_info(void) { return (u32)displayInfo; }
M bb_pixels(void) {
    if (!bb_framebuffer) bb_framebuffer = (u32)bb_i_malloc(SCR_W * SCR_H * 2);
    return bb_framebuffer;
}
M service_done(u32 o, u32 r) { (void)o; if (r) R32(r + 8) = 1; return 0; }
static u32 achObserver;
M ach_observer(u32 o, u32 obs) { (void)o; achObserver = obs; return 0; }
M ach_report(u32 o, u32 id) { (void)o; if (achObserver) CALL(R32(R32(achObserver)), achObserver, id, 0, 0); return 0; }
M phone_bind(u32 o, void *p) { (void)o; if (p) memset(p, 0, 32); return 0; }

/* ---------------------------------------------------------------- files */
static void leaf_of(const void *path, char *out, int cap) {
    const u8 *p = path; const int step = (p[0] && !p[1]) ? 2 : 1;
    int n = 0;
    for (; *p; p += step) {
        if (*p == '/' || *p == '\\' || *p == ':') { n = 0; continue; }
        if (n + 1 < cap) out[n++] = (char)*p;
    }
    out[n] = 0;
}
static u8 *slurp(const char *file, u32 *size) {
    FILE *f = fopen(file, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
    u8 *b = n >= 0 ? malloc(n + 1) : 0;
    if (b && fread(b, 1, n, f) != (size_t)n) { free(b); b = 0; }
    fclose(f);
    *size = (u32)n;
    return b;
}
/* all game files are in one bounce.pak (tools/pack.py), sorted by name */
typedef struct { char name[48]; u32 off, size; } Entry;
static FILE *pak; static Entry *dir; static u32 ndir;
static int pak_open(const char *file) {
    u32 h[2];
    if (!(pak = fopen(file, "rb"))) { bb_log("cannot open %s", file); return 0; }
    if (fread(h, 1, 8, pak) != 8 || h[0] != 0x4B504242 || h[1] > 4096 || !(dir = malloc(h[1] * sizeof *dir)) ||
        fread(dir, sizeof *dir, h[1], pak) != h[1]) { bb_log("%s is damaged", file); return 0; }
    ndir = h[1];
    return 1;
}
static const Entry *find(const char *name) {
    u32 lo = 0, hi = ndir;
    while (lo < hi) {
        const u32 m = (lo + hi) / 2; const int c = strcmp(name, dir[m].name);
        if (!c) return &dir[m];
        if (c < 0) hi = m; else lo = m + 1;
    }
    return 0;
}
static const Entry *lastEntry; static u8 *fileData; static u32 fileSize, filePos;
static int asset(const void *path) {
    char leaf[64];
    leaf_of(path, leaf, sizeof leaf - 4);
    const Entry *e = find(leaf);
    if (!e) {                               /* pictures were converted to .ntx */
        char *dot = strrchr(leaf, '.');
        if (!dot || !strcmp(dot, ".tga")) { strcpy(dot ? dot : leaf + strlen(leaf), ".ntx"); e = find(leaf); }
    }
    if (!e) { bb_log("no file %s", leaf); return 0; }
    if (e == lastEntry) return 1;           /* size() then open() */
    free(fileData); lastEntry = 0;
    fileData = malloc(e->size + 1);
    if (!fileData || fseek(pak, (long)e->off, SEEK_SET) || fread(fileData, 1, e->size, pak) != e->size) {
        bb_log("cannot read %s", leaf); free(fileData); fileData = 0; return 0;
    }
    fileSize = e->size; lastEntry = e;
#ifdef BB_TRACE
    bb_log("file %s %u", leaf, (unsigned)fileSize);
#endif
    return 1;
}
M fs_size(u32 o, const void *path, u32 *out) { (void)o; if (!asset(path)) return ~0u; if (out) *out = fileSize; return 0; }
static const u16 rootDir[] = { 'E', ':', '\\', 0 };
M fs_root(void) { return (u32)rootDir; }
M fs_licence(u32 o, u32 a, u32 *out) { (void)o; (void)a; if (out) *out = 2; return 0; }
M fs_open(u32 o, const void *path, Obj **out) {
    (void)o;
    if (!asset(path)) return ~0u;
    filePos = 0; pfile->pos = 0; pfile->size = fileSize; pfile->x = 0;
    if (out) *out = pfile;
    return 0;
}
M file_seek(u32 o, u32 p) { (void)o; filePos = p > fileSize ? fileSize : p; return 0; }
M file_read(u32 o, void *d, u32 n) {
    (void)o;
    if (n > fileSize - filePos) n = fileSize - filePos;
    if (d && n) memcpy(d, fileData + filePos, n);
    filePos += n;
    return n;
}
M file_read_stream(u32 o, void *d, u32 *n) { if (!n) return ~0u; *n = file_read(o, d, *n); return 0; }
M file_size(void) { return fileSize; }

static FILE *saveOut; static char saveName[300]; static u8 *saveIn; static u32 saveSize, savePos;
static void save_path(const void *name, char *out, int cap) {
    char leaf[64]; leaf_of(name, leaf, sizeof leaf);
    snprintf(out, cap, "%s/%s.sav", saveDir, leaf[0] ? leaf : "default");
}
static void save_close(void) {
    if (saveOut) {
        char tmp[310]; snprintf(tmp, sizeof tmp, "%s.tmp", saveName);
        int ok = !ferror(saveOut);
        if (fclose(saveOut)) ok = 0;
        saveOut = 0;
        if (ok) { remove(saveName); ok = !rename(tmp, saveName); } else remove(tmp);
        bb_log("save %s %s", saveName, ok ? "written" : "FAILED");
    }
    free(saveIn); saveIn = 0;
}
M save_create(u32 o, const void *name, u32 a, Obj **out) {
    (void)o; (void)a; save_close();
    char tmp[310]; save_path(name, saveName, sizeof saveName);
    snprintf(tmp, sizeof tmp, "%s.tmp", saveName);
    if (!(saveOut = fopen(tmp, "wb"))) { bb_log("cannot write %s", tmp); return 1; }
    if (out) *out = sfile;
    return 0;
}
/* a stop between removing the old save and renaming the new one leaves only .tmp */
static u8 *save_slurp(const void *name, u32 *size) {
    char p[300], tmp[310]; save_path(name, p, sizeof p);
    u8 *b = slurp(p, size);
    if (b) return b;
    snprintf(tmp, sizeof tmp, "%s.tmp", p);
    return slurp(tmp, size);
}
M save_open(u32 o, const void *name, u32 a, Obj **out) {
    (void)o; (void)a; save_close();
    if (!(saveIn = save_slurp(name, &saveSize))) return 1;
    savePos = 0;
    if (out) *out = sfile;
    return 0;
}
M save_delete(u32 o, const void *name) { (void)o; char p[300]; save_path(name, p, sizeof p); remove(p); return 0; }
M save_size(u32 o, const void *name, u32 *out) {
    (void)o; u32 n = 0; u8 *b = save_slurp(name, &n);
    if (out) *out = b ? n : 0;
    if (!b) return 1;
    free(b); return 0;
}
M save_read(u32 o, void *d, u32 *n) {
    (void)o;
    if (!saveIn || !d || !n) return 1;
    u32 k = *n; if (k > saveSize - savePos) k = saveSize - savePos;
    memcpy(d, saveIn + savePos, k); savePos += k; *n = k;
    return 0;
}
M save_write(u32 o, const void *s, u32 n) { (void)o; return !(saveOut && fwrite(s, 1, n, saveOut) == n); }
M save_end(void) { save_close(); return 0; }

/* ---------------------------------------------------------------- audio */
static u32 audioCb; static int audioOpen, audioPlay; static u32 pcmBytes; static s16 pcm[0x800];
M audio_create(u32 o, u32 a, Obj **out, u32 cb) { (void)o; (void)a; if (out) *out = stream; if (cb) audioCb = cb; return 0; }
M audio_info(u32 *o) { if (o) { o[0] = 8000; o[1] = 8000; o[2] = 1; o[3] = 1; o[4] = 2; } return 0; }
M audio_open(void) { audioOpen = 1; return 0; }
M audio_close(void) { audioOpen = 0; audioPlay = 0; return 0; }
M audio_play(void) { audioPlay = 1; return 0; }
M audio_pause(void) { audioPlay = 0; return 0; }
M audio_lock(u32 o, u32 *p, u32 *n) { (void)o; if (p) *p = (u32)pcm; if (n) *n = 0x300; return 0; }
M audio_unlock(u32 o, u32 n) { (void)o; pcmBytes = n; return 0; }
void audio_pump(void) {
    if (!audioCb) return;
    const u32 cb = R32(R32(audioCb));
    if (audioOpen == 1) { audioOpen = 2; CALL(cb, audioCb, abuf, 0, 0); }
    if (!audioPlay) return;
    for (int i = 0; i < 6 && host_audio_queued() < 900; i++) {     /* ~112 ms ahead */
        pcmBytes = 0;
        CALL(cb, audioCb, abuf, 4, 0);
        if (!pcmBytes || pcmBytes > sizeof pcm) break;
        host_audio_write(pcm, (int)(pcmBytes / 2));
    }
}

/* ---------------------------------------------------------------- setup */
u32 bb_i_ngi_create(u32 id, Obj **out) {
    if (!out) return ~0u;
    for (int i = 0; i < nobj; i++) if (objs[i].id == id) { *out = &objs[i]; return 0; }
    bb_log("platform object %x asked for", id);
    *out = make(id);
    return 0;
}
static Obj *fsPlugin;
/* the renderer is the only library left: the real one, linked in */
u32 bb_i_dlopen(const char *name) { return !strncmp(name, "NRenderer", 9) ? 4 : 8; }
/* where the game asks the N-Gage client for its files */
u32 hook_open_files(Obj **out) { *out = fsPlugin; return 0; }
M lib_ok(void) { return 0x20; }
u32 bb_i_dlsym(u32 lib, const char *name) {
    if (name && !strcmp(name, "1")) return lib == 4 ? N(0x7658) : (u32)lib_ok;
    return (u32)lib_ok;
}
void platform_init(void) {
    Obj *o;
    (void)noopTable;
    o = make(0x101); SLOT(o, 5, idle_pump);
    make(0x501);
    o = make(0x601); SLOT(o, 5, one); SLOT(o, 6, dev_status); SLOT(o, 7, dev_create);
    make(0x602);
    o = make(0x603); SLOT(o, 6, keypad_get); SLOT(o, 9, keypad_map);
    o = make(0xa01); SLOT(o, 7, display_create);
    o = make(0x701); SLOT(o, 7, bb_create);
    o = make(0x1000601); SLOT(o, 11, service_done);
    o = make(0x1000501); SLOT(o, 5, ach_observer); SLOT(o, 6, ach_report);
    make(0x1000631);
    o = make(0x305); SLOT(o, 5, phone_bind);
    o = make(0x1000401); SLOT(o, 0, add_ref); SLOT(o, 1, release); SLOT(o, 5, save_create); SLOT(o, 6, save_open);
    SLOT(o, 7, save_delete); SLOT(o, 8, save_size);
    o = make(0x801); SLOT(o, 12, audio_create);
    fsPlugin = o = make(0x1000301); SLOT(o, 6, fs_root); SLOT(o, 17, fs_size); SLOT(o, 19, fs_licence); SLOT(o, 20, fs_open);
    inputDev = make(~0u);
    display = o = make(~0u); SLOT(o, 6, one); SLOT(o, 7, config_get); SLOT(o, 8, window_create); SLOT(o, 9, window_size);
    config = o = make(~0u); SLOT(o, 5, size_out); SLOT(o, 6, format);
    backbuffer = o = make(~0u); SLOT(o, 5, size_out); SLOT(o, 6, format); SLOT(o, 8, bb_pixels); SLOT(o, 24, bb_info);
    stream = o = make(~0u); SLOT(o, 6, audio_info); SLOT(o, 13, audio_open); SLOT(o, 14, audio_close);
    SLOT(o, 15, audio_play); SLOT(o, 16, audio_pause);
    abuf = o = make(~0u); SLOT(o, 17, audio_lock); SLOT(o, 19, audio_unlock);
    pfile = o = make(~0u); SLOT(o, 1, noop); SLOT(o, 6, file_seek); SLOT(o, 8, file_read_stream); SLOT(o, 14, file_read);
    SLOT(o, 19, file_size);
    sfile = o = make(~0u); SLOT(o, 0, add_ref); SLOT(o, 1, save_end); SLOT(o, 2, noop); SLOT(o, 8, save_read);
    SLOT(o, 11, save_write); SLOT(o, 20, save_end);
}
int bb_init(const char *pakFile, const char *save) {
    /* VFP RunFast: tiny numbers become 0 instead of trapping to the kernel */
    { u32 r; __asm__ volatile("fmrx %0, fpscr\n orr %0, %0, #0x03000000\n fmxr fpscr, %0" : "=r"(r)); }
    if (!pak_open(pakFile)) return 0;
    snprintf(saveDir, sizeof saveDir, "%s", save);
    platform_init();
    u8 *st = malloc(STACK);
    if (!st) return 0;
    u32 *sp = (u32 *)(((u32)st + STACK) & ~15u) - 2 - 9 - 16;
    memset(sp, 0, (9 + 16) * 4);
    sp[16 + 8] = (u32)game_main;                /* lr of the first switch */
    gameSp = sp;
    return 1;
}
