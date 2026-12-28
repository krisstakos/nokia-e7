/*
 * Headless profiling host for GoldenEye 007 on the E7 (e7/prof/run.sh).
 *
 * Stands in for the Qt frontend (e7/qt/main.cpp) and the two Symbian-only
 * files (e7_mem.cpp, e7_diag.cpp): fixed-address memory by mmap, the host
 * memory map from /proc/self/maps, counting GL functions instead of a GPU, an
 * audio sink that only counts. Plays a scripted run (Start through the menus
 * into Dam, then walk, turn and fire) on the main thread's frame loop exactly
 * as the frontend does (videoPumpEvents + portRenderWorkerPoll), and writes
 * one CSV line per presented frame.
 *
 * Under qemu-arm -cpu arm1136 with the counting plugin (sources/c1/prof/e7insn.c)
 * the plugin snapshots the counters of the thread that runs a marker. Markers
 * (addresses given by run.sh):
 *   e7prof_mark_render_begin / _end      host thread, around each poll
 *   e7prof_mark_present                  host thread, a frame was presented
 *   e7prof_mark_stage                    host thread, first frame in the level
 *   dynGetMasterDisplayList              game thread, once per game frame
 *   audioSetNextBuffer                   audio thread, once per audio block
 *   osSpTaskStartGo                      scheduler thread, once per RSP task
 *   __scHandleRetrace                    scheduler thread, once per VI retrace
 * The VI tick is the port's wall-clock one, so in qemu time: a game frame
 * sees about as many retraces as on the phone (qemu with the plugin runs at
 * a similar speed), but runs are not repeatable. GEPROF_DETERM=1 uses
 * GE_DETERM=1 (port/src/libultra.c) instead. Not a cost profile: the
 * scheduler gets a new retrace each time it asks for a message, hundreds per
 * game frame while it waits for the render, each polling input and waking the
 * game thread, and the game's timestep follows that clock (analyze.py flags
 * such runs). Not repeatable here either (D117; D573).
 *
 *   geprof <stage frames> <frames.csv>     (cwd: ROM + *-ilp32 sidecars)
 */
#include <sys/syscall.h>
#include <GLES2/gl2.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <time.h>
#include <unistd.h>
#include <SDL.h>

#include "e7_frontend.h"
#include "e7_mem.h"

extern "C" {
void sysLogPrintf(int level, const char *fmt, ...);
extern int current_menu;   /* src/game (MENU enum, int-sized) */
extern int g_StageNum;     /* src/boss.c */
int SDL_SendKeyboardKey(Uint8 state, SDL_Scancode scancode);
}
#include "e7_pad.h"
#define MENU_MODE_SELECT 6  /* src/bondconstants.h MENU */
#define MENU_RUN_STAGE 11
#define LEVELID_TITLE 90

/* ---- markers: distinct bodies so identical-code folding can't merge them -- */
static volatile unsigned mark_hits[8];
extern "C" {
__attribute__((noinline, noipa)) void e7prof_mark_render_begin(void) { mark_hits[0] = mark_hits[0] + 1; }
__attribute__((noinline, noipa)) void e7prof_mark_render_end(void)   { mark_hits[1] = mark_hits[1] + 1; }
__attribute__((noinline, noipa)) void e7prof_mark_present(void)      { mark_hits[2] = mark_hits[2] + 1; }
__attribute__((noinline, noipa)) void e7prof_mark_stage(void)        { mark_hits[3] = mark_hits[3] + 1; }
__attribute__((noinline, noipa)) void e7prof_mark_done(void)         { mark_hits[4] = mark_hits[4] + 1; }
}

/* ---- counting GL ------------------------------------------------------------
 * Every GLES2 entry point not defined here is a generated weak no-op
 * (gl_stubs.c) that bumps gl_calls. fast3d reaches all of them through glad,
 * whose loader is e7/e7_glproc.c's name -> address table. */
extern "C" {
unsigned long gl_calls;
static unsigned long draws, tris, vbo_bytes, tex_uploads, tex_upload_bytes, programs, tex_binds,
    fb_binds, clears, uniforms;
static GLuint next_name = 1;

static int bytes_per_pixel(GLenum format, GLenum type) {
    if (type == GL_UNSIGNED_SHORT_5_6_5 || type == GL_UNSIGNED_SHORT_4_4_4_4 ||
        type == GL_UNSIGNED_SHORT_5_5_5_1)
        return 2;
    switch (format) {
    case GL_RGBA: return 4;
    case GL_RGB: return 3;
    case GL_LUMINANCE_ALPHA: return 2;
    default: return 1;
    }
}

void glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    gl_calls++; draws++;
    if (mode == GL_TRIANGLES) tris += count / 3;
}
void glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *ix) {
    gl_calls++; draws++;
    if (mode == GL_TRIANGLES) tris += count / 3;
}
void glBufferData(GLenum t, GLsizeiptr size, const void *p, GLenum u) {
    gl_calls++; vbo_bytes += size;
}
void glBufferSubData(GLenum t, GLintptr off, GLsizeiptr size, const void *p) {
    gl_calls++; vbo_bytes += size;
}
void glTexImage2D(GLenum t, GLint lv, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum format, GLenum type, const void *p) {
    gl_calls++;
   
    if (p) {
        const size_t n = (size_t)w * h * bytes_per_pixel(format, type);
        tex_uploads++; tex_upload_bytes += n;
    }
}
void glTexSubImage2D(GLenum t, GLint lv, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, const void *p) {
    const size_t n = (size_t)w * h * bytes_per_pixel(format, type);
    gl_calls++; tex_uploads++; tex_upload_bytes += n;
   
   
}
void glUseProgram(GLuint p) { gl_calls++; programs++; }
void glBindTexture(GLenum t, GLuint x) { gl_calls++; tex_binds++; }
void glBindFramebuffer(GLenum t, GLuint x) { gl_calls++; fb_binds++; }
void glClear(GLbitfield m) { gl_calls++; clears++; }
void glUniform1i(GLint l, GLint a) { gl_calls++; uniforms++; }
void glUniform1f(GLint l, GLfloat a) { gl_calls++; uniforms++; }
void glUniform2f(GLint l, GLfloat a, GLfloat b) {
    gl_calls++; uniforms++;
}
void glUniform3f(GLint l, GLfloat a, GLfloat b, GLfloat c) {
    gl_calls++; uniforms++;
}
void glUniform4f(GLint l, GLfloat a, GLfloat b, GLfloat c, GLfloat d) {
    gl_calls++; uniforms++;
}
void glUniform4fv(GLint l, GLsizei n, const GLfloat *v) {
    gl_calls++; uniforms++;
}
void glUniformMatrix4fv(GLint l, GLsizei n, GLboolean t, const GLfloat *v) {
    gl_calls++; uniforms++;
}

/* object names and the queries the renderer checks */
static void gen(GLsizei n, GLuint *out) { gl_calls++; for (GLsizei i = 0; i < n; i++) out[i] = next_name++; }
void glGenBuffers(GLsizei n, GLuint *b) { gen(n, b); }
void glGenTextures(GLsizei n, GLuint *t) { gen(n, t); }
void glGenFramebuffers(GLsizei n, GLuint *f) { gen(n, f); }
void glGenRenderbuffers(GLsizei n, GLuint *r) { gen(n, r); }
GLuint glCreateShader(GLenum) { gl_calls++; return next_name++; }
GLuint glCreateProgram(void) { gl_calls++; return next_name++; }
GLint glGetAttribLocation(GLuint, const GLchar *) { static GLint n; gl_calls++; return n++ & 7; }
/* the uniforms the E7's lean shaders do not have, as on the phone */
GLint glGetUniformLocation(GLuint, const GLchar *s) {
    static GLint n; gl_calls++;
    return !strcmp(s, "frame_count") || !strcmp(s, "noise_scale") || !strncmp(s, "three_point", 11) || !strncmp(s, "uTexSize", 8) ? -1 : n++;
}
void glGetShaderiv(GLuint, GLenum pname, GLint *p) {
    gl_calls++; *p = (pname == GL_COMPILE_STATUS) ? GL_TRUE : 0;
}
void glGetProgramiv(GLuint, GLenum pname, GLint *p) {
    gl_calls++; *p = (pname == GL_LINK_STATUS) ? GL_TRUE : 0;
}
void glGetShaderInfoLog(GLuint, GLsizei, GLsizei *len, GLchar *log) { if (len) *len = 0; if (log) *log = 0; }
void glGetProgramInfoLog(GLuint, GLsizei, GLsizei *len, GLchar *log) { if (len) *len = 0; if (log) *log = 0; }
GLenum glCheckFramebufferStatus(GLenum) { gl_calls++; return GL_FRAMEBUFFER_COMPLETE; }
GLenum glGetError(void) { return GL_NO_ERROR; }
const GLubyte *glGetString(GLenum name) {
    gl_calls++;
    switch (name) {
    case GL_VERSION: return (const GLubyte *)"OpenGL ES 2.0 (E7 profile stub)";
    case GL_SHADING_LANGUAGE_VERSION: return (const GLubyte *)"OpenGL ES GLSL ES 1.00";
    case GL_EXTENSIONS: return (const GLubyte *)"";
    case GL_RENDERER: return (const GLubyte *)"E7PROF";
    default: return (const GLubyte *)"E7PROF";
    }
}
void glGetIntegerv(GLenum pname, GLint *p) {
    gl_calls++;
    switch (pname) {
    case GL_MAX_TEXTURE_SIZE: *p = 2048; break;
    case GL_MAX_TEXTURE_IMAGE_UNITS: *p = 8; break;
    case GL_MAX_VERTEX_ATTRIBS: *p = 8; break;
    case GL_VIEWPORT: case GL_SCISSOR_BOX: p[0] = p[1] = 0; p[2] = 640; p[3] = 360; break;
    default: *p = 0;
    }
}
void glGetFloatv(GLenum, GLfloat *p) { gl_calls++; p[0] = p[1] = p[2] = p[3] = 0; }
void glGetBooleanv(GLenum, GLboolean *p) { gl_calls++; p[0] = p[1] = p[2] = p[3] = GL_TRUE; }
GLboolean glIsEnabled(GLenum) { gl_calls++; return GL_FALSE; }
void glReadPixels(GLint, GLint, GLsizei w, GLsizei h, GLenum f, GLenum t, void *p) {
    gl_calls++; if (p) memset(p, 0, (size_t)w * h * bytes_per_pixel(f, t));
}
/* e7_glproc.c falls back to it for names outside GLES 2.0 core */
void (*eglGetProcAddress(const char *))(void) { return 0; }
}

/* ---- e7_mem.h: the Linux stand-in for the RChunk window -------------------- */
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
namespace {
const uintptr_t kWinBase = 0x20000000, kWinSize = 0x20000000;   /* arena + cart */
struct Range { uintptr_t lo, hi; };
Range s_host[256];
int s_nhost;
uintptr_t s_heapLo;
void addHost(uintptr_t lo, uintptr_t hi) {
    if (hi <= lo) return;
    if (lo < kWinBase + kWinSize && hi > kWinBase) return;   /* the game's own window */
    for (int i = 0; i < s_nhost; i++)
        if (s_host[i].lo == lo) { if (hi > s_host[i].hi) s_host[i].hi = hi; return; }
    if (s_nhost < 256) { s_host[s_nhost].lo = lo; s_host[s_nhost].hi = hi; s_nhost++; }
}
}
extern "C" void *e7MemCommitAt(uintptr_t addr, size_t len) {
    const uintptr_t lo = addr & ~(uintptr_t)0xfff, hi = (addr + len + 0xfff) & ~(uintptr_t)0xfff;
    void *p = mmap((void *)lo, hi - lo, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (p != (void *)lo) {
        sysLogPrintf(0, "e7mem(prof): mmap %08x+%x failed", (unsigned)lo, (unsigned)(hi - lo));
        return 0;
    }
    return (void *)addr;
}
extern "C" void e7MemWindow(uintptr_t *base, size_t *size) { *base = kWinBase; *size = kWinSize; }
/* As on the phone: the process's mappings, and the heap's whole reservation
 * (glibc's brk heap only, see main: the phone's EPOCHEAPSIZE max is 96 MB). */
extern "C" void e7MemScanHost(void) {
    FILE *f = fopen("/proc/self/maps", "r");
    if (f) {
        char line[512];
        while (fgets(line, sizeof line, f)) {
            unsigned long lo, hi;
            if (sscanf(line, "%lx-%lx", &lo, &hi) == 2) addHost(lo, hi);
        }
        fclose(f);
    }
    if (s_heapLo) addHost(s_heapLo, s_heapLo + 0x6000000);
}
extern "C" int e7MemIsHost(uintptr_t a) {
    const int n = s_nhost;
    for (int i = 0; i < n; i++)
        if (a >= s_host[i].lo && a < s_host[i].hi) return 1;
    return 0;
}

/* ---- e7_diag.h -------------------------------------------------------------- */
extern "C" unsigned long e7ThreadId(void) { return (unsigned long)syscall(SYS_gettid); }
extern "C" void e7fe_perf_line(const char *) {}   /* e7/qt/main.cpp */
extern "C" int e7RunFast = 0;
extern "C" void e7FpRunFast(void) {}
extern "C" void e7CpuRegister(const char *) {}
extern "C" void e7CpuReport(char *b, int) { b[0] = 0; }
extern "C" void e7SamplerStart(void) {}
extern "C" { volatile int e7TestMode = -1; }
extern "C" unsigned e7ThreadCpuUs(void) { return 0; }
extern "C" int e7TestNext(void) { return -1; }
extern "C" int e7Testing(void) { return 0; }
extern "C" void e7SystemCpuReport(char *b, int) { b[0] = 0; }
extern "C" void e7ThreadPriority(int) {}   /* e7/e7_diag.cpp: Symbian thread priorities */
extern "C" void e7fe_audio_stats(char *buf, int len) { if (len) buf[0] = 0; }   /* e7/qt/main.cpp */
extern "C" void e7DumpThread(unsigned long tid, const char *name) {
    sysLogPrintf(3, "thread %lu %s: (no register dump in the profile build)", tid, name);
}

/* ---- e7_frontend.h -------------------------------------------------------- */
static unsigned long presents;
static unsigned long audio_bytes;
static volatile bool done;
static void on_present(void);
extern "C" {
void e7fe_render_size(uint32_t *w, uint32_t *h) { *w = 640; *h = 360; }
void e7fe_swap_buffers(void) { presents++; e7prof_mark_present(); on_present(); }
void e7fe_touch_draw(const E7TouchSprite *, int, const char *) {}
// common/e7vibra lives in the Qt frontend; the headless profile has no motor
void e7vibra_config(int, int) {}
void e7vibra_motor(int) {}
double e7fe_now_ms(void) {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}
int e7fe_running(void) { return done ? 0 : 1; }
/* the audio sink drains instantly: audio.c's regulator then asks for its
 * nominal block every audio frame, the steady state on the phone */
int e7fe_audio_open(int, int channels) { return channels == 2; }
void e7fe_audio_close(void) {}
void e7fe_audio_write(const void *, int len) { audio_bytes += (unsigned long)len; }
int e7fe_audio_queued_bytes(void) { return 0; }
}

/* ---- a crash: where (symbolize with run.sh's syms.txt) -------------------------- */
static void on_fault(int sig, siginfo_t *si, void *ctx) {
    const mcontext_t &m = ((ucontext_t *)ctx)->uc_mcontext;
    char buf[256];
    const int n = snprintf(buf, sizeof buf,
        "FAULT sig %d addr %08lx pc %08lx lr %08lx sp %08lx r0 %08lx r1 %08lx r2 %08lx r3 %08lx\n",
        sig, (unsigned long)si->si_addr, (unsigned long)m.arm_pc, (unsigned long)m.arm_lr,
        (unsigned long)m.arm_sp, (unsigned long)m.arm_r0, (unsigned long)m.arm_r1,
        (unsigned long)m.arm_r2, (unsigned long)m.arm_r3);
    if (n > 0) write(2, buf, (size_t)n);
    _exit(128 + sig);
}

/* ---- the scripted run ------------------------------------------------------- */
static void key(SDL_Scancode sc, bool down) { SDL_SendKeyboardKey(down ? SDL_PRESSED : SDL_RELEASED, sc); }

/* Per presented frame, on the thread that presents it (the main thread, or
 * the scheduler thread in a GEPROF_DETERM run, where fast3d runs inline as in
 * the PC's GE_DETERM mode): so the script and the CSV follow game frames, not
 * host timing. */
static FILE *s_csv;
static long s_want, s_frame, s_stageFrames, s_sinceKey;
static bool s_inStage, s_mp, s_mpDown;
static void on_present(void) {
    if (done) return;
    s_frame++;
    const bool stage = current_menu == MENU_RUN_STAGE && g_StageNum != LEVELID_TITLE;
    if (stage && !s_inStage) {
        s_inStage = true;
        e7prof_mark_stage();
        fprintf(stderr, "in the level (stage %d) at frame %ld\n", g_StageNum, s_frame);
    }
    /* menus: tap Start every 40 frames (GEPROF_MP: Down once at the mode
       select first, so Start picks Multiplayer, then starts the match with
       the default options: 2 players, Temple); level: walk forward, turn
       right for 20 of every 120 frames, fire for 2 of every 60 (player 1:
       with one pad attached, the keyboard is P1 and the idle pad P2) */
    if (!s_inStage) {
        s_sinceKey++;
        static SDL_Scancode k;   // chosen at the press: the menu may change before the release
        if (s_sinceKey == 40) {
            k = (s_mp && current_menu == MENU_MODE_SELECT && !s_mpDown) ? SDL_SCANCODE_DOWN : SDL_SCANCODE_RETURN;
            key(k, true);
            fprintf(stderr, "frame %ld: %s in menu %d\n", s_frame, k == SDL_SCANCODE_DOWN ? "Down" : "Start", current_menu);
        }
        if (s_sinceKey == 43) {
            key(k, false);
            if (k == SDL_SCANCODE_DOWN) s_mpDown = true;
            s_sinceKey = 0;
        }
    } else {
        s_stageFrames++;
        if (s_stageFrames == 1) key(SDL_SCANCODE_W, true);
        key(SDL_SCANCODE_RIGHT, s_stageFrames % 120 < 20);
        key(SDL_SCANCODE_SPACE, s_stageFrames % 60 < 2);
    }
    fprintf(s_csv, "%ld,%d,%d,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu\n", s_frame,
            s_inStage ? 1 : 0, current_menu, draws, tris, vbo_bytes, tex_uploads, tex_upload_bytes, programs,
            tex_binds, fb_binds, clears, uniforms, gl_calls, audio_bytes);
    draws = tris = vbo_bytes = tex_uploads = tex_upload_bytes = programs = tex_binds = fb_binds =
        clears = uniforms = gl_calls = audio_bytes = 0;
    if (s_frame % 200 == 0) fprintf(stderr, "frame %ld menu %d stage %d\n", s_frame, current_menu, g_StageNum);
    if ((s_inStage && s_stageFrames >= s_want) || s_frame >= 20000) {
        fflush(s_csv);
        done = true;
    }
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: geprof <stage frames> <frames.csv>\n");
        return 2;
    }
    s_want = atol(argv[1]);
    s_csv = fopen(argv[2], "w");
    if (!s_csv) return 2;
    fprintf(s_csv, "frame,stage,menu,draws,tris,vbo_bytes,tex_uploads,tex_upload_bytes,programs,"
                   "tex_binds,fb_binds,clears,uniforms,gl_calls,audio_bytes\n");

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_fault;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, 0);
    sigaction(SIGBUS, &sa, 0);
    sigaction(SIGILL, &sa, 0);

    /* one brk heap, like the phone's single heap chunk (e7MemIsHost) */
    mallopt(M_MMAP_MAX, 0);
    s_heapLo = (uintptr_t)sbrk(0);
    /* GEPROF_DETERM=1: the repeatable GE_DETERM clock (see the header) */
    if (getenv("GEPROF_DETERM")) setenv("GE_DETERM", "1", 1);
    /* GEPROF_PADS=n: n idle pads (e7/e7_pad.h), as the Bluetooth driver would
       attach them; GEPROF_MP=1: a 2-player match instead of Dam (needs a pad) */
    for (int i = getenv("GEPROF_PADS") ? atoi(getenv("GEPROF_PADS")) : 0; i > 0; i--)
        e7_pad_attach("Test pad", 0, 0);
    s_mp = getenv("GEPROF_MP") != NULL;

    static char arg0[] = "ge007";
    static char *gargv[] = { arg0, 0 };
    e7MemScanHost();
    if (ge007_main(1, gargv) != 0) {
        fprintf(stderr, "ge007_main failed (see ge007.log)\n");
        return 1;
    }
    e7MemScanHost();

    while (!done) {
        videoPumpEvents();
        e7prof_mark_render_begin();
        const int drew = portRenderWorkerPoll();
        e7prof_mark_render_end();
        if (!drew) usleep(200);
    }
    e7prof_mark_done();
    fclose(s_csv);
    fprintf(stderr, "done: %ld frames, %ld in the level\n", s_frame, s_stageFrames);
    _exit(s_inStage ? 0 : 3);
}
