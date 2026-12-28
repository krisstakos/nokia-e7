/*
 * Headless profiling host for Ship of Harkinian on the E7 (E7PROF build).
 * PaperBoat's (sources/PaperBoat/e7/prof/prof_host.cpp) with the game hooks
 * swapped: stands in for the Qt frontend (e7/qt/main.cpp) without a window,
 * GPU or sound card, and writes one CSV line per presented frame with the GL
 * workload from the counting GL functions. Runs under qemu-arm -cpu arm1136
 * with the instruction/cache counting plugin (PaperBoat's e7insn_mt.c).
 *
 *   swprof <frames> <frames.csv> [demo|play]   (SHIP_HOME = folder with oot.o2r + soh.o2r)
 *
 * demo: no input: logos, title, then the title's attract demo (cutscenes in
 *       Hyrule Field, Kakariko, Death Mountain, ... rendered by Play)
 * play: Start on the title, A through file select into file 1, then walk
 *
 * SWPROF_FPS=20|30|60: the frame-rate setting (default 20, the game's own)
 */
#include <GLES2/gl2.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "e7_frontend.h"

extern "C" int soh_main(int argc, char* argv[]);
extern "C" int e7prof_state(void);   // e7/e7_prof_state.c: 0 menus, 1 title demo, 2 save file
extern "C" int e7prof_scene(void);
extern "C" int e7prof_room(void);
extern "C" unsigned long e7gpu_stat[8];   // interpreter.cpp (E7PROF): GPU-offload study

/* ---- markers: distinct bodies so -fipa-icf can't fold them ---------------- */
static volatile unsigned mark_hits[12];
extern "C" {
__attribute__((noinline, noipa)) void e7prof_mark_frame(void)       { mark_hits[0] = mark_hits[0] + 1; }
__attribute__((noinline, noipa)) void e7prof_mark_gui_begin(void)   { mark_hits[1] = mark_hits[1] + 1; }
__attribute__((noinline, noipa)) void e7prof_mark_run_begin(void)   { mark_hits[2] = mark_hits[2] + 1; }
__attribute__((noinline, noipa)) void e7prof_mark_run_end(void)     { mark_hits[3] = mark_hits[3] + 1; }
__attribute__((noinline, noipa)) void e7prof_mark_gui_end(void)     { mark_hits[4] = mark_hits[4] + 1; }
__attribute__((noinline, noipa)) void e7prof_mark_audio_begin(void) { mark_hits[5] = mark_hits[5] + 1; }
__attribute__((noinline, noipa)) void e7prof_mark_audio_end(void)   { mark_hits[6] = mark_hits[6] + 1; }
/* the main thread: Play_Update, then Play_Draw (src/code/z_play.c) */
__attribute__((noinline, noipa)) void e7prof_mark_game_begin(void)  { mark_hits[8] = mark_hits[8] + 1; }
__attribute__((noinline, noipa)) void e7prof_mark_game_end(void)    { mark_hits[9] = mark_hits[9] + 1; }
__attribute__((noinline, noipa)) void e7prof_mark_dl_begin(void)    { mark_hits[10] = mark_hits[10] + 1; }
__attribute__((noinline, noipa)) void e7prof_mark_dl_end(void)      { mark_hits[11] = mark_hits[11] + 1; }
/* the per-block "hot" profile counts only between these: Play frames */
__attribute__((noinline, noipa)) void e7prof_hot_on(void)  { mark_hits[7] = mark_hits[7] + 1; }
__attribute__((noinline, noipa)) void e7prof_hot_off(void) { mark_hits[7] = mark_hits[7] + 2; }
}

/* ---- counting GL -------------------------------------------------------------
 * The calls that matter for the GPU/driver side get their own counter; every
 * other GLES2 entry point is a generated weak no-op (gl_stubs.c) that bumps
 * gl_calls. */
extern "C" {
unsigned long gl_calls;
static unsigned long draws, tris, vbo_bytes, tex_uploads, tex_upload_bytes, programs, tex_binds, fb_binds,
    fb_copies, uniforms;
static GLuint next_name = 1;

/* ---- GPU workload (PBPROF_GPU=1) ------------------------------------------------
 * Each triangle is clipped against the view volume like the GPU does and its
 * covered pixels in the current viewport are counted (no depth rejection, no
 * scissor): rasterised fragments, the blended ones, and fragments x texture
 * samples / x fragment-shader statements of the bound program. Costs CPU inside
 * qemu, so the CPU numbers of a GPU run are not used. */
static bool gpu_model;
static double frags, blend_frags, tex_samples, shader_ops;
static unsigned long verts;
static int vp_x, vp_y, vp_w = 640, vp_h = 360;
static bool blend_on;
static GLuint cur_prog;
static const void* array_data;  static GLsizeiptr array_size;
static const void* elem_data;   static GLsizeiptr elem_size;
static GLuint bound_array, bound_elem;
struct ShaderInfo { GLenum type; int tex, ops; };
struct ProgInfo { int tex, ops; };
static ShaderInfo shaders[4096];
static ProgInfo progs[4096];

/* area in pixels of the clip-space triangle a,b,c (xyzw) inside the viewport */
static double clipped_area(const float* a, const float* b, const float* c) {
    float poly[2][12][4];
    int n = 3, cur = 0;
    for (int k = 0; k < 4; k++) { poly[0][0][k] = a[k]; poly[0][1][k] = b[k]; poly[0][2][k] = c[k]; }
    // planes: w+x, w-x, w+y, w-y, w+z (near), w-z (far)
    for (int pl = 0; pl < 6 && n >= 3; pl++) {
        float (*in)[4] = poly[cur], (*out)[4] = poly[cur ^ 1];
        auto dist = [pl](const float* v) {
            switch (pl) {
                case 0: return v[3] + v[0]; case 1: return v[3] - v[0];
                case 2: return v[3] + v[1]; case 3: return v[3] - v[1];
                case 4: return v[3] + v[2]; default: return v[3] - v[2];
            }
        };
        int m = 0;
        for (int i = 0; i < n && m < 11; i++) {
            const float* p = in[i]; const float* q = in[(i + 1) % n];
            float dp = dist(p), dq = dist(q);
            if (dp >= 0) { for (int k = 0; k < 4; k++) out[m][k] = p[k]; m++; }
            if ((dp >= 0) != (dq >= 0) && m < 11) {
                float t = dp / (dp - dq);
                for (int k = 0; k < 4; k++) out[m][k] = p[k] + t * (q[k] - p[k]);
                m++;
            }
        }
        n = m; cur ^= 1;
    }
    if (n < 3) return 0;
    double area = 0, px[12], py[12];
    for (int i = 0; i < n; i++) {
        float w = poly[cur][i][3] > 1e-6f ? poly[cur][i][3] : 1e-6f;
        px[i] = (poly[cur][i][0] / w * 0.5 + 0.5) * vp_w;
        py[i] = (poly[cur][i][1] / w * 0.5 + 0.5) * vp_h;
    }
    for (int i = 0; i < n; i++) { int j = (i + 1) % n; area += px[i] * py[j] - px[j] * py[i]; }
    return area < 0 ? -area / 2 : area / 2;
}
static void add_frags(double px) {
    frags += px;
    if (blend_on) blend_frags += px;
    const ProgInfo& pi = progs[cur_prog & 4095];
    tex_samples += px * pi.tex;
    shader_ops += px * pi.ops;
}
static void model_arrays(GLint first, GLsizei count) {
    verts += count;
    if (!array_data || count < 3 || array_size % (count * 4)) return;
    const int stride = (int)(array_size / 4 / count);   // floats per vertex; position = xyzw first
    if (stride < 4) return;
    const float* v = (const float*)array_data + (size_t)first * stride;
    for (GLsizei i = 0; i + 2 < count; i += 3)
        add_frags(clipped_area(v + i * stride, v + (i + 1) * stride, v + (i + 2) * stride));
}
/* ImGui: ImDrawVert {float pos[2], uv[2]; u32 col} in window pixels, u16 indices */
static void model_elements(GLsizei count, GLenum type, const void* offset) {
    verts += count;
    if (!array_data || !elem_data || type != GL_UNSIGNED_SHORT) return;
    const unsigned short* idx = (const unsigned short*)((const char*)elem_data + (uintptr_t)offset);
    const float* vb = (const float*)array_data;
    const size_t nv = array_size / 20;
    for (GLsizei i = 0; i + 2 < count; i += 3) {
        if (idx[i] >= nv || idx[i + 1] >= nv || idx[i + 2] >= nv) continue;
        const float* a = vb + idx[i] * 5; const float* b = vb + idx[i + 1] * 5; const float* c = vb + idx[i + 2] * 5;
        double ar = ((double)b[0] - a[0]) * ((double)c[1] - a[1]) - ((double)c[0] - a[0]) * ((double)b[1] - a[1]);
        add_frags(ar < 0 ? -ar / 2 : ar / 2);
    }
}
static void note_shader_source(GLuint sh, GLsizei count, const GLchar* const* str, const GLint* len) {
    ShaderInfo& si = shaders[sh & 4095];
    si.tex = si.ops = 0;
    for (GLsizei k = 0; k < count; k++) {
        const char* p = str[k];
        const size_t n = (len && len[k] >= 0) ? (size_t)len[k] : strlen(p);
        for (size_t i = 0; i < n; i++) {
            if (p[i] == ';') si.ops++;
            if (i + 9 < n && !strncmp(p + i, "texture2D", 9)) si.tex++;
        }
    }
}

static int bytes_per_pixel(GLenum format, GLenum type) {
    if (type == GL_UNSIGNED_SHORT_5_6_5 || type == GL_UNSIGNED_SHORT_4_4_4_4 || type == GL_UNSIGNED_SHORT_5_5_5_1)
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
    if (gpu_model && mode == GL_TRIANGLES) model_arrays(first, count);
    // the backend's framebuffer blits: a full-viewport quad from client memory
    if (gpu_model && mode == GL_TRIANGLE_STRIP && count == 4) { verts += 4; add_frags((double)vp_w * vp_h); }
}
void glDrawElements(GLenum mode, GLsizei count, GLenum type, const void* offset) {
    gl_calls++; draws++;
    if (mode == GL_TRIANGLES) tris += count / 3;
    if (gpu_model && mode == GL_TRIANGLES) model_elements(count, type, offset);
}
void glBufferData(GLenum target, GLsizeiptr size, const void* data, GLenum) {
    gl_calls++; vbo_bytes += size;
    if (target == GL_ARRAY_BUFFER) { array_data = data; array_size = size; }
    else if (target == GL_ELEMENT_ARRAY_BUFFER) { elem_data = data; elem_size = size; }
}
void glBindBuffer(GLenum target, GLuint b) {
    gl_calls++;
    if (target == GL_ARRAY_BUFFER && b != bound_array) { bound_array = b; array_data = nullptr; }
    if (target == GL_ELEMENT_ARRAY_BUFFER && b != bound_elem) { bound_elem = b; elem_data = nullptr; }
}
void glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { gl_calls++; vp_x = x; vp_y = y; vp_w = w; vp_h = h; }
void glEnable(GLenum cap) { gl_calls++; if (cap == GL_BLEND) blend_on = true; }
void glDisable(GLenum cap) { gl_calls++; if (cap == GL_BLEND) blend_on = false; }
void glShaderSource(GLuint sh, GLsizei count, const GLchar* const* str, const GLint* len) {
    gl_calls++; note_shader_source(sh, count, str, len);
}
void glAttachShader(GLuint prog, GLuint sh) {
    gl_calls++;
    const ShaderInfo& si = shaders[sh & 4095];
    if (si.type == GL_FRAGMENT_SHADER) { progs[prog & 4095].tex += si.tex; progs[prog & 4095].ops += si.ops; }
}
void glBufferSubData(GLenum, GLintptr, GLsizeiptr size, const void*) { gl_calls++; vbo_bytes += size; }
void glTexImage2D(GLenum, GLint, GLint, GLsizei w, GLsizei h, GLint, GLenum format, GLenum type, const void* p) {
    gl_calls++;
    if (p) { tex_uploads++; tex_upload_bytes += (unsigned long)w * h * bytes_per_pixel(format, type); }
}
void glTexSubImage2D(GLenum, GLint, GLint, GLint, GLsizei w, GLsizei h, GLenum format, GLenum type, const void*) {
    gl_calls++; tex_uploads++; tex_upload_bytes += (unsigned long)w * h * bytes_per_pixel(format, type);
}
void glCopyTexImage2D(GLenum, GLint, GLenum, GLint, GLint, GLsizei, GLsizei, GLint) { gl_calls++; fb_copies++; }
void glCopyTexSubImage2D(GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei) { gl_calls++; fb_copies++; }
void glUseProgram(GLuint p) { gl_calls++; programs++; cur_prog = p; }
void glBindTexture(GLenum, GLuint) { gl_calls++; tex_binds++; }
void glBindFramebuffer(GLenum, GLuint) { gl_calls++; fb_binds++; }
void glUniform1i(GLint, GLint) { gl_calls++; uniforms++; }
void glUniform1f(GLint, GLfloat) { gl_calls++; uniforms++; }
void glUniform2f(GLint, GLfloat, GLfloat) { gl_calls++; uniforms++; }
void glUniform4f(GLint, GLfloat, GLfloat, GLfloat, GLfloat) { gl_calls++; uniforms++; }

/* object names and queries the renderer checks */
static void gen(GLsizei n, GLuint* out) { gl_calls++; for (GLsizei i = 0; i < n; i++) out[i] = next_name++; }
void glGenBuffers(GLsizei n, GLuint* b) { gen(n, b); }
void glGenTextures(GLsizei n, GLuint* t) { gen(n, t); }
void glGenFramebuffers(GLsizei n, GLuint* f) { gen(n, f); }
void glGenRenderbuffers(GLsizei n, GLuint* r) { gen(n, r); }
GLuint glCreateShader(GLenum type) { gl_calls++; shaders[next_name & 4095].type = type; return next_name++; }
GLuint glCreateProgram(void) { gl_calls++; return next_name++; }
GLint glGetAttribLocation(GLuint, const GLchar*) { static GLint n; gl_calls++; return n++ & 15; }
GLint glGetUniformLocation(GLuint, const GLchar*) { static GLint n; gl_calls++; return n++; }
void glGetShaderiv(GLuint, GLenum pname, GLint* p) {
    gl_calls++; *p = (pname == GL_COMPILE_STATUS) ? GL_TRUE : 0;
}
void glGetProgramiv(GLuint, GLenum pname, GLint* p) {
    gl_calls++; *p = (pname == GL_LINK_STATUS) ? GL_TRUE : 0;
}
void glGetShaderInfoLog(GLuint, GLsizei, GLsizei* len, GLchar* log) { if (len) *len = 0; if (log) *log = 0; }
void glGetProgramInfoLog(GLuint, GLsizei, GLsizei* len, GLchar* log) { if (len) *len = 0; if (log) *log = 0; }
GLenum glCheckFramebufferStatus(GLenum) { gl_calls++; return GL_FRAMEBUFFER_COMPLETE; }
GLenum glGetError(void) { return GL_NO_ERROR; }
const GLubyte* glGetString(GLenum name) {
    gl_calls++;
    switch (name) {
        case GL_VERSION: return (const GLubyte*)"OpenGL ES 2.0 (E7 profile stub)";
        case GL_SHADING_LANGUAGE_VERSION: return (const GLubyte*)"OpenGL ES GLSL ES 1.00";
        case GL_EXTENSIONS: return (const GLubyte*)"";
        default: return (const GLubyte*)"E7PROF";
    }
}
void glGetIntegerv(GLenum pname, GLint* p) {
    gl_calls++;
    switch (pname) {
        case GL_MAX_TEXTURE_SIZE: *p = 2048; break;   // SGX530
        case GL_MAX_TEXTURE_IMAGE_UNITS: *p = 8; break;
        case GL_MAX_VERTEX_ATTRIBS: *p = 8; break;
        case GL_VIEWPORT: p[0] = p[1] = 0; p[2] = 640; p[3] = 360; break;
        case GL_SCISSOR_BOX: p[0] = p[1] = 0; p[2] = 640; p[3] = 360; break;
        default: *p = 0;
    }
}
void glGetFloatv(GLenum, GLfloat* p) { gl_calls++; p[0] = p[1] = p[2] = p[3] = 0; }
void glGetBooleanv(GLenum, GLboolean* p) { gl_calls++; *p = 0; }
GLboolean glIsEnabled(GLenum) { gl_calls++; return GL_FALSE; }
void glReadPixels(GLint, GLint, GLsizei w, GLsizei h, GLenum f, GLenum t, void* p) {
    gl_calls++; if (p) memset(p, 0, (size_t)w * h * bytes_per_pixel(f, t));
}
}

/* ---- memcpy/memset callers (link with -Wl,--wrap=memcpy -Wl,--wrap=memset) ---------
 * calls and bytes per call site, counted in Play frames only; dumped to
 * memcpy.csv at exit and mapped to functions by hot.py --callers. */
extern "C" {
void* __real_memcpy(void*, const void*, size_t);
void* __real_memset(void*, int, size_t);
}
static bool count_copies;
struct CopySite { uintptr_t ra; int kind; unsigned long calls, bytes; };
static CopySite sites[8192];
static void note_copy(uintptr_t ra, int kind, size_t n) {
    if (!count_copies) return;
    unsigned h = (unsigned)((ra >> 2) * 2654435761u) & 8191;
    for (int i = 0; i < 8192; i++, h = (h + 1) & 8191) {
        CopySite& c = sites[h];
        if (c.ra == 0) { c.ra = ra; c.kind = kind; }
        if (c.ra == ra && c.kind == kind) { c.calls++; c.bytes += n; return; }
    }
}
static void record_stack(void);
static bool copy_stacks;   // PBPROF_COPYSTACKS=1: who hashes (see _Hash_bytes below)
extern "C" void* __wrap_memcpy(void* d, const void* s, size_t n) {
    note_copy((uintptr_t)__builtin_return_address(0), 0, n);
        return __real_memcpy(d, s, n);
}
/* std::_Hash_bytes (link with -Wl,--wrap=_ZSt11_Hash_bytesPKvjj): one stack per ~4 KB
 * hashed (PBPROF_COPYSTACKS=1), so locks.csv weighs callers by bytes hashed */
extern "C" size_t __real__ZSt11_Hash_bytesPKvjj(const void*, size_t, size_t);
static unsigned long hash_acc;
extern "C" size_t __wrap__ZSt11_Hash_bytesPKvjj(const void* p, size_t n, size_t seed) {
    if (copy_stacks && count_copies) {
        hash_acc += n;
        while (hash_acc >= 4096) { hash_acc -= 4096; record_stack(); }
    }
    return __real__ZSt11_Hash_bytesPKvjj(p, n, seed);
}
/* CVar reads by name (link with --wrap=CVarGetInteger/Float/String): per call site and
 * name, counted in Play frames (PBPROF_COPYSTACKS=1); cvars.csv */
struct CVarSite { uintptr_t ra; const char* name; unsigned long n; };
static CVarSite cvsites[4096];
static void note_cvar(uintptr_t ra, const char* name) {
    if (!copy_stacks || !count_copies) return;
    unsigned h = (unsigned)(((ra >> 2) ^ (uintptr_t)name) * 2654435761u) & 4095;
    for (int i = 0; i < 4096; i++, h = (h + 1) & 4095) {
        CVarSite& c = cvsites[h];
        if (c.ra == 0) { c.ra = ra; c.name = name; }
        if (c.ra == ra && c.name == name) { c.n++; return; }
    }
}
extern "C" int32_t __real_CVarGetInteger(const char*, int32_t);
extern "C" float __real_CVarGetFloat(const char*, float);
extern "C" const char* __real_CVarGetString(const char*, const char*);
extern "C" int32_t __wrap_CVarGetInteger(const char* n, int32_t d) {
    note_cvar((uintptr_t)__builtin_return_address(0), n);
    return __real_CVarGetInteger(n, d);
}
extern "C" float __wrap_CVarGetFloat(const char* n, float d) {
    note_cvar((uintptr_t)__builtin_return_address(0), n);
    return __real_CVarGetFloat(n, d);
}
extern "C" const char* __wrap_CVarGetString(const char* n, const char* d) {
    note_cvar((uintptr_t)__builtin_return_address(0), n);
    return __real_CVarGetString(n, d);
}
static void dump_cvars(void) {
    if (!copy_stacks) return;
    FILE* f = fopen("cvars.csv", "w");
    if (!f) return;
    for (const CVarSite& c : cvsites)
        if (c.ra) fprintf(f, "%lu,%lx,%s\n", c.n, (unsigned long)c.ra, c.name ? c.name : "?");
    fclose(f);
}
extern "C" void* __wrap_memset(void* d, int c, size_t n) {
    note_copy((uintptr_t)__builtin_return_address(0), 1, n);
    return __real_memset(d, c, n);
}
/* ---- who takes mutexes (PBPROF_LOCKS=1, link with -Wl,--wrap=pthread_mutex_lock) --------
 * Symbian's libstdc++ (like this one) uses the mutex lock policy for shared_ptr,
 * so every shared_ptr copy/release is a lock. Counted in Play frames only: the call
 * stack (4 frames above the lock, via the ARM EHABI unwinder) per lock taken;
 * locks.csv, mapped to functions by locks.py. */
#include <pthread.h>
#include <unwind.h>
extern "C" int __real_pthread_mutex_lock(pthread_mutex_t*);
static bool lock_stacks;
static __thread bool in_unwind;
struct LockSite { uintptr_t pc[8]; unsigned long n; };
static LockSite lsites[16384];
struct UnwindState { uintptr_t pc[9]; int n; };
static _Unwind_Reason_Code unwind_cb(struct _Unwind_Context* ctx, void* arg) {
    UnwindState* st = (UnwindState*)arg;
    st->pc[st->n++] = _Unwind_GetIP(ctx);
    return st->n >= 9 ? _URC_END_OF_STACK : _URC_NO_REASON;
}
extern "C" int __wrap_pthread_mutex_lock(pthread_mutex_t* m) {
    if (lock_stacks && count_copies) record_stack();
    return __real_pthread_mutex_lock(m);
}
static void record_stack(void) {
    if (!in_unwind) {
        in_unwind = true;
        UnwindState st = {};
        _Unwind_Backtrace(unwind_cb, &st);
        in_unwind = false;
        // pc[0] is this wrapper; keep the 8 callers above it
        unsigned h = 0;
        for (int i = 1; i < 9; i++) h = h * 31 + (unsigned)(st.pc[i] >> 1);
        h &= 16383;
        for (int k = 0; k < 16384; k++, h = (h + 1) & 16383) {
            LockSite& ls = lsites[h];
            if (ls.n == 0) for (int i = 0; i < 8; i++) ls.pc[i] = st.pc[i + 1];
            if (!memcmp(ls.pc, st.pc + 1, sizeof(ls.pc))) { ls.n++; break; }
        }
    }
}
static void dump_locks(void) {
    if (!lock_stacks && !copy_stacks) return;
    FILE* f = fopen("locks.csv", "w");
    if (!f) return;
    for (const LockSite& ls : lsites)
        if (ls.n) {
            fprintf(f, "%lu", ls.n);
            for (int i = 0; i < 8; i++) fprintf(f, ",%lx", (unsigned long)ls.pc[i]);
            fprintf(f, "\n");
        }
    fclose(f);
}

static void dump_copies(void) {
    FILE* f = fopen("memcpy.csv", "w");
    if (!f) return;
    for (const CopySite& c : sites)
        if (c.ra) fprintf(f, "%lx,%s,%lu,%lu\n", (unsigned long)c.ra, c.kind ? "memset" : "memcpy", c.calls, c.bytes);
    fclose(f);
}

/* ---- scripted run ------------------------------------------------------------ */
// libultraship's default N64 keyboard mapping (README "Frontend scancodes")
enum { SC_X = 45, SC_SPACE = 57, SC_W = 17, SC_A = 30, SC_S = 31, SC_D = 32 };

static long frame;
static long nframes;
static FILE* csv;
static bool script_play;
static int fps_setting = 20;

struct KeyEv { int sc, down; };
static KeyEv queue[16];
static int qhead, qtail;
static void push(int sc, int down) {
    queue[qtail++ & 15] = { sc, down };
}
static void tap(long t, long at, int sc) {
    if (t == at) push(sc, 1);
    if (t == at + 4) push(sc, 0);
}

static void script(void) {
    if (!script_play) return;
    static long play_frames;
    static int held;
    if (e7prof_state() != 2) {
        // logos/title: Start; file select: A every 1.5 s (file 1, then confirm)
        play_frames = 0;
        if (held) { push(held, 0); held = 0; }
        tap(frame % 45, 0, frame < 400 ? SC_SPACE : SC_X);
        return;
    }
    // in a save: A every 1.5 s (dialog), walk a square
    play_frames++;
    tap(play_frames % 45, 0, SC_X);
    const int phase = (int)((play_frames / 60) % 4);
    const int want = phase == 0 ? SC_D : phase == 1 ? SC_S : phase == 2 ? SC_A : SC_W;
    if (want != held) {
        if (held) push(held, 0);
        push(want, 1);
        held = want;
    }
}

/* ---- e7_frontend.h ------------------------------------------------------------- */
extern "C" {
void e7fe_render_size(uint32_t* w, uint32_t* h) { *w = 640; *h = 360; }
void e7fe_poll_events(void) { }
void e7fe_name_thread(const char*) { }
int e7fe_next_key(int* scancode, int* down) {
    if (qhead == qtail) return 0;
    *scancode = queue[qhead & 15].sc;
    *down = queue[qhead & 15].down;
    qhead++;
    return 1;
}
const char* e7fe_key_name(int) { return ""; }
int e7fe_button_label(const char*, char*, int) { return 0; }
int e7fe_running(void) { return frame < nframes; }

void e7fe_swap_buffers(void) {
    e7prof_mark_frame();
    struct mallinfo2 mi = mallinfo2();
    const int st = e7prof_state();
    fprintf(csv, "%ld,%d,%d,%d,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%zu,%.0f,%.0f,%.0f,%.0f,%lu\n", frame,
            st, e7prof_scene(), e7prof_room(), draws, tris,
            vbo_bytes, tex_uploads, tex_upload_bytes, programs, tex_binds, fb_binds, fb_copies, uniforms, gl_calls,
            mi.uordblks + mi.hblkhd, frags, blend_frags, tex_samples, shader_ops, verts);
    fseek(csv, -1, SEEK_CUR);   // the GPU-offload study columns (interpreter.cpp, E7PROF)
    fprintf(csv, ",%lu,%lu,%lu,%lu,%lu\n", e7gpu_stat[0], e7gpu_stat[1], e7gpu_stat[2], e7gpu_stat[3], e7gpu_stat[4]);
    memset(e7gpu_stat, 0, sizeof(e7gpu_stat));
    fflush(csv);
    draws = tris = vbo_bytes = tex_uploads = tex_upload_bytes = programs = tex_binds = fb_binds = fb_copies =
        uniforms = gl_calls = verts = 0;
    frags = blend_frags = tex_samples = shader_ops = 0;
    // the phone frontend's defaults: native 640x360, three-point textures
    if (frame == 0) e7g_apply_quality(1.0f, 0, fps_setting);
    static bool hot;
    const bool want_hot = st != 0;
    if (want_hot != hot) {
        hot = want_hot;
        count_copies = hot;
        if (hot) e7prof_hot_on(); else e7prof_hot_off();
    }
    frame++;
    if (frame >= nframes) {
        fclose(csv);
        count_copies = false;
        dump_copies();
        dump_locks();
        dump_cvars();
        _exit(0);   // the plugin writes insn.csv at exit; skip the game's teardown
    }
    script();
}

/* audio: the game synthesises one game frame of sound per game frame (the
   main thread waits for it), and the player drains at the output rate per
   game frame, so the buffer level the game sees stays as on the phone */
static int audio_rate = 32000, audio_ch = 2;
static unsigned long audio_written;
int e7fe_audio_open(int rate, int ch) { audio_rate = rate; audio_ch = ch; return 1; }
void e7fe_audio_close(void) { }
void e7fe_audio_write(const void*, int len) { audio_written += len; }
int e7fe_audio_queued_bytes(void) {
    const unsigned long played = (unsigned long)((double)frame * audio_rate * audio_ch * 2 / 20.0);
    return audio_written > played ? (int)(audio_written - played) : 0;
}
}

int main(int argc, char** argv) {
    nframes = argc > 1 ? atol(argv[1]) : 1500;
    csv = fopen(argc > 2 ? argv[2] : "frames.csv", "w");
    if (!csv) { perror("frames.csv"); return 1; }
    script_play = argc > 3 && strcmp(argv[3], "play") == 0;
    if (const char* e = getenv("SWPROF_FPS")) fps_setting = atoi(e);
    if (const char* e = getenv("PBPROF_GPU")) gpu_model = atoi(e) != 0;
    if (const char* e = getenv("PBPROF_LOCKS")) lock_stacks = atoi(e) != 0;
    if (const char* e = getenv("PBPROF_COPYSTACKS")) copy_stacks = atoi(e) != 0;
    fprintf(csv, "frame,mode,scene,room,draws,tris,vbo_bytes,tex_uploads,tex_upload_bytes,programs,tex_binds,fb_binds,"
                 "fb_copies,uniforms,gl_calls,heap_bytes,frags,blend_frags,tex_samples,shader_ops,verts,gpu_tris,gpu_split1,gpu_split_prim,gpu_split_uv,gpu_split_tnl\n");
    char arg0[] = "swprof";
    char* args[] = { arg0, nullptr };
    return soh_main(1, args);
}

/* Debian's armel libstdc++ is built for ARMv5 (no lock-free int atomics), so
   it lacks the futex helpers <future> uses when compiling for ARMv6. Only
   ImGui's file browser (never opened here) references them. */
#include <future>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <time.h>
bool std::__atomic_futex_unsigned_base::_M_futex_wait_until(unsigned* addr, unsigned val, bool has_timeout,
                                                             std::chrono::seconds s, std::chrono::nanoseconds ns) {
    if (!has_timeout) {
        syscall(SYS_futex, addr, FUTEX_WAIT, val, nullptr);
        return true;
    }
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    long long rel = (s.count() - now.tv_sec) * 1000000000LL + (ns.count() - now.tv_nsec);
    if (rel <= 0) return false;
    struct timespec ts = { (time_t)(rel / 1000000000LL), (long)(rel % 1000000000LL) };
    syscall(SYS_futex, addr, FUTEX_WAIT, val, &ts);
    return true;
}
void std::__atomic_futex_unsigned_base::_M_futex_notify_all(unsigned* addr) {
    syscall(SYS_futex, addr, FUTEX_WAKE, 0x7fffffff, nullptr, nullptr, 0);
}

// common/e7vibra lives in the Qt frontend; the headless profile has no motor
extern "C" void e7vibra_motor(int) {}
extern "C" void e7vibra_pulse(int, int) {}
// nor the frontend's perf-log section timing and startup trace
extern "C" void e7t_mark(int) {}
extern "C" void e7t_add(int, double) {}
extern "C" void e7t_count(int) {}
extern "C" void e7fe_trace(const char*) {}
