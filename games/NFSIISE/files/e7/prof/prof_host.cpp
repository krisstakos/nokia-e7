/*
 * Headless profiling host for NFSIISE on the E7 (sources/NFSIISE/e7/prof/run.sh).
 *
 * Stands in for the Qt frontend (e7/qt/main.cpp): implements e7_host.h without a
 * window, GPU or sound card, plays a scripted run (intro -> menus -> a single race,
 * holding gas and weaving) and writes one CSV line per frame with the GL workload
 * from the counting GL functions below. Runs under qemu-arm -cpu arm1136 with the
 * instruction/cache counting plugin (e7insn.c, sum=1), which snapshots the counters
 * of all threads each time e7prof_mark_frame runs.
 *
 * Virtual clock: under qemu the game runs ~50x slower than real time, so every
 * time source the game, the wrapper and sdl_e7.c use (SDL_GetTicks, SDL_Delay,
 * SDL_AddTimer, SDL_WaitEventTimeout) runs on a clock that advances by FRAME_MS at
 * each swap (and slowly with real time, so loading screens that never swap still
 * get on). A run with FRAME_MS = 33.3 is the phone at 30 fps: two 60 Hz game ticks
 * per frame; 16.7 is 60 fps, one tick. Two runs separate the cost per frame
 * (rendering) from the cost per tick (simulation).
 *
 *   nfs2prof <race frames> <frames.csv> <frame ms>     (cwd: the game data folder)
 */
#include <GLES2/gl2.h>
#include <SDL2/SDL.h>
#include <math.h>
extern "C" volatile unsigned e7_joy_axis_reads;
extern "C" void *e7prof_mem(int which, unsigned *size);
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "e7_host.h"

extern "C" int32_t wideScreen;     // src/Wrapper.c
extern "C" const volatile int32_t *e7prof_game_ticks(void);   // run.sh appends it to the translation
extern "C" unsigned e7host_profile_ticks(void) { return 0; }

/* ---- markers: distinct bodies so -fipa-icf can't fold them ---------------- */
static volatile unsigned mark_hits[4];
extern "C" {
__attribute__((noinline, noipa)) void e7prof_mark_frame(void) { mark_hits[0] = mark_hits[0] + 1; }
__attribute__((noinline, noipa)) void e7prof_hot_on(void) { mark_hits[1] = mark_hits[1] + 1; }
__attribute__((noinline, noipa)) void e7prof_hot_off(void) { mark_hits[2] = mark_hits[2] + 1; }
}

/* ---- virtual clock ------------------------------------------------------------ */
static pthread_mutex_t vmx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t vcv = PTHREAD_COND_INITIALIZER;
static double vt_base;               /* ms, advanced at each swap */
static double real0;
static double frame_ms = 1000.0 / 30;
/* real ms per virtual ms between swaps: NFS_DRIFT, default 300 (deterministic, but loading
   screens take ~40 min under qemu); 4 gets to the race in ~2 min with more ticks per frame */
static double DRIFT = 300;
static volatile unsigned long ev_seq, tick_seq;

static double real_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec * 1e-6;
}
static double vnow(void) { return vt_base + (real_ms() - real0) / DRIFT; }

/* blocks until the virtual clock reaches t or *seq changes (checked every 50 real ms:
   the wake-ups are cheap and few against a frame's ~2 real seconds under qemu) */
static void wait_until(double t, volatile unsigned long *seq) {
    const unsigned long s0 = seq ? *seq : 0;
    pthread_mutex_lock(&vmx);
    while (vnow() < t && !(seq && *seq != s0)) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 50 * 1000000L;
        if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
        pthread_cond_timedwait(&vcv, &vmx, &ts);
    }
    pthread_mutex_unlock(&vmx);
}
static void kick(volatile unsigned long *seq) {
    pthread_mutex_lock(&vmx);
    if (seq) (*seq)++;
    pthread_cond_broadcast(&vcv);
    pthread_mutex_unlock(&vmx);
}

/* outside the race the game's loops spin on the clock (menus, movies: GetTicks + input polls
   until the next frame is due); under qemu that spin would last for ever, so there each call
   moves the clock 50 us on. The race waits in nfs_idle (blocks below) and isn't touched. */
static volatile int racing_now;
extern "C" {
Uint32 __wrap_SDL_GetTicks(void) {
    if (!racing_now) {
        pthread_mutex_lock(&vmx);
        vt_base += 0.05;
        pthread_mutex_unlock(&vmx);
    }
    return (Uint32)vnow();
}
void __wrap_SDL_Delay(Uint32 ms) { wait_until(vnow() + ms, NULL); }

int __wrap_SDL_WaitEventTimeout(SDL_Event *e, int ms) {
    if (SDL_PollEvent(e)) return 1;
    wait_until(vnow() + ms, &ev_seq);
    return SDL_PollEvent(e);
}

struct Timer { SDL_TimerCallback cb; void *param; Uint32 interval; volatile int alive; };
static void *timer_thread(void *a) {
    Timer *t = (Timer *)a;
    double next = vnow() + t->interval;
    while (t->alive) {
        wait_until(next, NULL);
        if (!t->alive) break;
        const Uint32 r = t->cb(t->interval, t->param);
        if (!r) break;
        next += r;
        if (next < vnow() - 1000) next = vnow();
        kick(&tick_seq);
        /* a burst after a swap: let the threads the callback woke run, as they would
           between the phone's 1 ms timer interrupts */
        sched_yield();
    }
    return NULL;
}
static Timer *timers[64];
static int ntimers;
SDL_TimerID __wrap_SDL_AddTimer(Uint32 interval, SDL_TimerCallback cb, void *param) {
    Timer *t = new Timer{ cb, param, interval, 1 };
    pthread_t th;
    pthread_create(&th, NULL, timer_thread, t);
    pthread_detach(th);
    if (ntimers < 64) timers[ntimers++] = t;
    return ntimers;
}
SDL_bool __wrap_SDL_RemoveTimer(SDL_TimerID id) {
    if (id >= 1 && id <= ntimers && timers[id - 1]) { timers[id - 1]->alive = 0; timers[id - 1] = NULL; }
    return SDL_TRUE;
}
/* the race loop's wait for the next 60 Hz tick: block until the timer fired again
   (the phone yields here; the wait itself is not work) */
void __wrap_nfs_idle(void) { wait_until(vnow() + 1000, &tick_seq); }
}

/* ---- counting GL ------------------------------------------------------------
 * Every GLES2 entry point the renderer looks up is a generated weak no-op
 * (gl_stubs.c); these count the draw work. The game program draws client-side
 * arrays with aPosition = x, y, z in Glide's 640x480 space, mapped to the
 * framebuffer object (its size: the depth renderbuffer); the display program
 * draws the framebuffer to the 640x360 window as one 4-vertex strip. */
extern "C" {
unsigned long gl_calls;
/* GL calls by function over the measured race frames (printed at the end) */
static const char *gl_hist_name[256];
static unsigned long gl_hist_count[256];
static int gl_hist_n;
extern "C" void gl_count(const char *f) {
    gl_calls++;
    for (int i = 0; i < gl_hist_n; i++)
        if (gl_hist_name[i] == f) { gl_hist_count[i]++; return; }
    if (gl_hist_n < 256) { gl_hist_name[gl_hist_n] = f; gl_hist_count[gl_hist_n++] = 1; }
}
static uint32_t vertexHash = 2166136261u;
static bool checkVertices;
static unsigned long draws, tris, verts, tex_uploads, tex_upload_bytes, tex_binds, programs, uniforms;
static double frags, tex_samples;
static GLuint next_name = 1, cur_prog;
static int fb_w = 480, fb_h = 360;
static const void *attr_ptr[16];
static int attr_size[16], attr_stride[16], attr_width[16];
static int prog_tex[4096];
static int shader_tex[4096];
static GLuint shader_type[4096];
static const int WIN_W = 640, WIN_H = 360;

static double tri_area(const float *a, const float *b, const float *c) {
    const double ar = ((double)b[0] - a[0]) * ((double)c[1] - a[1]) - ((double)c[0] - a[0]) * ((double)b[1] - a[1]);
    return ar < 0 ? -ar / 2 : ar / 2;
}
void glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    gl_count(__func__); draws++; verts += count;
    if (checkVertices && (mode == GL_TRIANGLES || mode == GL_LINES)) {
        for (int attr = 0; attr < 4; ++attr) {
            for (GLsizei vertex = first; vertex < first + count; ++vertex) {
                const unsigned char *value = static_cast<const unsigned char *>(attr_ptr[attr]) + vertex * attr_stride[attr];
                for (int byte = 0; byte < attr_width[attr]; ++byte)
                    vertexHash = (vertexHash ^ value[byte]) * 16777619u;
            }
        }
    }
    const float *p = (const float *)attr_ptr[0];
    const int tex = prog_tex[cur_prog & 4095];
    if (mode == GL_TRIANGLES) {
        tris += count / 3;
        if (p && attr_size[0] == 3) {
            const double k = (double)fb_w / 640 * fb_h / 480;
            double a = 0;
            const int st = attr_stride[0] / 4;   /* floats */
            for (GLsizei i = first; i + 2 < first + count; i += 3)
                a += tri_area(p + i * st, p + (i + 1) * st, p + (i + 2) * st);
            frags += a * k;
            tex_samples += a * k * tex;
        }
    } else if (mode == GL_TRIANGLE_STRIP && count == 4) {
        frags += WIN_W * WIN_H;          /* framebuffer -> window */
        tex_samples += WIN_W * WIN_H;
    } else if (mode == GL_LINES) {
        frags += count / 2 * 4.0;        /* short, 2 px wide */
    }
}
void glVertexAttribPointer(GLuint i, GLint size, GLenum type, GLboolean, GLsizei stride, const void *ptr) {
    gl_count(__func__);
    if (i < 16) { attr_ptr[i] = ptr; attr_size[i] = size; attr_width[i] = size * (type == GL_UNSIGNED_BYTE ? 1 : 4); attr_stride[i] = stride ? stride : attr_width[i]; }
}
GLint glGetAttribLocation(GLuint, const GLchar *name) {
    gl_count(__func__);
    static const char *const order[] = { "aPosition", "aTexCoord", "aColor", "aFog", "aTexRect" };
    for (int i = 0; i < 5; i++) if (!strcmp(name, order[i])) return i;
    return 15;
}
void glRenderbufferStorage(GLenum, GLenum, GLsizei w, GLsizei h) { gl_count(__func__); fb_w = w; fb_h = h; }
static int bpp(GLenum format, GLenum type) {
    if (type == GL_UNSIGNED_SHORT_5_6_5 || type == GL_UNSIGNED_SHORT_4_4_4_4 || type == GL_UNSIGNED_SHORT_5_5_5_1) return 2;
    return format == GL_RGBA ? 4 : format == GL_RGB ? 3 : format == GL_LUMINANCE_ALPHA ? 2 : 1;
}
void glTexImage2D(GLenum, GLint, GLint, GLsizei w, GLsizei h, GLint, GLenum f, GLenum t, const void *p) {
    gl_count(__func__);
    if (p) { tex_uploads++; tex_upload_bytes += (unsigned long)w * h * bpp(f, t); }
}
void glTexSubImage2D(GLenum, GLint, GLint, GLint, GLsizei w, GLsizei h, GLenum f, GLenum t, const void *) {
    gl_count(__func__); tex_uploads++; tex_upload_bytes += (unsigned long)w * h * bpp(f, t);
}
void glUseProgram(GLuint p) { gl_count(__func__); programs++; cur_prog = p; }
void glBindTexture(GLenum, GLuint) { gl_count(__func__); tex_binds++; }
void glUniform1i(GLint, GLint) { gl_count(__func__); uniforms++; }
void glUniform1f(GLint, GLfloat) { gl_count(__func__); uniforms++; }
void glUniform3f(GLint, GLfloat, GLfloat, GLfloat) { gl_count(__func__); uniforms++; }
void glUniform4f(GLint, GLfloat, GLfloat, GLfloat, GLfloat) { gl_count(__func__); uniforms++; }
void glUniformMatrix4fv(GLint, GLsizei, GLboolean, const GLfloat *) { gl_count(__func__); uniforms++; }

static void gen(GLsizei n, GLuint *out) { gl_count(__func__); for (GLsizei i = 0; i < n; i++) out[i] = next_name++; }
void glGenBuffers(GLsizei n, GLuint *b) { gen(n, b); }
void glGenTextures(GLsizei n, GLuint *t) { gen(n, t); }
void glGenFramebuffers(GLsizei n, GLuint *f) { gen(n, f); }
void glGenRenderbuffers(GLsizei n, GLuint *r) { gen(n, r); }
GLuint glCreateShader(GLenum type) { gl_count(__func__); shader_type[next_name & 4095] = type; return next_name++; }
GLuint glCreateProgram(void) { gl_count(__func__); return next_name++; }
void glShaderSource(GLuint sh, GLsizei count, const GLchar *const *str, const GLint *len) {
    gl_count(__func__);
    int tex = 0;
    for (GLsizei k = 0; k < count; k++) {
        const char *p = str[k];
        const size_t n = (len && len[k] >= 0) ? (size_t)len[k] : strlen(p);
        for (size_t i = 0; i + 9 <= n; i++) if (!strncmp(p + i, "texture2D", 9)) tex++;
    }
    shader_tex[sh & 4095] = tex;
}
void glAttachShader(GLuint prog, GLuint sh) {
    gl_count(__func__);
    if (shader_type[sh & 4095] == GL_FRAGMENT_SHADER) prog_tex[prog & 4095] += shader_tex[sh & 4095];
}
GLint glGetUniformLocation(GLuint, const GLchar *) { static GLint n; gl_count(__func__); return n++; }
void glGetShaderiv(GLuint, GLenum pname, GLint *p) { gl_count(__func__); *p = pname == GL_COMPILE_STATUS ? GL_TRUE : 0; }
void glGetProgramiv(GLuint, GLenum pname, GLint *p) { gl_count(__func__); *p = pname == GL_LINK_STATUS ? GL_TRUE : 0; }
void glGetShaderInfoLog(GLuint, GLsizei, GLsizei *len, GLchar *log) { if (len) *len = 0; if (log) *log = 0; }
void glGetProgramInfoLog(GLuint, GLsizei, GLsizei *len, GLchar *log) { if (len) *len = 0; if (log) *log = 0; }
GLenum glCheckFramebufferStatus(GLenum) { gl_count(__func__); return GL_FRAMEBUFFER_COMPLETE; }
GLenum glGetError(void) { return GL_NO_ERROR; }
const GLubyte *glGetString(GLenum name) {
    gl_count(__func__);
    switch (name) {
    case GL_VERSION: return (const GLubyte *)"OpenGL ES 2.0 (E7 profile stub)";
    case GL_SHADING_LANGUAGE_VERSION: return (const GLubyte *)"OpenGL ES GLSL ES 1.00";
    case GL_EXTENSIONS: return (const GLubyte *)"";
    default: return (const GLubyte *)"E7PROF";
    }
}
/* sdl_e7.c wraps glGetIntegerv for viewport/scissor; the rest lands here */
void glGetIntegerv(GLenum pname, GLint *p) {
    gl_count(__func__);
    switch (pname) {
    case GL_MAX_TEXTURE_SIZE: *p = 2048; break;
    case GL_MAX_TEXTURE_IMAGE_UNITS: *p = 8; break;
    case GL_MAX_VERTEX_ATTRIBS: *p = 8; break;
    default: *p = 0;
    }
}
GLboolean glIsEnabled(GLenum) { gl_count(__func__); return GL_FALSE; }
}

/* ---- e7_host.h ----------------------------------------------------------------- */
static long frame, race_frames, nrace;
static FILE *csv;
static int racing_run, racing;

struct Key { int sym, sc; };
static const Key K_RET = { SDLK_RETURN, SDL_SCANCODE_RETURN }, K_DOWN = { SDLK_DOWN, SDL_SCANCODE_DOWN },
                 K_UP = { SDLK_UP, SDL_SCANCODE_UP }, K_LEFT = { SDLK_LEFT, SDL_SCANCODE_LEFT },
                 K_RIGHT = { SDLK_RIGHT, SDL_SCANCODE_RIGHT };
static void key(Key k, int down) {
    if (getenv("NFS_DEBUG")) fprintf(stderr, "key %d %s at %.2f s menu=%d\n", k.sym, down ? "down" : "up", vnow() / 1000, e7_menu_active());
    e7_key(k.sym, k.sc, down);
    kick(&ev_seq);
}

/* key presses as (virtual second, key) (NFS_KEYS), then taps on RACE in the main menu */
struct Press { double t; Key k; };
static Press presses[64];
static int npress, pdone;
static const double TAP_FROM = 20;          /* virtual s: the main menu is up by then */
static void script(void) {
    static bool escapeHeld;
    static long escapeFrame = -1;
    /* NFS_PAUSE_DUMP=dir: pause at race frame 95, resume at 170; dump the game's globals while
       racing, paused and racing again (to find its pause flag) */
    if (getenv("NFS_PAUSE_DUMP") && !racing && frame == 200) {
        for (int w = 0; w < 2; ++w) {
            unsigned n; void *m = e7prof_mem(w, &n);
            char path[256]; snprintf(path, sizeof path, "%s/%smenu.bin", getenv("NFS_PAUSE_DUMP"), w ? "data" : "bss");
            FILE *f = fopen(path, "wb"); if (f) { fwrite(m, 1, n, f); fclose(f); }
            fprintf(stderr, "dumped %s\n", path);
        }
    }
    if (getenv("NFS_PAUSE_DUMP") && racing) {
        static long last = -1;
        if (race_frames != last) {
            last = race_frames;
            const Key escape = { SDLK_ESCAPE, SDL_SCANCODE_ESCAPE };
            /* NFS_PAUSE_KEYS="95:E,110:D,125:R,...": keys at race frames (E Escape, D Down,
               U Up, R Return), each held 2 frames; NFS_PAUSE_AT="70,85,...": dump frames */
            static long kf[32], at[32]; static Key kk[32]; static char kc[32]; static int nk = -1, na;
            if (nk < 0) {
                nk = 0;
                const char *ks = getenv("NFS_PAUSE_KEYS") ? getenv("NFS_PAUSE_KEYS") : "95:E,170:E";
                for (const char *q = ks; *q && nk < 32;) {
                    char *e; kf[nk] = strtol(q, &e, 10); if (*e != ':') break;
                    const char c = e[1];
                    kc[nk] = c; /* g: gas up only, G: gas down only */
                    kk[nk++] = c == 'g' || c == 'G' ? K_UP : c == 'D' ? K_DOWN : c == 'U' ? K_UP : c == 'R' ? K_RET : escape;
                    q = e + 2; if (*q == ',') q++;
                }
                const char *as = getenv("NFS_PAUSE_AT") ? getenv("NFS_PAUSE_AT") : "70,85,130,150,230,250";
                for (const char *q = as; *q && na < 32;) { char *e; at[na++] = strtol(q, &e, 10); q = *e == ',' ? e + 1 : e; if (e == q && *e != ',') break; }
            }
            for (int i = 0; i < nk; ++i) {
                if (race_frames == kf[i]) key(kk[i], kc[i] != 'g');
                if (race_frames == kf[i] + 2 && kc[i] != 'g' && kc[i] != 'G') key(kk[i], 0);
            }
            static const long *atEnd = 0; (void)atEnd;
            for (int i = 0; i < na; ++i)
                if (race_frames == at[i])
                    for (int w = 0; w < 2; ++w) {
                        unsigned n; void *m = e7prof_mem(w, &n);
                        char path[256]; snprintf(path, sizeof path, "%s/%s%ld.bin", getenv("NFS_PAUSE_DUMP"), w ? "data" : "bss", at[i]);
                        FILE *f = fopen(path, "wb"); if (f) { fwrite(m, 1, n, f); fclose(f); }
                        fprintf(stderr, "dumped %s (%u bytes)\n", path, n);
                    }
        }
    }
    if (getenv("NFS_AB_PAUSE") && racing) {
        const Key escape = { SDLK_ESCAPE, SDL_SCANCODE_ESCAPE };
        if (race_frames == 95 && escapeFrame < 0) {
            key(escape, 1);
            escapeHeld = true;
            escapeFrame = race_frames;
        } else if (escapeHeld && race_frames != escapeFrame) {
            key(escape, 0);
            escapeHeld = false;
        }
    }
    const double t = vnow() / 1000.0;
    /* NFS_JOY=1: the tilt joystick is plugged in from the start, as on the phone; in a race it
       swings left and right (NFS_JOY=2: hard left/right steps) */
    if (getenv("NFS_JOY")) {
        const int hard = atoi(getenv("NFS_JOY")) == 2;
        const double w = sin(t * 2.3);
        const int steer = !racing ? 0 : hard ? (w > 0.3 ? 32767 : w < -0.3 ? -32767 : 0) : (int)(w * 0.7 * 32767);
        e7_joy_set(1, steer, 0);
    }
    static int held = -1;           /* index of the press whose key is down */
    static double held_t;
    if (!racing) {
        if (held >= 0 && t - held_t >= 0.25) { key(presses[held].k, 0); held = -1; }
        if (held < 0 && pdone < npress && t >= presses[pdone].t) {
            held = pdone++;
            held_t = t;
            key(presses[held].k, 1);
        }
        if (pdone < npress || t < TAP_FROM) return;
        /* the phone's way into a race: tap RACE (178,248 of 640x360) in the main menu, held
           0.4 s (the item lights up first). The title screen also polls the mouse, so taps
           alternate with Return, which leaves the title (and skips movies). */
        static double step_t;
        static int step, tapping;
        if (tapping && t - step_t >= 0.4) {
            e7_finger(1, 178 / 640.f, 248 / 360.f, 0, 0, 2);
            kick(&ev_seq);
            tapping = 0;
        }
        if (held < 0 && !tapping && t - step_t >= 4) {
            step_t = t;
            switch (step++ % 2) {
            case 0:
                fprintf(stderr, "tap RACE at %.1f s (menu %d)\n", t, e7_menu_active());
                e7_finger(1, 178 / 640.f, 248 / 360.f, 0, 0, 0);
                kick(&ev_seq);
                tapping = 1;
                break;
            case 1: if (npress < 64) presses[npress++] = { t, K_RET }; break;
            }
        }
        return;
    }
    if (held >= 0) { key(presses[held].k, 0); held = -1; }
    /* race: gas held; weave left 0.7 s / straight / right 0.7 s / straight (4 s) */
    static int gas, steer;
    if (!gas) { key(K_UP, 1); gas = 1; }
    const double ph = fmod(t, 4.0);
    const int want = ph < 0.7 ? 1 : (ph >= 2.0 && ph < 2.7) ? 2 : 0;
    if (want != steer) {
        if (steer) key(steer == 1 ? K_LEFT : K_RIGHT, 0);
        if (want) key(want == 1 ? K_LEFT : K_RIGHT, 1);
        steer = want;
    }
}

static const volatile int32_t *game_ticks;   /* the game's 60 Hz tick counter, when known */

extern "C" {
void e7host_get_size(int *w, int *h) { *w = WIN_W; *h = WIN_H; }
int e7host_gl_make_current(void) { return 1; }
void e7host_gl_done_current(void) { }
void e7host_message(const char *title, const char *text, int kind) {
    fprintf(stderr, "message (%d): %s: %s\n", kind, title, text);
    if (kind == 2) _exit(3);
}
int e7host_audio_open(int) { return 1; }
void e7host_audio_close(void) { }
void e7host_quit(void) { fprintf(stderr, "game quit\n"); _exit(0); }
void e7vibra_pulse(int, int) { }

void e7host_gl_swap(void) {
    /* the Qt frontend drains the sound ring at each frame */
    static char drain[32768];
    e7_audio_pull(drain, sizeof drain);

    /* a race frame has thousands of vertices; menus and movies a few hundred */
    racing_run = verts > 6000 ? racing_run + 1 : 0;
    if (racing_run >= 30) racing = racing_now = 1;
    static int32_t last_ticks;
    const int32_t ticks = game_ticks ? *game_ticks : 0;
    fflush(csv);
    fprintf(csv, "%ld,%.1f,%d,%ld,%d,%lu,%lu,%lu,%.0f,%.0f,%lu,%lu,%lu,%lu,%lu,%lu,%d,%d\n", frame, vnow(), racing,
            racing ? race_frames : -1, ticks - last_ticks, draws, tris, verts, frags, tex_samples, tex_uploads,
            tex_upload_bytes, tex_binds, programs, uniforms, gl_calls, fb_w, fb_h);
    last_ticks = ticks;
    draws = tris = verts = tex_uploads = tex_upload_bytes = tex_binds = programs = uniforms = gl_calls = 0;
    frags = tex_samples = 0;

    /* the hot profile: race frames after the countdown */
    if (racing) {
        if (checkVertices) fprintf(stderr, "vertex hash %ld %08x\n", race_frames, vertexHash);
        vertexHash = 2166136261u;
        race_frames++;
        if (race_frames == 150) { e7prof_hot_on(); memset(gl_hist_count, 0, sizeof gl_hist_count); }
        if (race_frames >= nrace + 150) {
            e7prof_hot_off();
            fclose(csv);
            fprintf(stderr, "done: %ld frames, %ld in the race\n", frame, race_frames);
            for (int i = 0; i < gl_hist_n; i++)
                if (gl_hist_count[i])
                    fprintf(stderr, "glcalls/frame %8.1f %s\n", gl_hist_count[i] / (double)(race_frames - 150), gl_hist_name[i]);
            _exit(0);   /* the plugin writes its files at exit; skip the game's teardown */
        }
    }
    frame++;
    static const long stop_at = getenv("NFS_STOP_AT") ? atol(getenv("NFS_STOP_AT")) : 0;
    if (stop_at && frame >= stop_at) { fclose(csv); fprintf(stderr, "stop at frame %ld\n", frame); _exit(0); }
    if (frame % 300 == 0) { fprintf(stderr, "frame %ld t=%.1f s racing=%d axis_reads=%u\n", frame, vnow() / 1000, racing, e7_joy_axis_reads); }

    script();
    pthread_mutex_lock(&vmx);
    vt_base += frame_ms;
    pthread_cond_broadcast(&vcv);
    pthread_mutex_unlock(&vmx);
    e7prof_mark_frame();
}
}

int main(int argc, char **argv) {
    e7_set_fast_render_height(0);
    checkVertices = getenv("NFS_AB_CHECK_VERTICES");

    nrace = argc > 1 ? atol(argv[1]) : 600;
    csv = fopen(argc > 2 ? argv[2] : "frames.csv", "w");
    if (!csv) { perror("frames.csv"); return 1; }
    if (argc > 3) frame_ms = atof(argv[3]);
    if (getenv("NFS_DRIFT")) DRIFT = atof(getenv("NFS_DRIFT"));
    real0 = real_ms();
    /* the game's tick counter (dword_5637F0), exported by run.sh's snippet appended to the translation */
    game_ticks = e7prof_game_ticks();
    wideScreen = getenv("NFS_WIDE") ? atoi(getenv("NFS_WIDE")) : 1;   /* the phone's default */
    fprintf(csv, "frame,vt,racing,race_frame,ticks,draws,tris,verts,frags,tex_samples,tex_uploads,"
                 "tex_upload_bytes,tex_binds,programs,uniforms,gl_calls,fb_w,fb_h\n");
    /* NFS_KEYS="10:R,14:R,19:D,...": key presses at virtual seconds (R Return, D Down, U Up,
       E Escape); default: past the intro and the title, then RACE in the main menu */
    const char *ks = getenv("NFS_KEYS");
    if (!ks || !*ks) ks = "12:R";
    for (const char *p = ks; *p && npress < 60;) {
        char *e;
        const double t = strtod(p, &e);
        if (*e != ':') break;
        const char c = e[1];
        const Key k = c == 'D' ? K_DOWN : c == 'U' ? K_UP : c == 'E' ? Key{ SDLK_ESCAPE, SDL_SCANCODE_ESCAPE } : K_RET;
        presses[npress++] = { t, k };
        p = e + 2;
        if (*p == ',') p++;
    }
    return e7_game_main(".");
}
