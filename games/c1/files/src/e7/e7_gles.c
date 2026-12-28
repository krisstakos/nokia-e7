/*
 * OpenGL ES 2.0 gfx backend for the Nokia E7 (replaces pc/gfx/gl.c).
 *
 * The engine builds an ordering table of PSX-style primitives (poly3i/poly4i).
 * We walk it once, emit vertices straight into a client-side array, and issue
 * one glDrawArrays per run of primitives that share texture + blend mode.
 *
 * Game space is 512x240 (PSX display). It is shown at 4:3, centred in the
 * landscape screen, which leaves the side bars for the touch controls.
 */
#include <math.h>
#include <stddef.h>
#include <GLES2/gl2.h>

#include "pc/gfx/gl.h"
#include "pc/gfx/pcgfx.h"
#include "pc/gfx/tex.h"
#include "pc/time.h"
#include "globals.h"
#include "level.h"
#include "pbak.h"
#include "audio.h"
#include "e7_host.h"
#include "e7_gles.h"

/* 12 bytes per vertex (was 20): positions are 16-bit integers (game coordinates, or quarter
   pixels for the touch overlay), texture coordinates are 16-bit texel positions in 1/16 texel
   steps that the vertex shader scales back to 0..1, and the colour is 4 bytes. */
typedef struct {
  int16_t x, y;
  uint16_t u, v;
  uint8_t r, g, b, a;
} e7vert;

static inline int16_t S16(int v) { return (int16_t)(v < -32000 ? -32000 : v > 32000 ? 32000 : v); }
static inline int16_t S16f(float f) { return S16((int)(f * 4.0f + 16384.5f) - 16384); }   /* window px -> quarter px */
static inline uint16_t U16(float f) { return (uint16_t)(f < 0.0f ? 0.0f : f > 65535.0f ? 65535.0f : f); }

typedef struct {
  int first, count;
  int texid, flags;
} e7draw;

#define MAX_VERTS 24576
#define MAX_DRAWS 2048

static e7vert verts[MAX_VERTS];
static e7draw draws[MAX_DRAWS];
static int nverts, ndraws, nverts_last;

gl_context context = { 0 };
gl_callbacks callbacks = { 0 };
rect2 screen = { .x = -256, .y = -120, .w = 512, .h = 240 };
static int image_texid = 0;
static int img_w, img_h;   /* size of the picture currently on the GPU */
static int textures_inited = 0;

static GLuint prog;
static GLint xf_loc;
static GLint uvs_loc, warp_loc;
static float wide_c0, wide_g;   /* wide view: clip units per column at the centre, and the edge warp */
static GLint max_tex = 2048;
static float mega_w16 = 32768.0f, mega_h16 = 16384.0f;   /* mega texture size in 1/16 texels */
int GLMaxTextureSize(void) { return (int)max_tex; }   /* the texture cache sizes its big textures from this */
static int white_id;                                  /* flat-coloured primitives sample a white patch ... */
static float white_u, white_v;                        /* ... inside the first big texture */

/* per-stage frame timers for the phone build (see the 60-frame log line);
   -DE7_NO_TIMING turns them off, the profile build has no real clock anyway */
#if !defined(E7PROF) && !defined(E7_NO_TIMING)
#define E7_TIMING 1
#endif
#include <sys/time.h>
static uint32_t NowUs(void) {
  struct timeval tv;
  gettimeofday(&tv, 0);
  return (uint32_t)((int64_t)tv.tv_sec*1000000 + tv.tv_usec);
}
static int win_w = 640, win_h = 360;
static int game_x, game_y, game_w, game_h; /* game viewport in window pixels */

extern ns_struct ns;
extern lid_t cur_lid;
extern entry *cur_zone;
extern int paused;
extern int draw_count;
extern rgb8 vram_fill_color, next_vram_fill_color;
extern pbak_frame *cur_pbak_frame;

static const char *vs_src =
  "attribute vec2 a_pos;\n"
  "attribute vec2 a_uv;\n"
  "attribute vec4 a_col;\n"
  "uniform vec4 u_xf;\n"
  "uniform vec2 u_uvs;\n"
  "uniform float u_warp;\n"
  "varying mediump vec2 v_uv;\n"
  "varying lowp vec4 v_col;\n"
  "void main() {\n"
  "  float x = a_pos.x;\n"
  "  gl_Position = vec4(x * u_xf.x + u_warp * x * abs(x) + u_xf.z, a_pos.y * u_xf.y + u_xf.w, 0.0, 1.0);\n"
  "  v_uv = a_uv * u_uvs;\n"
  "  v_col = a_col;\n"
  "}\n";
/* PSX modulation: texture * vertex colour * 2 (colour 128 = unchanged).
   Flat-colour primitives use the same shader with a 1x1 white texture and half their colour. */
static const char *fs_tex_src =
  "precision mediump float;\n"
  "uniform sampler2D u_tex;\n"
  "varying mediump vec2 v_uv;\n"
  "varying lowp vec4 v_col;\n"
  "void main() {\n"
  "  vec4 t = texture2D(u_tex, v_uv);\n"
  "  gl_FragColor = vec4(t.rgb * v_col.rgb * 2.0, t.a * v_col.a);\n"
  "}\n";
static GLuint CompileProgram(const char *vs, const char *fs) {
  GLuint v, f, p;
  GLint ok;
  char log[256];

  v = glCreateShader(GL_VERTEX_SHADER);
  glShaderSource(v, 1, &vs, 0);
  glCompileShader(v);
  glGetShaderiv(v, GL_COMPILE_STATUS, &ok);
  if (!ok) { glGetShaderInfoLog(v, sizeof(log), 0, log); e7host_fatal(log); }
  f = glCreateShader(GL_FRAGMENT_SHADER);
  glShaderSource(f, 1, &fs, 0);
  glCompileShader(f);
  glGetShaderiv(f, GL_COMPILE_STATUS, &ok);
  if (!ok) { glGetShaderInfoLog(f, sizeof(log), 0, log); e7host_fatal(log); }
  p = glCreateProgram();
  glAttachShader(p, v);
  glAttachShader(p, f);
  glBindAttribLocation(p, 0, "a_pos");
  glBindAttribLocation(p, 1, "a_uv");
  glBindAttribLocation(p, 2, "a_col");
  glLinkProgram(p);
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) { glGetProgramInfoLog(p, sizeof(log), 0, log); e7host_fatal(log); }
  glDeleteShader(v);
  glDeleteShader(f);
  return p;
}

/* ------------------------------------------------------------------ */
/* GL state cache                                                     */

/* Every GL call has a cost in the phone's driver, so settings that are already in effect
   are not sent again. All drawing uses one shader and one vertex buffer; flat-colour
   primitives sample a 1x1 white texture, so only the bound texture changes between them. */
static GLuint st_tex;
static int st_blend_on = -1, st_blend_mode = -1, st_blend_eq = -1, st_scissor_on = -1;
static float st_xf[4] = { 1e9f, 0, 0, 0 };
static GLint st_vp[4] = { -1, -1, -1, -1 }, st_sc[4] = { -1, -1, -1, -1 };
static GLuint white_tex, vbo;

static void C_BindTex(GLuint t) {
  if (t != st_tex) { glBindTexture(GL_TEXTURE_2D, t); st_tex = t; }
}

static void C_Blend(int on) {
  if (on != st_blend_on) {
    if (on) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    st_blend_on = on;
  }
}

static void C_BlendMode(int flags) {
  int mode = flags == 1 ? 1 : flags == 2 ? 2 : 0, eq = mode == 2 ? 1 : 0;
  if (mode == st_blend_mode) return;
  if (eq != st_blend_eq) {
    glBlendEquation(eq ? GL_FUNC_REVERSE_SUBTRACT : GL_FUNC_ADD);
    st_blend_eq = eq;
  }
  switch (mode) {
  case 1:  glBlendFunc(GL_ONE, GL_ONE); break;
  case 2:  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_COLOR); break;
  default: glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); break;
  }
  st_blend_mode = mode;
}

static void C_Xf(float a, float b, float c, float d) {
  if (a != st_xf[0] || b != st_xf[1] || c != st_xf[2] || d != st_xf[3]) {
    glUniform4f(xf_loc, a, b, c, d);
    st_xf[0] = a; st_xf[1] = b; st_xf[2] = c; st_xf[3] = d;
  }
}

static float st_warp = 1e9f;
static void C_Warp(float g) {
  if (g != st_warp) { glUniform1f(warp_loc, g); st_warp = g; }
}

static int wide;                 /* defined with their values further down */
static float half_w, half_h;

/* game space (columns x rows) to clip space; in the wide view the horizontal mapping is
   c0*x + g*x*|x|: exactly the original shape at the centre, stretching gradually toward the sides */
static void SetGameXf(void) {
  if (wide) { C_Xf(wide_c0, 1.0f/half_h, 0.0f, 0.0f); C_Warp(wide_g); }
  else      { C_Xf(1.0f/half_w, 1.0f/half_h, 0.0f, 0.0f); C_Warp(0.0f); }
}

static float st_uvs[2] = { 1e9f, 0 };
static void C_UvScale(float sx, float sy) {
  if (sx != st_uvs[0] || sy != st_uvs[1]) {
    glUniform2f(uvs_loc, sx, sy);
    st_uvs[0] = sx; st_uvs[1] = sy;
  }
}

static void C_Viewport(GLint x, GLint y, GLint w, GLint h) {
  if (x != st_vp[0] || y != st_vp[1] || w != st_vp[2] || h != st_vp[3]) {
    glViewport(x, y, w, h);
    st_vp[0] = x; st_vp[1] = y; st_vp[2] = w; st_vp[3] = h;
  }
}

static void C_Scissor(int on, GLint x, GLint y, GLint w, GLint h) {
  if (on != st_scissor_on) {
    if (on) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
    st_scissor_on = on;
  }
  if (on && (x != st_sc[0] || y != st_sc[1] || w != st_sc[2] || h != st_sc[3])) {
    glScissor(x, y, w, h);
    st_sc[0] = x; st_sc[1] = y; st_sc[2] = w; st_sc[3] = h;
  }
}

/* upload and draw a small set of triangles through the shared vertex buffer */
static void DrawVerts(const e7vert *v, int n) {
  glBufferData(GL_ARRAY_BUFFER, n * sizeof(e7vert), v, GL_STREAM_DRAW);
  glDrawArrays(GL_TRIANGLES, 0, n);
}

/* ------------------------------------------------------------------ */
/* textures                                                           */

int GLCreateTexture(dim2 dim, uint8_t *buf) {
  GLuint texid;

  glGenTextures(1, &texid);
  C_BindTex(texid);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, dim.w, dim.h, 0,
    GL_RGBA, GL_UNSIGNED_BYTE, buf);
  return (int)texid;
}

void GLDeleteTexture(int texid) {
  GLuint t = (GLuint)texid;
  glDeleteTextures(1, &t);
  if (st_tex == t) st_tex = 0;   /* deleting a bound texture unbinds it */
}

void GLUpdateTexture(int texid, rect2 rect, uint8_t *buf) {
  C_BindTex((GLuint)texid);
  glTexSubImage2D(GL_TEXTURE_2D, 0, rect.x, rect.y, rect.w, rect.h,
    GL_RGBA, GL_UNSIGNED_BYTE, buf);
}

/* ------------------------------------------------------------------ */
/* init / kill                                                        */

/* Gameplay shows a wider view instead of 4:3 with side bars: same pixel size as the
   4:3 picture, more columns on each side (the engine already emits geometry outside
   the 512 columns; the viewport used to crop it). Fixed-layout screens (title, menus,
   map, level complete) stay at 4:3. Build with -DE7_WIDE=0 to turn it off. */
#ifndef E7_WIDE
#define E7_WIDE 1
#endif
/* The level data only lists the world polygons that were visible in the original 4:3 view
   (plus some margin), so the far sides of a full 16:9 view show ragged edges. The 3D view
   therefore shows only E7_WIDE_COLS columns (256 = the original width) and keeps the original
   draw area vertically (rows 12..228, where the HUD lives, so none of it is cropped). To fill
   the screen the picture is warped horizontally: the middle keeps its exact original shape and
   the stretch grows smoothly toward the sides (about 33% at the very edge with the defaults).
   Raise E7_WIDE_COLS for a wider but more ragged view, lower it for a cleaner but more
   stretched one. */
#ifndef E7_WIDE_COLS
#define E7_WIDE_COLS 264
#endif
#ifndef E7_WIDER_COLS
#define E7_WIDER_COLS 296
#endif
extern int e7_gfx_wide, e7_gfx_dither, e7_gfx_fps60;  /* settings page, e7_platform.c */
#ifndef E7_WIDE_ROWS
#define E7_WIDE_ROWS 108
#endif
static int wide;               /* zoomed 3D view */
static int fit;                /* full-height picture with mirrored sides */
static float half_w = 256.0f;   /* half the visible width, in game columns */
static float half_h = 120.0f;   /* half the visible height, in game rows */

static void ComputeViewport(void) {
  uint32_t w, h;

  e7host_get_size(&w, &h);
  win_w = (int)w;
  win_h = (int)h;
  game_h = win_h;
  game_w = win_h * 4 / 3;
  if (game_w > win_w) { game_w = win_w; game_h = win_w * 3 / 4; }
  game_x = (win_w - game_w) / 2;
  game_y = (win_h - game_h) / 2;
  wide = 0;
  fit = 0;
  half_w = 256.0f;
  half_h = 120.0f;
  if (E7_WIDE && e7_gfx_wide && game_w < win_w) {
    float ppc = (float)game_w / 512.0f;   /* window pixels per game column at 4:3 */
    int picture = cur_lid == LID_LEVELEND ||
                  (cur_lid == LID_TITLE && (cur_display_flags & GOOL_FLAG_DISPLAY_IMAGES));
    if (picture) {
      /* fixed 512x240 pictures (splash cards, menus, level complete): the whole picture
         stays visible at its normal size; its outer edges are mirrored into the sides */
      half_w = (win_w * 0.5f) / ppc;      /* 341.3 columns at 640x360 */
      fit = 1;
    }
    else {
      /* 3D scenes: the covered columns and the original draw area rows fill the window */
      half_h = (float)E7_WIDE_ROWS;
      half_w = (float)(e7_gfx_wide == 2 ? E7_WIDER_COLS : E7_WIDE_COLS);
      {
        /* clip units per column at the centre, for the original pixel shape (a column is
           0.625 of a row's height) */
        float ppl = (float)win_h / (2.0f * half_h);
        wide_c0 = (ppl * 0.625f) / ((float)win_w * 0.5f);
        /* x_clip = c0*x + g*x*|x| reaches exactly +-1 at the last covered column */
        wide_g = (1.0f - half_w * wide_c0) / (half_w * half_w);
      }
      wide = 1;
    }
    game_x = 0; game_y = 0; game_w = win_w; game_h = win_h;
  }
}

void e7gl_window_size(int *w, int *h) {
  *w = win_w;
  *h = win_h;
}

int GLInit(gl_callbacks *_callbacks) {
  callbacks = *_callbacks;
  prog = CompileProgram(vs_src, fs_tex_src);
  xf_loc = glGetUniformLocation(prog, "u_xf");
  uvs_loc = glGetUniformLocation(prog, "u_uvs");
  warp_loc = glGetUniformLocation(prog, "u_warp");
  glUseProgram(prog);
  glUniform1i(glGetUniformLocation(prog, "u_tex"), 0);
  glActiveTexture(GL_TEXTURE0);
  glGenBuffers(1, &vbo);
  glBindBuffer(GL_ARRAY_BUFFER, vbo);     /* stays bound for the whole run */
  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(0, 2, GL_SHORT, GL_FALSE, sizeof(e7vert), (const void*)offsetof(e7vert, x));
  glVertexAttribPointer(1, 2, GL_UNSIGNED_SHORT, GL_FALSE, sizeof(e7vert), (const void*)offsetof(e7vert, u));
  glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(e7vert), (const void*)offsetof(e7vert, r));
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  C_Blend(1);
  C_BlendMode(0);
  {
    static uint8_t white[4] = { 255, 255, 255, 255 };
    dim2 one;
    one.w = 1; one.h = 1;
    white_tex = (GLuint)GLCreateTexture(one, white);
  }
  ComputeViewport();
  TexturesInit(GLCreateTexture, GLDeleteTexture, GLUpdateTexture);
  textures_inited = 1;
  screen.x = -256;
  screen.y = -120;
  screen.w = 512;
  screen.h = 240;
  return SUCCESS;
}

/* GLKill runs on every level change (NSKill). The 8 MB primitive buffer is kept across
   levels: freeing it and calloc'ing a new one zero-filled 8 MB each time, about 25 ms of
   pure memset per load. GLFreePrims releases it at exit. */
void GLFreePrims(void) {
  if (context.prims_head) {
    free(context.prims_head);
    context.prims_head = 0;
  }
}

int GLKill() {
  if (textures_inited) {
    TexturesKill();
    textures_inited = 0;
  }
  if (image_texid) {
    GLDeleteTexture(image_texid);
    image_texid = 0;
    img_w = img_h = 0;
  }
  return SUCCESS;
}

int GLSetupPrims() {
  if (!textures_inited) {
    TexturesInit(GLCreateTexture, GLDeleteTexture, GLUpdateTexture);
    textures_inited = 1;
  }
  if (!context.prims_head)
    context.prims_head = calloc(1, 0x800000);
  GLResetPrims(&context);
  return SUCCESS;
}

void GLResetPrims(gl_context *gc) {
  gc->prims_tail = gc->prims_head;
  GLResetOT(gc->ot, 2048);
}

void **GLGetPrimsTail() {
  return &context.prims_tail;
}

void GLResetOT(void *ot, int len) {
  prim_struct *link;
  int i;

  link = (prim_struct*)ot;
  for (i=0;i<len;i++,link++) {
    link->type = 0;
    link->next = link+1;
  }
}

void GLAddPrim(void *prim, int idx) {
  prim_struct *ps, *it, *next;

  ps = (prim_struct*)prim;
  if (!context.ot[idx]) { return; }
  for (it=context.ot[idx];(next=PRIM_NEXT(it))&&next->type;it=next) { /* empty */ }
  PRIM_SETNEXT(it,ps);
  PRIM_SETNEXT(ps,next);
}

/* ------------------------------------------------------------------ */
/* drawing                                                            */

#ifdef E7_TIMING
static uint32_t submit_us;
enum { T_GAME, T_PACE, T_EMIT, T_SUBMIT, T_SWAP, T_COUNT };
static uint32_t tacc[T_COUNT], tmax[T_COUNT], t_last_end;
static void TAdd(int k, uint32_t us) { tacc[k] += us; if (us > tmax[k]) tmax[k] = us; }
#define TIMING(...) __VA_ARGS__
#else
#define TIMING(...)
#endif

static void FlushBatch(void) {
  int i, flags = -1;
#ifdef E7_TIMING
  uint32_t t0 = NowUs();
#endif

  if (!ndraws) { nverts = 0; return; }
  C_Blend(1);
  SetGameXf();
  C_UvScale(1.0f / mega_w16, 1.0f / mega_h16);
  glBufferData(GL_ARRAY_BUFFER, nverts * sizeof(e7vert), verts, GL_STREAM_DRAW);
  for (i=0;i<ndraws;i++) {
    e7draw *d = &draws[i];
    if (d->flags != flags) { C_BlendMode(d->flags); flags = d->flags; }
    C_BindTex((GLuint)d->texid);
    glDrawArrays(GL_TRIANGLES, d->first, d->count);
  }
  C_BlendMode(0);
  nverts = 0;
  ndraws = 0;
#ifdef E7_TIMING
  submit_us += NowUs() - t0;
#endif
}

static inline void EmitTri(const vec *pv, const rgba *pc, const fvec *puv,
                           const int idx[3], int texid, int flags) {
  e7vert *v;
  e7draw *d;
  int k;
  const int flat = texid == -1;
  const int sh = flat ? 25 : 24;   /* flat colours are halved: the shader doubles them */

  if (flat) texid = white_id;       /* same texture as the neighbouring textured primitives */

  if (nverts + 3 > MAX_VERTS || ndraws + 1 >= MAX_DRAWS)
    FlushBatch();
  d = ndraws ? &draws[ndraws-1] : 0;
  if (!d || d->texid != texid || d->flags != flags) {
    d = &draws[ndraws++];
    d->first = nverts;
    d->count = 0;
    d->texid = texid;
    d->flags = flags;
  }
  v = &verts[nverts];
  for (k=0;k<3;k++,v++) {
    int i = idx[k];
    v->x = S16(pv[i].x);
    v->y = S16(-pv[i].y);
    v->u = U16((flat ? white_u : puv[i].x) * mega_w16 + 0.5f);
    v->v = U16((flat ? white_v : puv[i].y) * mega_h16 + 0.5f);
    v->r = (uint8_t)(pc[i].r >> sh);
    v->g = (uint8_t)(pc[i].g >> sh);
    v->b = (uint8_t)(pc[i].b >> sh);
    v->a = 255;
  }
  nverts += 3;
  d->count += 3;
}

static void GLDraw(void *ot) {
  prim_struct *prim;
  static const int t0[3] = {0,1,2};
  static const int q0[3] = {0,1,3};
  static const int q1[3] = {3,2,0};

  white_id = TextureWhite(&white_u, &white_v);
  { int mw, mh; TextureMegaSize(&mw, &mh); mega_w16 = (float)mw * 16.0f; mega_h16 = (float)mh * 16.0f; }
  TIMING(uint32_t tt0 = NowUs(); submit_us = 0;)
  context.prims_tail = context.prims_head;
  C_Blend(1);
  for (prim=(prim_struct*)ot; prim; prim=(prim_struct*)PRIM_NEXT(prim)) {
    if (prim->type == 1) {
      poly3i *p = (poly3i*)prim;
      EmitTri(p->verts, p->colors, p->uvs, t0, p->texid, p->flags);
    }
    else if (prim->type == 2) { /* quad; type 3 is the debug wireframe, skipped */
      poly4i *q = (poly4i*)prim;
      /* the engine's vertex order is 0,1,3,2: triangles (0,1,3) and (3,2,0) */
      EmitTri(q->verts, q->colors, q->uvs, q0, q->texid, q->flags);
      EmitTri(q->verts, q->colors, q->uvs, q1, q->texid, q->flags);
    }
  }
  nverts_last = nverts;
  FlushBatch();
  TIMING(TAdd(T_EMIT, (NowUs() - tt0) - submit_us); TAdd(T_SUBMIT, submit_us);)
}

static void FillRectPx(int x, int y, int w, int h, int r, int g, int b, int a, int use_game_xf) {
  e7vert q[6];
  int i, k = use_game_xf ? 1 : 4;          /* window-pixel rects are in quarter pixels */
  int x0 = x*k, y0 = y*k, x1 = (x+w)*k, y1 = (y+h)*k;
  int px[6] = { x0,x1,x0, x0,x1,x1 };
  int py[6] = { y0,y0,y1, y1,y0,y1 };

  for (i=0;i<6;i++) {
    q[i].x = S16(px[i]); q[i].y = S16(py[i]); q[i].u = q[i].v = 0;
    q[i].r = r >> 1; q[i].g = g >> 1; q[i].b = b >> 1; q[i].a = a;
  }
  if (use_game_xf)
    SetGameXf();
  else {
    C_Xf(1.0f/(2.0f*win_w), -1.0f/(2.0f*win_h), -1.0f, 1.0f);
    C_Warp(0.0f);
  }
  C_BindTex(white_tex);
  DrawVerts(q, 6);
}

/* window pixels, y down */
void e7gl_fill_rect(int x, int y, int w, int h, int r, int g, int b, int a) {
  C_Viewport(0, 0, win_w, win_h);
  C_Scissor(0, 0, 0, 0, 0);
  C_Blend(1);
  C_BlendMode(0);
  FillRectPx(x, y, w, h, r, g, b, a, 0);
}

/* batched window-pixel rectangles (text): add many, then flush once */
static e7vert bverts[6*2048];
static int nbverts;

void e7gl_batch_flush(void) {
  if (!nbverts) return;
  C_Viewport(0, 0, win_w, win_h);
  C_Scissor(0, 0, 0, 0, 0);
  C_Blend(1);
  C_BlendMode(0);
  C_Xf(1.0f/(2.0f*win_w), -1.0f/(2.0f*win_h), -1.0f, 1.0f);   /* quarter-pixel units */
  C_Warp(0.0f);
  C_BindTex(white_tex);
  DrawVerts(bverts, nbverts);
  nbverts = 0;
}

void e7gl_batch_rect(int x, int y, int w, int h, int r, int g, int b, int a) {
  int x0 = x*4, y0 = y*4, x1 = (x+w)*4, y1 = (y+h)*4;
  int px[6] = { x0,x1,x0, x0,x1,x1 };
  int py[6] = { y0,y0,y1, y1,y0,y1 };
  int i;

  if (nbverts + 6 > (int)(sizeof(bverts)/sizeof(bverts[0]))) e7gl_batch_flush();
  for (i=0;i<6;i++) {
    e7vert *v = &bverts[nbverts++];
    v->x = S16(px[i]); v->y = S16(py[i]); v->u = v->v = 0;
    v->r = r >> 1; v->g = g >> 1; v->b = b >> 1; v->a = a;
  }
}

/* ---- batched shapes in window pixels (touch overlay icons) ---- */

static void BatchVert(float x, float y, int r, int g, int b, int a) {
  e7vert *v = &bverts[nbverts++];
  v->x = S16f(x); v->y = S16f(y); v->u = v->v = 0;
  v->r = r >> 1; v->g = g >> 1; v->b = b >> 1; v->a = a;   /* halved: the shader doubles it */
}

void e7gl_batch_tri(float x0, float y0, float x1, float y1, float x2, float y2,
                    int r, int g, int b, int a) {
  if (nbverts + 3 > (int)(sizeof(bverts)/sizeof(bverts[0]))) e7gl_batch_flush();
  BatchVert(x0, y0, r, g, b, a);
  BatchVert(x1, y1, r, g, b, a);
  BatchVert(x2, y2, r, g, b, a);
}

/* Circles use a precomputed table: sinf/cosf are slow on the phone's CPU and a frame of the
   touch overlay needs hundreds of them otherwise. */
#define CIRC_SEGS 28
static float ccos[CIRC_SEGS+1], csin[CIRC_SEGS+1];
static int ctab_ready;

static void CircTab(void) {
  int i;
  if (ctab_ready) return;
  for (i=0;i<=CIRC_SEGS;i++) {
    float a = 6.2831853f * (float)i / (float)CIRC_SEGS;
    ccos[i] = cosf(a);
    csin[i] = sinf(a);
  }
  ctab_ready = 1;
}

/* unit vector at table index i (0 = +x, clockwise on screen since y is down) */
void e7gl_unit(int i, float *c, float *s) {
  CircTab();
  *c = ccos[i]; *s = csin[i];
}

/* ring segment from table index i0 to i1; ri = 0 gives a filled pie */
void e7gl_batch_arc(float cx, float cy, float ro, float ri, int i0, int i1,
                    int r, int g, int b, int a) {
  int i;
  CircTab();
  for (i=i0;i<i1;i++) {
    float c0 = ccos[i], s0 = csin[i], c1 = ccos[i+1], s1 = csin[i+1];
    if (ri <= 0.5f) {
      e7gl_batch_tri(cx, cy, cx + ro*c0, cy + ro*s0, cx + ro*c1, cy + ro*s1, r, g, b, a);
    } else {
      e7gl_batch_tri(cx + ri*c0, cy + ri*s0, cx + ro*c0, cy + ro*s0, cx + ro*c1, cy + ro*s1, r, g, b, a);
      e7gl_batch_tri(cx + ri*c0, cy + ri*s0, cx + ro*c1, cy + ro*s1, cx + ri*c1, cy + ri*s1, r, g, b, a);
    }
  }
}

void e7gl_batch_circle(float cx, float cy, float rad, int r, int g, int b, int a) {
  e7gl_batch_arc(cx, cy, rad, 0.0f, 0, CIRC_SEGS, r, g, b, a);
}

void e7gl_batch_ring(float cx, float cy, float ro, float ri, int r, int g, int b, int a) {
  e7gl_batch_arc(cx, cy, ro, ri, 0, CIRC_SEGS, r, g, b, a);
}

/* game coords: x right, y down, origin top-left of the 512x240 area */
void GLDrawRect(int x, int y, int w, int h, int r, int g, int b) {
  C_Blend(0);
  FillRectPx(x-256, -(y-120)-h, w, h, r, g, b, 255, 1);
  C_Blend(1);
}

/* a horizontal band across the whole visible width; y/h in game rows (0..240) */
static void GLDrawBand(int y, int h, int r, int g, int b) {
  int hw = (int)ceilf(half_w);
  C_Blend(0);
  FillRectPx(-hw, -(y-120)-h, 2*hw, h, r, g, b, 255, 1);
  C_Blend(1);
}

void GLDrawOverlay(int brightness) {
  static const int adj[16] = { 12, 25, 38, 51, 64, 77, 91, 105,
                               120, 135, 151, 167, 185, 203, 225, 255 };
  if (brightness) {
    brightness = limit(brightness>>4,1,16)-1;
    brightness = adj[brightness];
    C_Blend(1);
    C_BlendMode(0);
    { int hw = (int)ceilf(half_w);
      FillRectPx(-hw, -120, 2*hw, 240, 0, 0, 0, brightness, 1); }
  }
}

static void DrawImageQuads(dim2 *dim, pnt2 *loc) {
  e7vert q[18];
  pnt2 _loc;
  int i, n, quads;
  float x0, y0, x1, y1, extra, ex;
  static const int ix[6] = {0,1,0, 0,1,1};
  static const int iy[6] = {0,0,1, 1,0,1};

  if (!loc) {
    loc = &_loc;
    loc->x = -(int32_t)dim->w/2;
    loc->y = -(int32_t)dim->h/2;
  }
  x0 = (float)loc->x;           x1 = (float)(loc->x + dim->w);
  y0 = -(float)loc->y;          y1 = -(float)(loc->y + dim->h);
  /* quad 0 is the picture; quads 1 and 2 are mirrored copies of its outer edges that fill
     the extra width of a wide screen (only for full-width pictures) */
  quads = 1;
  extra = 0.0f;
  if (fit && dim->w == 512) {
    extra = ceilf(half_w) - 256.0f;
    /* only the main menu background is mirrored; splash and loading cards (text on black)
       keep plain black sides, because mirrored text looks wrong */
    if (extra > 0.5f && cur_lid == LID_TITLE && title_state == 5) quads = 3;
  }
  ex = extra / 512.0f;
  for (n=0;n<quads;n++) {
    float qx0 = x0, qx1 = x1, u0 = 0.0f, u1 = 1.0f;
    if (n == 1)      { qx0 = x0 - extra; qx1 = x0;         u0 = ex;   u1 = 0.0f;   }
    else if (n == 2) { qx0 = x1;         qx1 = x1 + extra; u0 = 1.0f; u1 = 1.0f - ex; }
    for (i=0;i<6;i++) {
      e7vert *v = &q[n*6+i];
      v->x = S16((int)(ix[i] ? qx1 : qx0));
      v->y = S16((int)(iy[i] ? y1 : y0));
      v->u = U16((ix[i] ? u1 : u0) * (float)dim->w * 16.0f + 0.5f);
      v->v = iy[i] ? U16((float)dim->h * 16.0f) : 0;
      v->r = v->g = v->b = 128; /* x2 modulation => unchanged */
      v->a = 255;
    }
  }
  C_Blend(1);
  C_BlendMode(0);
  SetGameXf();
  C_UvScale(1.0f / (16.0f * (float)dim->w), 1.0f / (16.0f * (float)dim->h));
  C_BindTex((GLuint)image_texid);
  DrawVerts(q, quads*6);
}

/* uploads the picture (replacing the previous one) and draws it */
void GLDrawImage(dim2 *dim, uint8_t *buf, pnt2 *loc) {
  if (image_texid)
    GLDeleteTexture(image_texid);
  image_texid = GLCreateTexture(*dim, buf);
  img_w = (int)dim->w;
  img_h = (int)dim->h;
  DrawImageQuads(dim, loc);
}

/* draws the picture that is already on the GPU; returns 0 if there is none of that size */
int GLDrawImageCached(dim2 *dim, pnt2 *loc) {
  if (!image_texid || img_w != (int)dim->w || img_h != (int)dim->h)
    return 0;
  DrawImageQuads(dim, loc);
  return 1;
}

int GLRoundTicks(int ticks) {
  if (ticks < 0)
    return 34;
  if (ticks < 19)
    return 17; /* 1/2 frame */
  if (ticks < 36)
    return 34; /* 1 frame */
  if (ticks < 53)
    return 51; /* 1 1/2 frames */
  return ticks;
}

static void SetGameViewport(void) {
  C_Viewport(game_x, win_h - game_y - game_h, game_w, game_h);
  C_Scissor(1, game_x, win_h - game_y - game_h, game_w, game_h);
}

void GLClear() {
  zone_header *header;
  rgb8 fill;
  int fh;

  ComputeViewport();
  C_Scissor(0, 0, 0, 0, 0);
  C_Viewport(0, 0, win_w, win_h);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  SetGameViewport();
  if (!(cur_display_flags & 0x80000)) {
    /* fill bg color(s) */
    header = (zone_header*)cur_zone->items[0];
    fh = header->vram_fill_height;
    if (cur_display_flags & 0x2000) {
      fill = vram_fill_color;
      GLDrawBand(wide ? 0 : 12, wide ? 12+fh : fh, fill.r, fill.g, fill.b); /* top color */
      fill = header->vram_fill;
      GLDrawBand(12+fh, wide ? 228-fh : 216-fh, fill.r, fill.g, fill.b); /* bottom color */
    }
    else {
      GLDrawBand(wide ? 0 : 12, wide ? 240 : 216, 0, 0, 0);
    }
  }
}

#ifdef E7PROF
extern void e7prof_mark_frame(void), e7prof_mark_gl_begin(void), e7prof_mark_pre_gfx(void),
            e7prof_mark_gfx_begin(void), e7prof_mark_gfx_end(void);
#define PROF(m) m()
#else
#define PROF(m)
#endif

void GLUpdate() {
  int ticks_elapsed, elapsed_since;
  TIMING(uint32_t tstart = NowUs(); uint32_t tp, ts;)
  TIMING(if (t_last_end) TAdd(T_GAME, tstart - t_last_end);)   /* everything outside GLUpdate */

  PROF(e7prof_mark_gl_begin);

  if (callbacks.pre_update)
    (*callbacks.pre_update)();
  cur_display_flags = next_display_flags;  /* copy display/animate flags */
  vram_fill_color = next_vram_fill_color;
  if (!paused && (cur_display_flags & 0x1000))
    draw_count++;
  AudioUpdate();
  ticks_elapsed = GetTicksElapsed();
  context.sync_stamp = ticks_elapsed;
  if (pbak_state == 0)
    ticks_cur_frame = ticks_elapsed - context.draw_stamp; /* time between current sync and previous draw */
  else
    ticks_cur_frame = 17;
  /* frame pacing: sleep instead of spinning, the phone has a small battery */
  TIMING(tp = NowUs();)
  {
  const int pace = e7_gfx_fps60 ? 17 : 34;   /* ticks per frame: 60 or 30 fps */
  while (ticks_elapsed - context.draw_stamp < pace) {
    int wait = (pace - (ticks_elapsed - context.draw_stamp)) * 963 / 1000;
    if (wait > 2) { e7host_sleep_ms(wait - 1); }
    ticks_elapsed = GetTicksElapsed();
  }
  }
  TIMING(TAdd(T_PACE, NowUs() - tp);)
  if (pbak_state == 2)
    SetTicksElapsed(cur_pbak_frame->ticks_elapsed);
  ticks_elapsed = GetTicksElapsed();
  elapsed_since = ticks_elapsed - context.draw_stamp;
  context.draw_stamp = ticks_elapsed;
  context.ticks_per_frame = GLRoundTicks(elapsed_since);
  PROF(e7prof_mark_pre_gfx);
  TexturesUpdate();
  if (ns.draw_skip_counter > 0)
    ns.draw_skip_counter--;
  SetGameViewport();
  if (e7_gfx_dither) glEnable(GL_DITHER); else glDisable(GL_DITHER);
  PROF(e7prof_mark_gfx_begin);
  if (ns.draw_skip_counter == 0)
    GLDraw(context.ot);
  PROF(e7prof_mark_gfx_end);
  GLResetPrims(&context);
  if (fade_counter != 0) { /* brightness */
    if (fade_counter < -2) {
      fade_counter += fade_step;
      GLDrawOverlay(fade_counter + 256);
      if (fade_counter == 0 && !(cur_display_flags & 0x200000))
        fade_counter = -2;
    }
    else if (fade_counter < 0) {
      GLDrawOverlay(256);
      fade_counter = -1;
    }
    else {
      fade_counter -= fade_step;
      GLDrawOverlay(fade_counter);
    }
  }
  /* simulate draw area clipping behavior in orig impl */
  if (!wide) {
    GLDrawBand(0, 12, 0, 0, 0);
    GLDrawBand(228, 12, 0, 0, 0);
  }
  TIMING(ts = NowUs();)
  if (callbacks.post_update)
    (*callbacks.post_update)();
  TIMING(TAdd(T_SWAP, NowUs() - ts);)
  {
    static int frames, last;
    if (++frames == 60) {
      int now = GetTicksElapsed();
      e7_log("lid=%d paused=%d fps=%d prims=%d tstate=%d tpause=%d fade=%d skip=%d",
             (int)cur_lid, paused, 60*1000*1000/((now-last)*964+1), nverts_last,
             title_state, title_pause_state, fade_counter, ns.draw_skip_counter);
      { int na, nb = TexturesGpuBytes(&na);
        e7_log("   atlases=%d gpu_tex=%dKB", na, nb/1024); }
      e7_log("   lives=%d fruit=%d life_hud=%p fruit_hud=%p pickup_hud=%p", life_count, fruit_count,
             (void*)life_hud, (void*)fruit_hud, (void*)pickup_hud);
#ifdef E7_TIMING
      e7_log("   ms avg(max): game %.1f(%.1f) pace %.1f(%.1f) emit %.1f(%.1f) submit %.1f(%.1f) swap %.1f(%.1f)",
             tacc[T_GAME]/60000.0, tmax[T_GAME]/1000.0, tacc[T_PACE]/60000.0, tmax[T_PACE]/1000.0,
             tacc[T_EMIT]/60000.0, tmax[T_EMIT]/1000.0, tacc[T_SUBMIT]/60000.0, tmax[T_SUBMIT]/1000.0,
             tacc[T_SWAP]/60000.0, tmax[T_SWAP]/1000.0);
      memset(tacc, 0, sizeof(tacc));
      memset(tmax, 0, sizeof(tmax));
#endif
      last = now; frames = 0;
    }
  }
  TIMING(t_last_end = NowUs();)
  PROF(e7prof_mark_frame);
}

/* The Qt frontend draws its touch overlay and menu with its own program, client-side
   arrays and blend state between our frames: put everything back and forget the cache. */
void e7gl_restore(void) {
  glUseProgram(prog);
  glActiveTexture(GL_TEXTURE0);
  glBindBuffer(GL_ARRAY_BUFFER, vbo);
  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(0, 2, GL_SHORT, GL_FALSE, sizeof(e7vert), (const void*)offsetof(e7vert, x));
  glVertexAttribPointer(1, 2, GL_UNSIGNED_SHORT, GL_FALSE, sizeof(e7vert), (const void*)offsetof(e7vert, u));
  glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(e7vert), (const void*)offsetof(e7vert, r));
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  st_tex = (GLuint)-1;
  st_blend_on = st_blend_mode = st_blend_eq = st_scissor_on = -1;
  st_xf[0] = 1e9f; st_warp = 1e9f; st_uvs[0] = 1e9f;
  st_vp[0] = st_sc[0] = -1;
}
