/*
 * Headless profiling host for the E7 port (-DE7PROF build).
 *
 * Implements e7_host.h without window/GPU/sound, replaces GL with counting
 * stubs, runs on a virtual clock (34 ticks per frame, so qemu's speed does not
 * matter), and drives the game with scripted input: mash Z through the splash
 * screens and menus into level 1, then hold Up and jump now and then.
 * Runs under qemu-arm -cpu arm1136 with games/sm64/prof/e7insn.c, which counts
 * instructions between the e7prof_mark_* calls (placed in GLUpdate).
 *
 *   c1prof <frames> <out.csv> [audio.raw]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <malloc.h>
#include "e7_host.h"
#include "GLES2/gl2.h"

extern int c1_run(void);
extern int cur_lid;

/* ---- markers (distinct bodies so identical-code folding cannot merge them) */
static volatile unsigned mark_hits[5];
__attribute__((noinline, noipa)) void e7prof_mark_frame(void)       { mark_hits[0]++; }
__attribute__((noinline, noipa)) void e7prof_mark_gl_begin(void)    { mark_hits[1]++; }
__attribute__((noinline, noipa)) void e7prof_mark_pre_gfx(void)     { mark_hits[2]++; }
__attribute__((noinline, noipa)) void e7prof_mark_gfx_begin(void)   { mark_hits[3]++; }
__attribute__((noinline, noipa)) void e7prof_mark_gfx_end(void)     { mark_hits[4]++; }

/* extra markers for the level-load analysis (ids 5..15): distinct bodies again */
#define MK(name, idx) __attribute__((noinline, noipa)) void e7prof_mark_##name(void) { mark_hits[idx]++; }
static volatile unsigned mark_hits2[16];
#undef MK
#define MK(name, idx) __attribute__((noinline, noipa)) void e7prof_mark_##name(void) { mark_hits2[idx]++; }
MK(ld0, 5) MK(ld1, 6) MK(ld2, 7) MK(ld3, 8) MK(ld4, 9)
MK(ns0, 10) MK(ns1, 11) MK(ns2, 12) MK(ns3, 13)
MK(tex0, 14) MK(tex1, 15)

/* ---- virtual clock: ticks are 963.765 us */
int32_t e7prof_ticks;
void e7host_sleep_ms(int ms) { e7prof_ticks += (ms * 1000) / 964 + 1; }

/* ---- GL counters */
static struct {
  uint64_t draws, verts, tex_uploads, tex_upload_bytes, tex_creates, state, vbo_bytes;
} gl;
static GLuint next_tex = 1;

GLuint glCreateShader(GLenum t) { return 1; }
void glShaderSource(GLuint s, GLsizei n, const GLchar *const *src, const GLint *len) { }
void glCompileShader(GLuint s) { }
void glGetShaderiv(GLuint s, GLenum p, GLint *v) { *v = 1; }
void glGetShaderInfoLog(GLuint s, GLsizei m, GLsizei *l, GLchar *log) { }
GLuint glCreateProgram(void) { return 1; }
void glAttachShader(GLuint p, GLuint s) { }
void glBindAttribLocation(GLuint p, GLuint i, const GLchar *n) { }
void glLinkProgram(GLuint p) { }
void glGetProgramiv(GLuint p, GLenum pn, GLint *v) { *v = 1; }
void glGetProgramInfoLog(GLuint p, GLsizei m, GLsizei *l, GLchar *log) { }
void glDeleteShader(GLuint s) { }
GLint glGetUniformLocation(GLuint p, const GLchar *n) { return 0; }
void glUseProgram(GLuint p) { gl.state++; }
void glUniform1i(GLint l, GLint v) { }
void glUniform4f(GLint l, GLfloat a, GLfloat b, GLfloat c, GLfloat d) { gl.state++; }
void glUniform2f(GLint l, GLfloat a, GLfloat b) { gl.state++; }
void glUniform1f(GLint l, GLfloat a) { gl.state++; }
void glEnableVertexAttribArray(GLuint i) { }
void glDisable(GLenum c) { gl.state++; }
void glEnable(GLenum c) { gl.state++; }
void glBlendFunc(GLenum s, GLenum d) { gl.state++; }
void glBlendEquation(GLenum m) { gl.state++; }
void glGenTextures(GLsizei n, GLuint *t) { int i; for (i=0;i<n;i++) t[i] = next_tex++; gl.tex_creates += n; }
void glActiveTexture(GLenum t) { }
void glBindTexture(GLenum tg, GLuint t) { gl.state++; }
void glTexParameteri(GLenum tg, GLenum p, GLint v) { }
void glTexImage2D(GLenum tg, GLint lvl, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum fmt, GLenum ty, const void *px) {
  if (px) { gl.tex_uploads++; gl.tex_upload_bytes += (uint64_t)w*h*4; }
}
void glTexSubImage2D(GLenum tg, GLint lvl, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum ty, const void *px) {
  gl.tex_uploads++; gl.tex_upload_bytes += (uint64_t)w*h*4;
}
void glDeleteTextures(GLsizei n, const GLuint *t) { }
void glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { }
void glScissor(GLint x, GLint y, GLsizei w, GLsizei h) { }
void glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { }
void glClear(GLbitfield m) { }
void glVertexAttribPointer(GLuint i, GLint sz, GLenum ty, GLboolean n, GLsizei st, const void *p) { }
void glDrawArrays(GLenum m, GLint f, GLsizei c) { gl.draws++; gl.verts += c; }
void glGetIntegerv(GLenum p, GLint *v) { *v = 2048; }
static GLuint next_buf = 1;
void glGenBuffers(GLsizei n, GLuint *b) { int i; for (i=0;i<n;i++) b[i] = next_buf++; }
void glBindBuffer(GLenum t, GLuint b) { gl.state++; }
void glBufferData(GLenum t, GLsizeiptr size, const void *data, GLenum usage) { gl.state++; gl.vbo_bytes += size; }

/* ---- host interface */
void e7host_get_size(uint32_t *w, uint32_t *h) { *w = 640; *h = 360; }
void e7host_swap_buffers(void) { }
const char *e7host_data_path(void) { return "."; }
const char *e7host_user_path(void) { return "/tmp"; }
void e7host_fatal(const char *msg) { fprintf(stderr, "fatal: %s\n", msg); exit(1); }
void e7host_quit(void) { }
void e7host_open_menu(void) { }
static int audio_queued;
int  e7host_audio_open(int rate) { return 1; }
int  e7host_audio_queued(void) { return audio_queued; }
static FILE *audio_out;   /* optional raw s16 stereo 22.05 kHz dump of everything the game mixes */
void e7host_audio_write(const void *buf, int len) {
  audio_queued += len;
  if (audio_out) fwrite(buf, 1, len, audio_out);
}
void e7host_audio_close(void) { }

/* ---- scripted input + per-frame CSV */
#define QK_UP 0x01000013
static FILE *out;
static long frames_wanted, frame;
static int z_down, up_down, jump_left, press_cd;

/* the old key names: Z = Cross (jump), Up = d-pad up */
static void Press(int code, const char *name, int down) { (void)name; e7_pad_set(code == QK_UP ? E7_PAD_UP : E7_PAD_CROSS, down); }

void e7host_pump_events(void) {
  const struct mallinfo2 mi = mallinfo2();
  int lid = cur_lid;

  /* the device drains 22.05 kHz stereo s16 in real time */
  audio_queued -= 22050*4/30;
  if (audio_queued < 0) audio_queued = 0;
  e7prof_ticks += 34;

  if (frame > 0)
    fprintf(out, "%ld,%d,%llu,%llu,%llu,%llu,%llu,%zu\n", frame - 1, lid,
      (unsigned long long)gl.draws, (unsigned long long)gl.verts,
      (unsigned long long)gl.tex_uploads, (unsigned long long)gl.tex_upload_bytes,
      (unsigned long long)gl.state, (size_t)(mi.uordblks + mi.hblkhd));
  memset(&gl, 0, sizeof(gl));

  /* script: Z every 30 frames until we are in level 1 (lid 9) */
  if (z_down) { Press('Z', "Z", 0); z_down = 0; }
  if (lid != 9) {
    if (up_down) { Press(QK_UP, "UP", 0); up_down = 0; }
    if (press_cd-- <= 0) { Press('Z', "Z", 1); z_down = 1; press_cd = 30; }
  } else {
    if (!up_down) { Press(QK_UP, "UP", 1); up_down = 1; }
    if (jump_left > 0) { if (--jump_left == 0) Press('Z', "Z", 0); }
    else if (press_cd-- <= 0) { Press('Z', "Z", 1); jump_left = 8; press_cd = 70; }
  }

  if (++frame >= frames_wanted) c1_request_quit();
}

int main(int argc, char **argv) {
  frames_wanted = argc > 1 ? atol(argv[1]) : 3000;
  out = fopen(argc > 2 ? argv[2] : "frames.csv", "w");
  if (!out) { perror("csv"); return 1; }
  if (argc > 3) audio_out = fopen(argv[3], "wb");
  fprintf(out, "frame,lid,draws,verts,tex_uploads,tex_upload_bytes,gl_state_calls,heap_bytes\n");
  c1_run();
  e7prof_mark_frame();
  if (audio_out) fclose(audio_out);
  fclose(out);
  return 0;
}
