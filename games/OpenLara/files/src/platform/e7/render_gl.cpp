/*
 * GLES2 renderer for the classic OpenLara engine on the Nokia E7.
 *
 * Replaces the GBA software rasterizer (platform/gba/render.iwram.cpp). The engine
 * front end is unchanged: it walks the visible rooms / items and hands us rooms,
 * meshes, sprites and 2D UI primitives. The GPU rasterizes everything with a
 * depth buffer, perspective-correct texturing and per-pixel Gouraud shading.
 *
 *  - room geometry is static: each room is uploaded once per level into a VBO
 *    and transformed, fogged, lit (incl. underwater caustics) and backface-culled
 *    by the GPU; the room's portal rectangle becomes a scissor. Faces with
 *    animated textures (water, lava) get their UVs patched in place.
 *  - meshes (Lara, enemies, items, statics), sprites and shadows are transformed
 *    on the CPU (fixed point, like the GBA) and streamed per frame.
 *  - textures are converted once per level from the 8-bit tiles to one RGBA5551
 *    atlas; the lightmap darkening, underwater tint and palette fades are applied
 *    as vertex colour / a uniform, so the fragment shader is one texture fetch.
 *  - the 2D UI is laid out in the virtual FRAME_WIDTH x FRAME_HEIGHT (320x180)
 *    space and scaled.
 *
 * At native resolution the frame goes straight to the window's back buffer; at a
 * lower resolution it goes to an offscreen texture that the frontend upscales.
 */
#include "common.h"
#include <GLES2/gl2.h>
#include "e7_host.h"

extern Level level;
extern Room rooms[MAX_ROOMS];
extern uint8 gLightmap[256 * 32];
extern int32 gBrightness;
void palGamma(const uint16* srcPal, uint16* dstPal, int32 value);

// e7_engine.cpp: draw the world / a whole frame (used for one-off captures)
void e7_draw_world();
void e7_draw_frame();

#ifndef GL_DEPTH_COMPONENT24_OES
    #define GL_DEPTH_COMPONENT24_OES 0x81A6
#endif

#define FACE_TYPE_SHIFT 14

enum { FT_SHADOW = 0, FT_F = 1, FT_FT = 2, FT_FTA = 3 };

enum ClipFlags {
    CLIP_LEFT    = 1 << 0,
    CLIP_RIGHT   = 1 << 1,
    CLIP_TOP     = 1 << 2,
    CLIP_BOTTOM  = 1 << 3,
    CLIP_NEAR    = 1 << 4,
    CLIP_FAR     = 1 << 5,
    CLIP_DISCARD = (CLIP_LEFT | CLIP_RIGHT | CLIP_TOP | CLIP_BOTTOM | CLIP_NEAR | CLIP_FAR)
};

#define Z_NEAR      16
#define Z_FAR       (VIEW_DIST + 1024)
#define FOG_START   (VIEW_DIST - 3072)      // fade to black at VIEW_DIST

#define ROW_GLYPH   16
#define SHADOW_ROW  26

// ---- transformed vertices (CPU path) ----------------------------------------

struct GV {
    float x, y, z, w;   // clip space (y down)
    uint8 g;            // lightmap row 0..31
    uint8 clip;
    uint16 pad;
};

#define MAX_GV (8 * 1024)
static GV gV[MAX_GV];
static int32 gVCount;

// ---- streamed vertices --------------------------------------------------------

struct EV {
    float x, y, z, w;   // clip space, y down (flipped in the shader if needed)
    int16 u, v;         // half-texel units (2*texel + 1 = texel centre)
    uint32 color;       // RGBA8, rgb = factor / 2
};

struct Batch {
    EV*     v;
    uint16* idx;
    int32   vCount, iCount, vMax, iMax;
};

enum {
    B_OPAQUE, B_ALPHA, B_FLAT, B_SHADOW,
    B_2D,   // + layer * 3 + {0 fill, 1 line, 2 glyph}
    B_MAX = B_2D + 4 * 3
};

static Batch gBatch[B_MAX];

static void batchInit(Batch &b, int32 verts)
{
    b.v = new EV[verts];
    b.idx = new uint16[verts * 3 / 2];
    b.vMax = verts;
    b.iMax = verts * 3 / 2;
    b.vCount = b.iCount = 0;
}

static X_INLINE EV* batchQuad(Batch &b)
{
    if (b.vCount + 4 > b.vMax) return NULL;
    uint16 i = (uint16)b.vCount;
    uint16* p = b.idx + b.iCount;
    p[0] = i; p[1] = i + 1; p[2] = i + 2;
    p[3] = i; p[4] = i + 2; p[5] = i + 3;
    b.iCount += 6;
    EV* v = b.v + b.vCount;
    b.vCount += 4;
    return v;
}

static X_INLINE EV* batchTri(Batch &b)
{
    if (b.vCount + 3 > b.vMax) return NULL;
    uint16 i = (uint16)b.vCount;
    uint16* p = b.idx + b.iCount;
    p[0] = i; p[1] = i + 1; p[2] = i + 2;
    b.iCount += 3;
    EV* v = b.v + b.vCount;
    b.vCount += 3;
    return v;
}

// ---- static rooms -------------------------------------------------------------

struct RV {
    uint32 xyzg;        // the packed RoomVertex (x, y, z, g bytes)
    int16  u, v;
    uint8  rnd;         // caustics phase
    uint8  pad[3];
};

struct AnimFace {
    int32  first;       // first RV
    uint16 tex;
    uint16 count;       // 3 or 4
};

struct RoomGL {
    GLuint vbo, ibo;
    int32  opaqueCount; // indices
    int32  alphaCount;
    bool   hasFlat;     // flat coloured faces: drawn through the CPU path
    RV*    verts;       // CPU copy (for animated UV patches)
    AnimFace* anims;
    int32  animCount;
    int32  animVer;
};

static RoomGL gRooms[MAX_ROOMS];
static int32  gRoomsCount;

static uint16 gAnimTex[MAX_TEXTURES];
static int32  gAnimTexCount;
static Texture gAnimSnapshot[MAX_TEXTURES];
static int32  gAnimVer;
static bool   gIsAnim[MAX_TEXTURES];

// ---- GL objects -------------------------------------------------------------

enum { P_TEX, P_TEX_A, P_FLAT, P_MUL, P_GRAY, P_ROOM, P_ROOM_A, P_MAX };

struct Prog {
    GLuint id;
    GLint uUVScale, uYSign, uFade;
    GLint uModel, uProj, uShade, uTint, uCaustic, uFog;
    const float* lastTint;      // last uTint / uCaustic set (skip redundant updates)
    float lastCaustic;
};

static Prog   gProg[P_MAX];
static int32  gCurProg = -1;

static GLuint gAtlas;
static int32  gAtlasW, gAtlasH, gAtlasRows;
static int32  gAtlasGamma = -1;
static GLuint gTitleTex;
static const void* gTitleSrc;

struct Target {
    GLuint fbo, color;
};

static Target gMain, gBg, gSnap;
static GLuint gDepthRB;
static bool   gBgValid;
static int32  gRW = 640, gRH = 360;         // render resolution
static int32  gWantW = 640, gWantH = 360;
static int32  gScreenW = 640, gScreenH = 360;
static bool   gDirect;                      // rendering straight into the window
static bool   gOffscreen;                   // frontend post-process (FXAA): never direct
static bool   gToScreen;                    // current target is the window
static int32  gTW, gTH;                     // current target size
static bool   gDepth24;
static bool   gGLReady;
static bool   gTargetsDirty = true;

static float  gYSign = 1.0f;
static float  gFade;

static float  gShade[32];                   // brightness of the lightmap rows (0..~1)
static uint32 gRowColor[2][32];             // vertex colour per row: [water][row]
static float  gPalRGB[256][3];              // the (gamma corrected) palette

static int32  gWater;                       // 0 / 1: current room is underwater
static float  gPx, gPy, gA, gB;             // projection

static int32  gBgMarker;                    // copyBackground() result

static int16  gTileX[64], gTileY[64];       // tile origins in the atlas

static const float WATER_TINT[3] = { 0.60f, 0.88f, 1.0f };

// ---- workload profiling (E7_PROFILE builds only) ------------------------------
#ifdef E7_PROFILE
#include <sys/time.h>

struct ProfFrame {
    double rooms, roomTris, roomVerts, meshes, meshVerts, meshTris, meshCulled;
    double sprites, quads2D, draws, progSwitch, streamBytes, patchBytes;
    double fillRoom, fillMesh, fillSprite, fill2D;
    double updUs, renUs;
};

static ProfFrame gPf, gPfSum, gPfMax;
static int32 gPfFrames;
static int32 gPfScene;
#define PROF(x) x

// rasterized area (native 640x360 pixels, depth ignored) of a clip-space polygon
// (x, y, w), clipped to w >= Z_NEAR and to the rectangle [rx0,rx1]x[ry0,ry1]
static float profFill(const float (*in)[3], int32 n, float rx0, float ry0, float rx1, float ry1)
{
    float a[16][2], b[16][2];
    float c[8][3];
    int32 m = 0;
    for (int32 i = 0; i < n; i++)
    {
        const float* p = in[i];
        const float* q = in[(i + 1) % n];
        bool pin = p[2] >= Z_NEAR, qin = q[2] >= Z_NEAR;
        if (pin) { c[m][0] = p[0]; c[m][1] = p[1]; c[m][2] = p[2]; m++; }
        if (pin != qin)
        {
            float t = (Z_NEAR - p[2]) / (q[2] - p[2]);
            c[m][0] = p[0] + (q[0] - p[0]) * t;
            c[m][1] = p[1] + (q[1] - p[1]) * t;
            c[m][2] = Z_NEAR;
            m++;
        }
    }
    if (m < 3) return 0.0f;
    for (int32 i = 0; i < m; i++)
    {
        a[i][0] = (c[i][0] / c[i][2] * 0.5f + 0.5f) * 640.0f;
        a[i][1] = (c[i][1] / c[i][2] * 0.5f + 0.5f) * 360.0f;
    }
    // clip to the 4 rectangle edges
    for (int32 e = 0; e < 4; e++)
    {
        int32 k = 0;
        int32 axis = e & 1;
        float lim = (e == 0) ? rx0 : (e == 1) ? ry0 : (e == 2) ? rx1 : ry1;
        bool keepGreater = e < 2;
        for (int32 i = 0; i < m; i++)
        {
            float* p = a[i];
            float* q = a[(i + 1) % m];
            bool pin = keepGreater ? p[axis] >= lim : p[axis] <= lim;
            bool qin = keepGreater ? q[axis] >= lim : q[axis] <= lim;
            if (pin && k < 16) { b[k][0] = p[0]; b[k][1] = p[1]; k++; }
            if (pin != qin && k < 16)
            {
                float t = (lim - p[axis]) / (q[axis] - p[axis]);
                b[k][0] = p[0] + (q[0] - p[0]) * t;
                b[k][1] = p[1] + (q[1] - p[1]) * t;
                k++;
            }
        }
        m = k;
        if (m < 3) return 0.0f;
        memcpy(a, b, sizeof(float) * 2 * m);
    }
    float area = 0.0f;
    for (int32 i = 0; i < m; i++)
    {
        const float* p = a[i];
        const float* q = a[(i + 1) % m];
        area += p[0] * q[1] - q[0] * p[1];
    }
    return area < 0 ? -area * 0.5f : area * 0.5f;
}

static float profFillGV(const GV* v0, const GV* v1, const GV* v2, const GV* v3)
{
    float p[4][3] = {
        { v0->x, v0->y, v0->w }, { v1->x, v1->y, v1->w }, { v2->x, v2->y, v2->w }, { 0, 0, 0 }
    };
    int32 n = 3;
    if (v3) { p[3][0] = v3->x; p[3][1] = v3->y; p[3][2] = v3->w; n = 4; }
    return profFill(p, n, 0, 0, 640, 360);
}

void e7_prof_scene(int scene) { gPfScene = scene; }

void e7_prof_frame(int32 updUs, int32 renUs)
{
    gPf.updUs = updUs;
    gPf.renUs = renUs;
    double* f = &gPf.rooms;
    double* s = &gPfSum.rooms;
    double* mx = &gPfMax.rooms;
    int32 n = sizeof(ProfFrame) / sizeof(double);
    for (int32 i = 0; i < n; i++)
    {
        s[i] += f[i];
        if (f[i] > mx[i]) mx[i] = f[i];
    }
    if (gPfScene >= 1000)
    {
        // camera sweep: one line per frame
        FILE* fp = fopen("C:/data/openlara/sweep.log", "a");
        if (fp)
        {
            fprintf(fp, "%d %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f\n", gPfScene - 1000,
                gPf.rooms, gPf.roomTris, gPf.roomVerts, gPf.meshes, gPf.meshVerts, gPf.meshTris, gPf.meshCulled,
                gPf.sprites, gPf.draws, gPf.streamBytes, gPf.patchBytes, gPf.fillRoom, gPf.fillMesh, gPf.fillSprite, gPf.fill2D);
            fclose(fp);
        }
        memset(&gPf, 0, sizeof(gPf));
        return;
    }
    memset(&gPf, 0, sizeof(gPf));

    if (++gPfFrames < 30) return;

    FILE* fp = fopen("C:/data/openlara/prof.log", "a");
    if (fp)
    {
        static const char* names[] = {
            "rooms", "roomTris", "roomVerts", "meshes", "meshVerts", "meshTris", "meshCulled",
            "sprites", "quads2D", "draws", "progSwitch", "streamBytes", "patchBytes",
            "fillRoom", "fillMesh", "fillSprite", "fill2D", "updUs", "renUs"
        };
        fprintf(fp, "scene=%d frames=%d", gPfScene, gPfFrames);
        for (int32 i = 0; i < n; i++) {
            fprintf(fp, " %s=%.0f/%.0f", names[i], s[i] / gPfFrames, mx[i]);
        }
        fprintf(fp, "\n");
        fclose(fp);
    }
    memset(&gPfSum, 0, sizeof(gPfSum));
    memset(&gPfMax, 0, sizeof(gPfMax));
    gPfFrames = 0;
}
#else
#define PROF(x)
#endif

// ---- shaders ----------------------------------------------------------------

static const char* VS_DYN =
    "attribute vec4 aPos;\n"
    "attribute vec2 aUV;\n"
    "attribute vec4 aColor;\n"
    "uniform vec2 uUVScale;\n"
    "uniform float uYSign;\n"
    "varying vec2 vUV;\n"
    "varying vec3 vColor;\n"
    "void main() {\n"
    "    vUV = aUV * uUVScale;\n"
    "    vColor = aColor.rgb * 2.0;\n"
    "    gl_Position = vec4(aPos.x, aPos.y * uYSign, aPos.z, aPos.w);\n"
    "}\n";

// room vertices: x, y, z bytes in 256 units (GBA packing) + 8-bit shade
static const char* VS_ROOM =
    "attribute vec4 aPos;\n"
    "attribute vec2 aUV;\n"
    "attribute float aRnd;\n"
    "uniform vec2 uUVScale;\n"
    "uniform mat4 uModel;\n"
    "uniform vec4 uProj;\n"
    "uniform float uShade[32];\n"
    "uniform vec3 uTint;\n"
    "uniform float uCaustic;\n"     // < 0: dry room
    "uniform vec2 uFog;\n"          // fog start, 8192 / fog range
    "varying vec2 vUV;\n"
    "varying vec3 vColor;\n"
    "void main() {\n"
    "    vec4 p = uModel * vec4(aPos.xyz * 256.0, 1.0);\n"
    "    float g = aPos.w * 32.0;\n"
    "    if (uCaustic >= 0.0) {\n"
    "        g = clamp(g + sin((aRnd + uCaustic) * (6.2831853 / 32.0)) * 768.0, 0.0, 8191.0);\n"
    "    }\n"
    "    g += max(p.z - uFog.x, 0.0) * uFog.y;\n"
    "    float r = clamp(g * (1.0 / 256.0), 0.0, 31.0);\n"
    "    float i = floor(r);\n"
    "    float s = mix(uShade[int(i)], uShade[int(min(i + 1.0, 31.0))], r - i);\n"
    "    vColor = s * uTint;\n"
    "    vUV = aUV * uUVScale;\n"
    "    gl_Position = vec4(p.x * uProj.x, p.y * uProj.y, p.z * uProj.z + uProj.w, p.z);\n"
    "}\n";

// colour math in mediump (cheaper per pixel); only the atlas UVs need highp
// (a 1024+ texel atlas is beyond mediump's ~1/1024 step near 1.0)
#define FS_HEAD \
    "precision mediump float;\n" \
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n" \
    "varying highp vec2 vUV;\n" \
    "#else\n" \
    "varying vec2 vUV;\n" \
    "#endif\n" \
    "uniform sampler2D tTex;\n" \
    "uniform float uFade;\n" \
    "varying vec3 vColor;\n"

static const char* FS_TEX =
    FS_HEAD
    "void main() {\n"
    "    vec3 c = texture2D(tTex, vUV).rgb;\n"
    "    gl_FragColor = vec4(clamp(c * vColor + uFade, 0.0, 1.0), 1.0);\n"
    "}\n";

static const char* FS_TEX_A =
    FS_HEAD
    "void main() {\n"
    "    vec4 c = texture2D(tTex, vUV);\n"
    "    if (c.a < 0.5) discard;\n"
    "    gl_FragColor = vec4(clamp(c.rgb * vColor + uFade, 0.0, 1.0), 1.0);\n"
    "}\n";

static const char* FS_FLAT =
    FS_HEAD
    "void main() {\n"
    "    gl_FragColor = vec4(clamp(vColor + uFade, 0.0, 1.0), 1.0);\n"
    "}\n";

static const char* FS_MUL =
    FS_HEAD
    "void main() {\n"
    "    gl_FragColor = vec4(vColor, 1.0);\n"
    "}\n";

static const char* FS_GRAY =
    FS_HEAD
    "void main() {\n"
    "    vec3 c = texture2D(tTex, vUV).rgb;\n"
    "    float l = dot(c, vec3(0.30, 0.59, 0.11));\n"
    "    gl_FragColor = vec4(l * vec3(0.62, 0.56, 0.46), 1.0);\n"
    "}\n";

static GLuint compileShader(GLenum type, const char* src)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
        char log[512];
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        printf("OpenLara: shader error: %s\n", log);
    }
    return s;
}

static void makeProgram(Prog &p, GLuint vs, const char* fsSrc, bool room)
{
    p.id = glCreateProgram();
    glAttachShader(p.id, vs);
    glAttachShader(p.id, compileShader(GL_FRAGMENT_SHADER, fsSrc));
    glBindAttribLocation(p.id, 0, "aPos");
    glBindAttribLocation(p.id, 1, "aUV");
    glBindAttribLocation(p.id, 2, room ? "aRnd" : "aColor");
    glLinkProgram(p.id);
    GLint ok = 0;
    glGetProgramiv(p.id, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        char log[512];
        glGetProgramInfoLog(p.id, sizeof(log), NULL, log);
        printf("OpenLara: link error: %s\n", log);
    }
    glUseProgram(p.id);
    glUniform1i(glGetUniformLocation(p.id, "tTex"), 0);
    p.uUVScale = glGetUniformLocation(p.id, "uUVScale");
    p.uYSign   = glGetUniformLocation(p.id, "uYSign");
    p.uFade    = glGetUniformLocation(p.id, "uFade");
    p.uModel   = glGetUniformLocation(p.id, "uModel");
    p.uProj    = glGetUniformLocation(p.id, "uProj");
    p.uShade   = glGetUniformLocation(p.id, "uShade");
    p.uTint    = glGetUniformLocation(p.id, "uTint");
    p.uCaustic = glGetUniformLocation(p.id, "uCaustic");
    p.uFog     = glGetUniformLocation(p.id, "uFog");
    glUniform2f(p.uUVScale, 1.0f, 1.0f);
    p.lastTint = (const float*)1;   // matches nothing: the first room sets both
    p.lastCaustic = -2.0f;
}

// consecutive rooms share depth / cull / scissor state and leave their VBO bound;
// anything that draws from client arrays leaves room mode first
static bool gRoomMode;

static X_INLINE void enterRoomMode()
{
    if (gRoomMode) return;
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glEnable(GL_CULL_FACE);
    glEnable(GL_SCISSOR_TEST);
    gRoomMode = true;
}

static X_INLINE void leaveRoomMode()
{
    if (!gRoomMode) return;
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    gRoomMode = false;
}

static X_INLINE void useProg(int32 index)
{
    if (gCurProg != index)
    {
        glUseProgram(gProg[index].id);
        gCurProg = index;
        PROF(gPf.progSwitch++);
    }
}

static void setTexParams(GLint filter)
{
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static X_INLINE uint32 packColor(float r, float g, float b)
{
    // factor / 2 in 0..255 (the shader doubles it)
    int32 ir = int32(r * 127.5f + 0.5f);
    int32 ig = int32(g * 127.5f + 0.5f);
    int32 ib = int32(b * 127.5f + 0.5f);
    ir = X_CLAMP(ir, 0, 255);
    ig = X_CLAMP(ig, 0, 255);
    ib = X_CLAMP(ib, 0, 255);
    return uint32(ir) | (uint32(ig) << 8) | (uint32(ib) << 16) | 0xFF000000;
}

// ---- render targets -----------------------------------------------------------

static void destroyTarget(Target &t)
{
    if (t.fbo) glDeleteFramebuffers(1, &t.fbo);
    if (t.color) glDeleteTextures(1, &t.color);
    t.fbo = t.color = 0;
}

// (re)size a target in place: the objects are kept for the whole session (cheaper
// than delete + create, and EKA2L1 samples recycled texture names as black)
static void sizeTarget(Target &t)
{
    if (!t.color) {
        glGenTextures(1, &t.color);
    }
    glBindTexture(GL_TEXTURE_2D, t.color);
    setTexParams(GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, gRW, gRH, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, NULL);

    if (!t.fbo) {
        glGenFramebuffers(1, &t.fbo);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.color, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gDepthRB);

    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        printf("OpenLara: FBO incomplete 0x%04X (%dx%d)\n", status, gRW, gRH);
    }

    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

static void destroyTargets()
{
    destroyTarget(gMain);
    destroyTarget(gBg);
    destroyTarget(gSnap);
    if (gDepthRB) glDeleteRenderbuffers(1, &gDepthRB);
    gDepthRB = 0;
}

static void createTargets()
{
    gRW = gWantW;
    gRH = gWantH;
    gDirect = (gRW == gScreenW && gRH == gScreenH) && !gOffscreen;

    if (!gDepthRB) {
        glGenRenderbuffers(1, &gDepthRB);
    }
    glBindRenderbuffer(GL_RENDERBUFFER, gDepthRB);
    glRenderbufferStorage(GL_RENDERBUFFER, gDepth24 ? GL_DEPTH_COMPONENT24_OES : GL_DEPTH_COMPONENT16, gRW, gRH);

    if (!gDirect || gMain.fbo) {
        sizeTarget(gMain);
    }
    sizeTarget(gBg);
    sizeTarget(gSnap);
    gBgValid = false;

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, gAtlas);
    gTargetsDirty = false;
}

static void updateDepthRange()
{
    gA = float(Z_FAR + Z_NEAR) / float(Z_FAR - Z_NEAR);
    gB = -2.0f * float(Z_FAR) * float(Z_NEAR) / float(Z_FAR - Z_NEAR);
}

// set the uniforms that depend on the target / frame
static void setFrameUniforms()
{
    for (int32 i = 0; i < P_MAX; i++)
    {
        glUseProgram(gProg[i].id);
        if (gProg[i].uYSign >= 0) glUniform1f(gProg[i].uYSign, gYSign);
        if (gProg[i].uFade >= 0) glUniform1f(gProg[i].uFade, gFade);
        if (gProg[i].uProj >= 0) glUniform4f(gProg[i].uProj, gPx, gPy * gYSign, gA, gB);
        if (gProg[i].uFog >= 0) glUniform2f(gProg[i].uFog, float(FOG_START), 8192.0f / float(VIEW_DIST - FOG_START));
    }
    gCurProg = -1;

    // front faces have a positive area in the engine's clip space (isBackface);
    // the y flip for the window mirrors the winding
    glFrontFace(gYSign > 0.0f ? GL_CCW : GL_CW);
}

static void bindTarget(Target* t)
{
    if (t) {
        glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
        gTW = gRW;
        gTH = gRH;
        gYSign = 1.0f;      // textures are kept top row first
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        gTW = gScreenW;
        gTH = gScreenH;
        gYSign = -1.0f;
    }
    gToScreen = (t == NULL);
    gRoomMode = false;
    glViewport(0, 0, gTW, gTH);
    setFrameUniforms();

    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gAtlas);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);

    gVCount = 0;
}

static void unbindTarget()
{
    glDisableVertexAttribArray(2);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glDepthMask(GL_TRUE);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glActiveTexture(GL_TEXTURE0);
    gCurProg = -1;
    gRoomMode = false;
}

// ---- init ---------------------------------------------------------------------

void renderInit()
{
    const char* ext = (const char*)glGetString(GL_EXTENSIONS);
    gDepth24 = ext && strstr(ext, "GL_OES_depth24");

    GLuint vsDyn = compileShader(GL_VERTEX_SHADER, VS_DYN);
    GLuint vsRoom = compileShader(GL_VERTEX_SHADER, VS_ROOM);
    makeProgram(gProg[P_TEX],    vsDyn,  FS_TEX,   false);
    makeProgram(gProg[P_TEX_A],  vsDyn,  FS_TEX_A, false);
    makeProgram(gProg[P_FLAT],   vsDyn,  FS_FLAT,  false);
    makeProgram(gProg[P_MUL],    vsDyn,  FS_MUL,   false);
    makeProgram(gProg[P_GRAY],   vsDyn,  FS_GRAY,  false);
    makeProgram(gProg[P_ROOM],   vsRoom, FS_TEX,   true);
    makeProgram(gProg[P_ROOM_A], vsRoom, FS_TEX_A, true);

    batchInit(gBatch[B_OPAQUE], 16 * 1024);
    batchInit(gBatch[B_ALPHA],   8 * 1024);
    batchInit(gBatch[B_FLAT],    4 * 1024);
    batchInit(gBatch[B_SHADOW],  1 * 1024);
    for (int32 i = B_2D; i < B_MAX; i++) {
        batchInit(gBatch[i], 2 * 1024);
    }

    gPx = E7_FOCAL / (FRAME_WIDTH * 0.5f);
    gPy = E7_FOCAL / (FRAME_HEIGHT * 0.5f);
    updateDepthRange();

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glCullFace(GL_BACK);
    glDepthFunc(GL_LEQUAL);

    gTargetsDirty = true;
    gGLReady = true;
}

static void freeRooms()
{
    for (int32 i = 0; i < gRoomsCount; i++)
    {
        RoomGL &r = gRooms[i];
        if (r.vbo) glDeleteBuffers(1, &r.vbo);
        if (r.ibo) glDeleteBuffers(1, &r.ibo);
        delete[] r.verts;
        delete[] r.anims;
        memset(&r, 0, sizeof(r));
    }
    gRoomsCount = 0;
}

void renderFree()
{
    if (!gGLReady) return;
    freeRooms();
    destroyTargets();
    for (int32 i = 0; i < P_MAX; i++) {
        glDeleteProgram(gProg[i].id);
    }
    if (gAtlas) glDeleteTextures(1, &gAtlas);
    if (gTitleTex) glDeleteTextures(1, &gTitleTex);
    gAtlas = gTitleTex = 0;
    gTitleSrc = NULL;
    for (int32 i = 0; i < B_MAX; i++) {
        delete[] gBatch[i].v;
        delete[] gBatch[i].idx;
    }
    gGLReady = false;
}

void renderSwap() {}

static int32 nextPow2(int32 x)
{
    int32 p = 1;
    while (p < x) p <<= 1;
    return p;
}

// the level palette with the user's gamma applied
static void currentPalette(uint16* pal)
{
    int32 gamma = gSettings.video_gamma << 4;
    if (gamma) {
        palGamma(level.palette, pal, gamma);
    } else {
        memcpy(pal, level.palette, 256 * sizeof(uint16));
    }
}

// bilinear filtering of the 3D textures (the 2D UI stays nearest: sharp font)
static bool gTexLinear;

static void atlasFilter(bool linear)
{
    if (!gAtlas) return;
    glBindTexture(GL_TEXTURE_2D, gAtlas);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
}

void e7_gl_set_tex_filter(int on)
{
    gTexLinear = (on != 0);
    if (gGLReady) atlasFilter(gTexLinear);
}

static void buildAtlas()
{
    int32 count = X_CLAMP(level.tilesCount, 1, 64);

    // tiles stacked in columns of up to 8 (2048 px)
    gAtlasRows = X_MIN(count, 8);
    int32 cols = (count + gAtlasRows - 1) / gAtlasRows;
    gAtlasH = nextPow2(gAtlasRows * 256);
    gAtlasW = nextPow2(cols * 256);
    gAtlasRows = gAtlasH / 256;

    uint16 pal[256];
    currentPalette(pal);

    // BGR555 -> RGBA5551, index 0 is transparent
    uint16 conv[256];
    for (int32 i = 0; i < 256; i++)
    {
        uint32 c = pal[i];
        uint32 r = c & 31;
        uint32 g = (c >> 5) & 31;
        uint32 b = (c >> 10) & 31;
        conv[i] = uint16((r << 11) | (g << 6) | (b << 1) | (i ? 1 : 0));
        gPalRGB[i][0] = r / 31.0f;
        gPalRGB[i][1] = g / 31.0f;
        gPalRGB[i][2] = b / 31.0f;
    }

    if (!gAtlas) glGenTextures(1, &gAtlas);
    glBindTexture(GL_TEXTURE_2D, gAtlas);
    setTexParams(gTexLinear ? GL_LINEAR : GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, gAtlasW, gAtlasH, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, NULL);

    uint16* tmp = new uint16[256 * 256];
    for (int32 i = 0; i < count && i < level.tilesCount; i++)
    {
        gTileX[i] = int16((i / gAtlasRows) * 256);
        gTileY[i] = int16((i % gAtlasRows) * 256);
        const uint8* src = level.tiles + i * 256 * 256;
        for (int32 j = 0; j < 256 * 256; j++) {
            uint32 idx = src[j];
            if (!idx) {
                // transparent texel: borrow an opaque neighbour's colour (alpha stays 0)
                // so bilinear filtering doesn't pull dark fringes into cut-out edges
                int32 x = j & 255, y = j >> 8;
                if (x > 0 && src[j - 1]) idx = src[j - 1];
                else if (x < 255 && src[j + 1]) idx = src[j + 1];
                else if (y > 0 && src[j - 256]) idx = src[j - 256];
                else if (y < 255 && src[j + 256]) idx = src[j + 256];
                tmp[j] = idx ? uint16(conv[idx] & ~1) : conv[0];
            } else {
                tmp[j] = conv[idx];
            }
        }
        glTexSubImage2D(GL_TEXTURE_2D, 0, gTileX[i], gTileY[i], 256, 256, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, tmp);
    }
    delete[] tmp;

    for (int32 p = 0; p < P_MAX; p++)
    {
        if (p == P_FLAT || p == P_MUL || p == P_GRAY) continue;
        glUseProgram(gProg[p].id);
        glUniform2f(gProg[p].uUVScale, 0.5f / gAtlasW, 0.5f / gAtlasH);
    }
    gCurProg = -1;

    gAtlasGamma = gSettings.video_gamma;
    gTitleSrc = NULL; // reconvert with the new palette
}

// brightness of every lightmap row, measured on the palette
static void buildShades()
{
    for (int32 row = 0; row < 32; row++)
    {
        int32 a = 0, b = 0;
        const uint8* lm = gLightmap + row * 256;
        for (int32 i = 1; i < 256; i++)
        {
            uint32 c0 = level.palette[i];
            uint32 c1 = level.palette[lm[i]];
            a += (c0 & 31) + ((c0 >> 5) & 31) + ((c0 >> 10) & 31);
            b += (c1 & 31) + ((c1 >> 5) & 31) + ((c1 >> 10) & 31);
        }
        gShade[row] = a ? float(b) / float(a) : 1.0f;
        if (gShade[row] > 1.9f) gShade[row] = 1.9f;

        gRowColor[0][row] = packColor(gShade[row], gShade[row], gShade[row]);
        gRowColor[1][row] = packColor(gShade[row] * WATER_TINT[0], gShade[row] * WATER_TINT[1], gShade[row] * WATER_TINT[2]);
    }

    for (int32 p = P_ROOM; p <= P_ROOM_A; p++)
    {
        glUseProgram(gProg[p].id);
        glUniform1fv(gProg[p].uShade, 32, gShade);
    }
    gCurProg = -1;
}

static X_INLINE void texUV(const Texture &tex, int16* u, int16* v)
{
    int32 tile = int32((const uint8*)tex.tile - level.tiles) >> 16;
    int32 ox = gTileX[tile & 63] * 2 + 1;
    int32 oy = gTileY[tile & 63] * 2 + 1;
    uint32 uv01 = tex.uv01;
    uint32 uv23 = tex.uv23;
    u[0] = int16(ox + ((uv01 >> 24) << 1));
    v[0] = int16(oy + (((uv01 >> 8) & 0xFF) << 1));
    u[1] = int16(ox + (((uv01 >> 16) & 0xFF) << 1));
    v[1] = int16(oy + ((uv01 & 0xFF) << 1));
    u[2] = int16(ox + ((uv23 >> 24) << 1));
    v[2] = int16(oy + (((uv23 >> 8) & 0xFF) << 1));
    u[3] = int16(ox + (((uv23 >> 16) & 0xFF) << 1));
    v[3] = int16(oy + ((uv23 & 0xFF) << 1));
}

static void buildAnimList()
{
    memset(gIsAnim, 0, sizeof(gIsAnim));
    gAnimTexCount = 0;

    const uint16* data = level.animTexData;
    if (!data) return;

    int32 ranges = *data++;
    for (int32 i = 0; i < ranges; i++)
    {
        int32 count = *data++;
        for (int32 j = 0; j <= count; j++)
        {
            uint16 t = *data++;
            if (t < MAX_TEXTURES && !gIsAnim[t])
            {
                gIsAnim[t] = true;
                gAnimTex[gAnimTexCount] = t;
                gAnimSnapshot[gAnimTexCount] = level.textures[t];
                gAnimTexCount++;
            }
        }
    }
}

static void buildRoom(int32 index)
{
    RoomGL &r = gRooms[index];
    memset(&r, 0, sizeof(r));

    const Room* room = rooms + index;
    const RoomInfo* info = room->info;
    const uint32* src = (const uint32*)room->data.vertices;

    int32 faces = info->quadsCount + info->trianglesCount;
    if (!faces || !info->verticesCount) return;

    int32 maxV = info->quadsCount * 4 + info->trianglesCount * 3;
    RV* verts = new RV[maxV];
    uint16* idxO = new uint16[info->quadsCount * 6 + info->trianglesCount * 3];
    uint16* idxA = new uint16[info->quadsCount * 6 + info->trianglesCount * 3];
    AnimFace* anims = new AnimFace[faces];
    int32 vc = 0, oc = 0, ac = 0, anc = 0;

    for (int32 pass = 0; pass < 2; pass++)
    {
        int32 count = pass ? info->trianglesCount : info->quadsCount;
        int32 last = 0;

        for (int32 i = 0; i < count; i++)
        {
            int32 vi[4];
            uint32 flags;
            int32 n;

            if (pass == 0)
            {
                const RoomQuad* q = room->data.quads + i;
                vi[0] = last + q->indices[0];
                vi[1] = vi[0] + q->indices[1];
                vi[2] = vi[1] + q->indices[2];
                vi[3] = vi[2] + q->indices[3];
                last = vi[3];
                flags = q->flags;
                n = 4;
            } else {
                const RoomTriangle* t = room->data.triangles + i;
                vi[0] = t->indices[0];
                vi[1] = t->indices[1];
                vi[2] = t->indices[2];
                vi[3] = 0;
                flags = t->flags;
                n = 3;
            }

            uint32 type = (flags >> FACE_TYPE_SHIFT) & 3;
            if (type == FT_F || type == FT_SHADOW)
            {
                r.hasFlat = true;
                continue;
            }

            int32 texIndex = flags & 0x3FFF;
            int16 u[4], v[4];
            texUV(level.textures[texIndex], u, v);

            if (gIsAnim[texIndex])
            {
                anims[anc].first = vc;
                anims[anc].tex = uint16(texIndex);
                anims[anc].count = uint16(n);
                anc++;
            }

            int32 base = vc;
            for (int32 j = 0; j < n; j++)
            {
                RV &rv = verts[vc++];
                int32 k = X_CLAMP(vi[j], 0, info->verticesCount - 1);
                rv.xyzg = src[k];
                rv.u = u[j];
                rv.v = v[j];
                rv.rnd = uint8(gRandTable[k & (MAX_RAND_TABLE - 1)] & 31);
                rv.pad[0] = rv.pad[1] = rv.pad[2] = 0;
            }

            uint16* dst = (type == FT_FTA) ? idxA : idxO;
            int32 &c = (type == FT_FTA) ? ac : oc;
            dst[c++] = uint16(base); dst[c++] = uint16(base + 1); dst[c++] = uint16(base + 2);
            if (n == 4) {
                dst[c++] = uint16(base); dst[c++] = uint16(base + 2); dst[c++] = uint16(base + 3);
            }
        }
    }

    if (vc)
    {
        glGenBuffers(1, &r.vbo);
        glBindBuffer(GL_ARRAY_BUFFER, r.vbo);
        glBufferData(GL_ARRAY_BUFFER, vc * sizeof(RV), verts, anc ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW);

        memcpy(idxO + oc, idxA, ac * sizeof(uint16));
        glGenBuffers(1, &r.ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, r.ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (oc + ac) * sizeof(uint16), idxO, GL_STATIC_DRAW);
    }

    r.opaqueCount = oc;
    r.alphaCount = ac;
    r.animVer = gAnimVer;

    if (anc) {
        r.verts = verts;
        r.anims = anims;
        r.animCount = anc;
    } else {
        delete[] verts;
        delete[] anims;
    }
    delete[] idxO;
    delete[] idxA;
}

void renderLevelInit()
{
    if (!gGLReady) return;

    freeRooms();
    buildAtlas();
    buildShades();
    buildAnimList();

    gRoomsCount = X_MIN(level.roomsCount, MAX_ROOMS);
    for (int32 i = 0; i < gRoomsCount; i++) {
        buildRoom(i);
    }

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    gBgValid = false;
}

void renderLevelFree() {}

void e7_gl_set_palette(const uint16* palette)
{
    // the palette itself is baked into the atlas (rebuilt when the gamma changes);
    // fades are applied as an offset in the shaders (gBrightness)
    (void)palette;
}

// ---- frame --------------------------------------------------------------------

// draw distance (units; 1024 = one sector): far clip, fog and the depth range
int32 gViewDist = 10 << 10;

void e7_gl_set_view_dist(int dist)
{
    if (dist == gViewDist) return;
    gViewDist = dist;
    updateDepthRange();     // the uniforms follow on the next bindTarget
}

void e7_gl_set_size(int w, int h)
{
    if (w != gWantW || h != gWantH) {
        gWantW = w;
        gWantH = h;
        gTargetsDirty = true;
    }
}

void e7_gl_set_offscreen(int on)
{
    if (bool(on) != gOffscreen) {
        gOffscreen = (on != 0);
        gTargetsDirty = true;
    }
}

void e7_gl_set_screen(int w, int h)
{
    if (w != gScreenW || h != gScreenH) {
        gScreenW = w;
        gScreenH = h;
        gTargetsDirty = true;
    }
}

static void checkAnimTextures()
{
    for (int32 i = 0; i < gAnimTexCount; i++)
    {
        const Texture &t = level.textures[gAnimTex[i]];
        if (memcmp(&t, gAnimSnapshot + i, sizeof(Texture)))
        {
            for (int32 j = 0; j < gAnimTexCount; j++) {
                gAnimSnapshot[j] = level.textures[gAnimTex[j]];
            }
            gAnimVer++;
            return;
        }
    }
}

static void prepareFrame()
{
    if (gTargetsDirty) {
        createTargets();
    }

    if (gAtlas && gAtlasGamma != gSettings.video_gamma) {
        buildAtlas();
    }

    gFade = float(gBrightness >> 2) / 31.0f;

    checkAnimTextures();
}

void e7_gl_begin()
{
    if (!gGLReady) return;
    prepareFrame();
    bindTarget(gDirect ? NULL : &gMain);
}

void e7_gl_end()
{
    if (!gGLReady) return;
    unbindTarget();
}

unsigned int e7_gl_texture()
{
    return gMain.color;
}

int e7_gl_direct()
{
    return gDirect ? 1 : 0;
}

// a one-off picture of the current frame (menu backdrop)
unsigned int e7_gl_snapshot()
{
    if (!gGLReady) return 0;
    prepareFrame();
    bindTarget(&gSnap);
    e7_draw_frame();
    unbindTarget();
    return gSnap.color;
}

// ---- engine render API ------------------------------------------------------

void setViewport(const RectMinMax &vp)
{
    viewport = vp;
}

void setPaletteIndex(int32 index)
{
    gWater = index ? 1 : 0;
}

void clear()
{
    // the target is cleared when bound
}

static X_INLINE void projectVertex(GV* r, int32 x, int32 y, int32 z, int32 g13)
{
    uint32 clip = 0;

    if (z <= Z_NEAR) {
        clip = CLIP_NEAR;
    } else if (z >= VIEW_DIST) {
        clip = CLIP_FAR;
    }

    if (z > FOG_START) {
        g13 += (z - FOG_START) * 8192 / (VIEW_DIST - FOG_START);
    }
    g13 = X_CLAMP(g13, 0, 8191);

    float fz = float(z);
    r->x = float(x) * gPx;
    r->y = float(y) * gPy;
    r->z = fz * gA + gB;
    r->w = fz;
    r->g = uint8(g13 >> 8);
    r->clip = uint8(clip);
}

// homogeneous 2D orientation: true for back faces (valid for vertices behind the camera too)
static X_INLINE bool isBackface(const GV* a, const GV* b, const GV* c)
{
    float d = a->x * (b->y * c->w - c->y * b->w)
            - a->y * (b->x * c->w - c->x * b->w)
            + a->w * (b->x * c->y - c->x * b->y);
    return d <= 0.0f;
}

static X_INLINE void setPos(EV* e, const GV* v)
{
    e->x = v->x;
    e->y = v->y;
    e->z = v->z;
    e->w = v->w;
}

static X_INLINE uint32 flatColor(int32 index, int32 row)
{
    float s = gShade[row];
    const float* tint = gWater ? WATER_TINT : NULL;
    float r = gPalRGB[index][0] * s;
    float g = gPalRGB[index][1] * s;
    float b = gPalRGB[index][2] * s;
    if (tint) { r *= tint[0]; g *= tint[1]; b *= tint[2]; }
    return packColor(r, g, b);
}

static X_INLINE void emitFace(uint32 flags, const GV* v0, const GV* v1, const GV* v2, const GV* v3)
{
    uint32 type = (flags >> FACE_TYPE_SHIFT) & 3;
    PROF(gPf.meshTris += v3 ? 2 : 1);
    PROF(gPf.fillMesh += profFillGV(v0, v1, v2, v3));

    if (type == FT_F)
    {
        EV* e = v3 ? batchQuad(gBatch[B_FLAT]) : batchTri(gBatch[B_FLAT]);
        if (!e) return;
        int32 c = flags & 0xFF;
        setPos(e + 0, v0); e[0].color = flatColor(c, v0->g);
        setPos(e + 1, v1); e[1].color = flatColor(c, v1->g);
        setPos(e + 2, v2); e[2].color = flatColor(c, v2->g);
        if (v3) {
            setPos(e + 3, v3); e[3].color = flatColor(c, v3->g);
        }
        return;
    }

    if (type == FT_SHADOW)
    {
        EV* e = v3 ? batchQuad(gBatch[B_SHADOW]) : batchTri(gBatch[B_SHADOW]);
        if (!e) return;
        uint32 c = gRowColor[0][SHADOW_ROW];
        setPos(e + 0, v0); e[0].color = c;
        setPos(e + 1, v1); e[1].color = c;
        setPos(e + 2, v2); e[2].color = c;
        if (v3) {
            setPos(e + 3, v3); e[3].color = c;
        }
        return;
    }

    Batch &b = gBatch[(type == FT_FTA) ? B_ALPHA : B_OPAQUE];
    EV* e = v3 ? batchQuad(b) : batchTri(b);
    if (!e) return;

    int16 u[4], v[4];
    texUV(level.textures[flags & 0x3FFF], u, v);

    const uint32* rc = gRowColor[gWater];

    setPos(e + 0, v0); e[0].u = u[0]; e[0].v = v[0]; e[0].color = rc[v0->g];
    setPos(e + 1, v1); e[1].u = u[1]; e[1].v = v[1]; e[1].color = rc[v1->g];
    setPos(e + 2, v2); e[2].u = u[2]; e[2].v = v[2]; e[2].color = rc[v2->g];
    if (v3) {
        setPos(e + 3, v3); e[3].u = u[3]; e[3].v = v[3]; e[3].color = rc[v3->g];
    }
}

// flat coloured room faces (rare): CPU path
static void renderRoomFlat(Room* room)
{
    int32 vCount = room->info->verticesCount;
    if (gVCount + vCount > MAX_GV)
        return;

    GV* res = gV + gVCount;
    const uint32* vertices = (const uint32*)room->data.vertices;
    const Matrix &m = matrixGet();

    for (int32 i = 0; i < vCount; i++)
    {
        uint32 value = vertices[i];
        int32 vx = (value & (0xFF)) << 8;
        int32 vy = (value & (0xFF << 8));
        int32 vz = (value & (0xFF << 16)) >> 8;
        int32 vg = (value >> 24) << 5;

        int32 x = DP43(m.e00, m.e01, m.e02, m.e03, vx, vy, vz) >> FIXED_SHIFT;
        int32 y = DP43(m.e10, m.e11, m.e12, m.e13, vx, vy, vz) >> FIXED_SHIFT;
        int32 z = DP43(m.e20, m.e21, m.e22, m.e23, vx, vy, vz) >> FIXED_SHIFT;

        projectVertex(res + i, x, y, z, vg);
    }

    const RoomQuad* q = room->data.quads;
    const GV* v3 = res;
    for (int32 i = 0; i < room->info->quadsCount; i++, q++)
    {
        const GV* v0 = v3 + q->indices[0];
        const GV* v1 = v0 + q->indices[1];
        const GV* v2 = v1 + q->indices[2];
        v3 = v2 + q->indices[3];
        if (((q->flags >> FACE_TYPE_SHIFT) & 3) != FT_F) continue;
        if (v0->clip & v1->clip & v2->clip & v3->clip & CLIP_DISCARD) continue;
        if (isBackface(v0, v1, v2)) continue;
        emitFace(q->flags, v0, v1, v2, v3);
    }

    const RoomTriangle* t = room->data.triangles;
    for (int32 i = 0; i < room->info->trianglesCount; i++, t++)
    {
        if (((t->flags >> FACE_TYPE_SHIFT) & 3) != FT_F) continue;
        const GV* v0 = res + t->indices[0];
        const GV* v1 = res + t->indices[1];
        const GV* v2 = res + t->indices[2];
        if (v0->clip & v1->clip & v2->clip & CLIP_DISCARD) continue;
        if (isBackface(v0, v1, v2)) continue;
        emitFace(t->flags, v0, v1, v2, NULL);
    }

    gVCount += vCount;
}

static void updateRoomAnims(RoomGL &r)
{
    for (int32 i = 0; i < r.animCount; i++)
    {
        const AnimFace &a = r.anims[i];
        int16 u[4], v[4];
        texUV(level.textures[a.tex], u, v);
        for (int32 j = 0; j < a.count; j++)
        {
            r.verts[a.first + j].u = u[j];
            r.verts[a.first + j].v = v[j];
        }
    }
    glBindBuffer(GL_ARRAY_BUFFER, r.vbo);
    // the animated faces are spread over the room: one upload of the whole range is cheaper than many
    int32 first = r.anims[0].first;
    const AnimFace &lastFace = r.anims[r.animCount - 1];
    int32 end = lastFace.first + lastFace.count;
    glBufferSubData(GL_ARRAY_BUFFER, first * sizeof(RV), (end - first) * sizeof(RV), r.verts + first);
    PROF(gPf.patchBytes += (end - first) * sizeof(RV));
    r.animVer = gAnimVer;
}

void renderRoom(Room* room)
{
    int32 index = int32(room - rooms);
    if (index < 0 || index >= gRoomsCount)
        return;

    RoomGL &r = gRooms[index];

    if (r.vbo && (r.opaqueCount || r.alphaCount))
    {
        if (r.animCount && r.animVer != gAnimVer) {
            updateRoomAnims(r);
        }

        // room -> view matrix (fixed point 1.14)
        const Matrix &m = matrixGet();
        const float k = 1.0f / float(1 << FIXED_SHIFT);
        float mat[16] = {
            m.e00 * k, m.e10 * k, m.e20 * k, 0.0f,
            m.e01 * k, m.e11 * k, m.e21 * k, 0.0f,
            m.e02 * k, m.e12 * k, m.e22 * k, 0.0f,
            float(m.e03 << MATRIX_FIXED_SHIFT) * k, float(m.e13 << MATRIX_FIXED_SHIFT) * k, float(m.e23 << MATRIX_FIXED_SHIFT) * k, 1.0f
        };

        bool water = ROOM_FLAG_WATER(room->info->flags);
        const float* tint = water ? WATER_TINT : NULL;
        float caustic = water ? float(gCausticsFrame & 31) : -1.0f;

        // the portal rectangle as scissor (2 px margin in the virtual space)
        float sx = float(gTW) / FRAME_WIDTH;
        float sy = float(gTH) / FRAME_HEIGHT;
        int32 x0 = int32((viewport.x0 - 2) * sx);
        int32 x1 = int32((viewport.x1 + 2) * sx + 0.99f);
        int32 y0 = int32((viewport.y0 - 2) * sy);
        int32 y1 = int32((viewport.y1 + 2) * sy + 0.99f);
        x0 = X_CLAMP(x0, 0, gTW); x1 = X_CLAMP(x1, 0, gTW);
        y0 = X_CLAMP(y0, 0, gTH); y1 = X_CLAMP(y1, 0, gTH);
        if (x1 <= x0 || y1 <= y0)
            return;
        enterRoomMode();
        if (gToScreen) {
            glScissor(x0, gTH - y1, x1 - x0, y1 - y0);
        } else {
            glScissor(x0, y0, x1 - x0, y1 - y0);
        }

    #ifdef E7_PROFILE
        {
            gPf.rooms++;
            gPf.roomTris += (r.opaqueCount + r.alphaCount) / 3;
            // the room's faces, transformed on the CPU only to measure the fill
            const RoomInfo* info = room->info;
            const uint32* src = (const uint32*)room->data.vertices;
            gPf.roomVerts += info->verticesCount;
            float* vx = new float[info->verticesCount * 3];
            for (int32 i = 0; i < info->verticesCount; i++)
            {
                uint32 value = src[i];
                float px = float((value & 0xFF) << 8), py = float(value & 0xFF00), pz = float((value >> 8) & 0xFF00);
                vx[i * 3 + 0] = (mat[0] * px + mat[4] * py + mat[8] * pz + mat[12]) * gPx;
                vx[i * 3 + 1] = (mat[1] * px + mat[5] * py + mat[9] * pz + mat[13]) * gPy;
                vx[i * 3 + 2] = (mat[2] * px + mat[6] * py + mat[10] * pz + mat[14]);
            }
            float rx0 = float((viewport.x0 - 2) * 2), rx1 = float((viewport.x1 + 2) * 2);
            float ry0 = float((viewport.y0 - 2) * 2), ry1 = float((viewport.y1 + 2) * 2);
            rx0 = X_MAX(rx0, 0.0f); ry0 = X_MAX(ry0, 0.0f); rx1 = X_MIN(rx1, 640.0f); ry1 = X_MIN(ry1, 360.0f);
            for (int32 pass = 0; pass < 2; pass++)
            {
                int32 count = pass ? info->trianglesCount : info->quadsCount;
                int32 last = 0;
                for (int32 i = 0; i < count; i++)
                {
                    int32 vi[4], n;
                    uint32 flags;
                    if (!pass) {
                        const RoomQuad* q = room->data.quads + i;
                        vi[0] = last + q->indices[0]; vi[1] = vi[0] + q->indices[1];
                        vi[2] = vi[1] + q->indices[2]; vi[3] = vi[2] + q->indices[3];
                        last = vi[3]; flags = q->flags; n = 4;
                    } else {
                        const RoomTriangle* t = room->data.triangles + i;
                        vi[0] = t->indices[0]; vi[1] = t->indices[1]; vi[2] = t->indices[2];
                        flags = t->flags; n = 3;
                    }
                    float p[4][3];
                    for (int32 j = 0; j < n; j++) {
                        int32 k = X_CLAMP(vi[j], 0, info->verticesCount - 1);
                        p[j][0] = vx[k * 3]; p[j][1] = vx[k * 3 + 1]; p[j][2] = vx[k * 3 + 2];
                    }
                    // back face (same test as the GPU's)
                    float d = p[0][0] * (p[1][1] * p[2][2] - p[2][1] * p[1][2])
                            - p[0][1] * (p[1][0] * p[2][2] - p[2][0] * p[1][2])
                            + p[0][2] * (p[1][0] * p[2][1] - p[2][0] * p[1][1]);
                    if (d <= 0.0f) continue;
                    gPf.fillRoom += profFill(p, n, rx0, ry0, rx1, ry1);
                }
            }
            delete[] vx;
        }
    #endif
        glBindBuffer(GL_ARRAY_BUFFER, r.vbo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, r.ibo);
        glVertexAttribPointer(0, 4, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(RV), (const void*)0);
        glVertexAttribPointer(1, 2, GL_SHORT, GL_FALSE, sizeof(RV), (const void*)4);
        glVertexAttribPointer(2, 1, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(RV), (const void*)8);

        for (int32 pass = 0; pass < 2; pass++)
        {
            int32 count = pass ? r.alphaCount : r.opaqueCount;
            if (!count) continue;
            int32 p = pass ? P_ROOM_A : P_ROOM;
            useProg(p);
            Prog &pr = gProg[p];
            glUniformMatrix4fv(pr.uModel, 1, GL_FALSE, mat);
            if (pr.lastTint != tint) {
                pr.lastTint = tint;
                if (tint) {
                    glUniform3f(pr.uTint, tint[0], tint[1], tint[2]);
                } else {
                    glUniform3f(pr.uTint, 1.0f, 1.0f, 1.0f);
                }
            }
            if (pr.lastCaustic != caustic) {
                pr.lastCaustic = caustic;
                glUniform1f(pr.uCaustic, caustic);
            }
            glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, (const void*)(pass ? r.opaqueCount * sizeof(uint16) : 0));
            PROF(gPf.draws++);
        }
    }

    if (r.hasFlat) {
        renderRoomFlat(room);
    }
}

static void transformMesh(const MeshVertex* vertices, int32 count, int32 intensity)
{
    GV* res = gV + gVCount;
    const Matrix &m = matrixGet();

    int32 vg = X_CLAMP(intensity + gLightAmbient, 0, 8191);

    for (int32 i = 0; i < count; i++)
    {
        int32 vx = vertices[i].x << 2;
        int32 vy = vertices[i].y << 2;
        int32 vz = vertices[i].z << 2;

        int32 x = DP43(m.e00, m.e01, m.e02, m.e03, vx, vy, vz) >> FIXED_SHIFT;
        int32 y = DP43(m.e10, m.e11, m.e12, m.e13, vx, vy, vz) >> FIXED_SHIFT;
        int32 z = DP43(m.e20, m.e21, m.e22, m.e23, vx, vy, vz) >> FIXED_SHIFT;

        projectVertex(res + i, x, y, z, vg);
    }
}

static void addMeshQuads(const MeshQuad* q, int32 count)
{
    const GV* v3 = gV + gVCount;
    for (int32 i = 0; i < count; i++, q++)
    {
        const GV* v0 = v3 + q->indices[0];
        const GV* v1 = v0 + q->indices[1];
        const GV* v2 = v1 + q->indices[2];
        v3 = v2 + q->indices[3];

        if (v0->clip & v1->clip & v2->clip & v3->clip & CLIP_DISCARD)
            continue;
        if (isBackface(v0, v1, v2)) {
            PROF(gPf.meshCulled++);
            continue;
        }

        emitFace(q->flags, v0, v1, v2, v3);
    }
}

static void addMeshTriangles(const MeshTriangle* t, int32 count)
{
    const GV* v2 = gV + gVCount;
    for (int32 i = 0; i < count; i++, t++)
    {
        const GV* v0 = v2 + t->indices[0];
        const GV* v1 = v0 + t->indices[1];
        v2 = v1 + t->indices[3];

        if (v0->clip & v1->clip & v2->clip & CLIP_DISCARD)
            continue;
        if (isBackface(v0, v1, v2)) {
            PROF(gPf.meshCulled++);
            continue;
        }

        emitFace(t->flags, v0, v1, v2, NULL);
    }
}

void renderMesh(const Mesh* mesh)
{
    int32 vCount = mesh->vCount;
    if (vCount <= 0)
        return;

    if (gVCount + vCount > MAX_GV)
        return;

    const uint8* ptr = (uint8*)mesh + sizeof(Mesh);

    const MeshQuad* quads = (const MeshQuad*)ptr;
    ptr += mesh->rCount * sizeof(MeshQuad);

    const MeshTriangle* triangles = (const MeshTriangle*)ptr;
    ptr += mesh->tCount * sizeof(MeshTriangle);

    const MeshVertex* vertices = (const MeshVertex*)ptr;

    transformMesh(vertices, vCount, mesh->intensity);
    PROF(gPf.meshes++);
    PROF(gPf.meshVerts += vCount);

    if (mesh->rCount > 0) addMeshQuads(quads, mesh->rCount);
    if (mesh->tCount > 0) addMeshTriangles(triangles, mesh->tCount);

    gVCount += vCount;
}

void renderShadow(int32 x, int32 z, int32 sx, int32 sz)
{
    if (gVCount + 8 > MAX_GV)
        return;

    x >>= MESH_SHIFT;
    z >>= MESH_SHIFT;
    sx >>= MESH_SHIFT;
    sz >>= MESH_SHIFT;

    int16 xns1 = x - sx;
    int16 xps1 = x + sx;
    int16 xns2 = xns1 - sx;
    int16 xps2 = xps1 + sx;

    int16 zns1 = z - sz;
    int16 zps1 = z + sz;
    int16 zns2 = zns1 - sz;
    int16 zps2 = zps1 + sz;

    MeshVertex v[8];
    v[0].x = xns1; v[0].y = 0; v[0].z = zps2;
    v[1].x = xps1; v[1].y = 0; v[1].z = zps2;
    v[2].x = xps2; v[2].y = 0; v[2].z = zps1;
    v[3].x = xps2; v[3].y = 0; v[3].z = zns1;
    v[4].x = xps1; v[4].y = 0; v[4].z = zns2;
    v[5].x = xns1; v[5].y = 0; v[5].z = zns2;
    v[6].x = xns2; v[6].y = 0; v[6].z = zns1;
    v[7].x = xns2; v[7].y = 0; v[7].z = zps1;

    transformMesh(v, 8, 0);

    const GV* p = gV + gVCount;
    static const int8 quads[3][4] = { {0, 1, 2, 7}, {7, 2, 3, 6}, {6, 3, 4, 5} };
    for (int32 i = 0; i < 3; i++)
    {
        const GV* v0 = p + quads[i][0];
        const GV* v1 = p + quads[i][1];
        const GV* v2 = p + quads[i][2];
        const GV* v3 = p + quads[i][3];
        if (v0->clip & v1->clip & v2->clip & v3->clip & CLIP_DISCARD)
            continue;
        if (isBackface(v0, v1, v2)) {
            PROF(gPf.meshCulled++);
            continue;
        }
        emitFace(FT_SHADOW << FACE_TYPE_SHIFT, v0, v1, v2, v3);
    }

    gVCount += 8;
}

static X_INLINE void spriteUV(EV* e, const Sprite* sprite)
{
    uint32 uwvh = sprite->uwvh;
    int32 tile = int32((const uint8*)sprite->tile - level.tiles) >> 16;
    int32 u0 = (gTileX[tile & 63] + (uwvh >> 24)) * 2;
    int32 v0 = (gTileY[tile & 63] + ((uwvh >> 8) & 0xFF)) * 2;
    int32 u1 = u0 + ((uwvh >> 16) & 0xFF) * 2;
    int32 v1 = v0 + (uwvh & 0xFF) * 2;
    // TL, TR, BR, BL
    e[0].u = int16(u0); e[0].v = int16(v0);
    e[1].u = int16(u1); e[1].v = int16(v0);
    e[2].u = int16(u1); e[2].v = int16(v1);
    e[3].u = int16(u0); e[3].v = int16(v1);
}

void renderSprite(int32 vx, int32 vy, int32 vz, int32 vg, int32 index)
{
    const Matrix &m = matrixGet();

    vx -= gCameraViewPos.x;
    vy -= gCameraViewPos.y;
    vz -= gCameraViewPos.z;

    int32 z = DP33(m.e20, m.e21, m.e22, vx, vy, vz);

    if (z < VIEW_MIN_F || z >= VIEW_MAX_F)
        return;

    int32 x = DP33(m.e00, m.e01, m.e02, vx, vy, vz) >> FIXED_SHIFT;
    int32 y = DP33(m.e10, m.e11, m.e12, vx, vy, vz) >> FIXED_SHIFT;
    z >>= FIXED_SHIFT;

    const Sprite* sprite = level.sprites + index;

    float l = float(x + sprite->l);
    float r = float(x + sprite->r);
    float t = float(y + sprite->t);
    float b = float(y + sprite->b);

    // portal / screen rejection
    {
        float k = E7_FOCAL / float(z);
        int32 sl = int32(l * k) + (FRAME_WIDTH >> 1);
        int32 sr = int32(r * k) + (FRAME_WIDTH >> 1);
        int32 st = int32(t * k) + (FRAME_HEIGHT >> 1);
        int32 sb = int32(b * k) + (FRAME_HEIGHT >> 1);
        if (sl >= viewport.x1 + 2 || sr < viewport.x0 - 2 || st >= viewport.y1 + 2 || sb < viewport.y0 - 2)
            return;
    }

    if (z > FOG_START) {
        vg += (z - FOG_START) * 8192 / (VIEW_DIST - FOG_START);
    }
    vg = X_CLAMP(vg, 0, 8191) >> 8;

    EV* e = batchQuad(gBatch[B_ALPHA]);
    if (!e) return;

    // draw a bit in front of its real depth (as the GBA renderer does) so it does not cut into walls
    float zd = float(X_MAX(z - 128, Z_NEAR + 1));
    float zc = (zd * gA + gB) * (float(z) / zd);
    float w = float(z);

    l *= gPx; r *= gPx;
    t *= gPy; b *= gPy;

    e[0].x = l; e[0].y = t;
    e[1].x = r; e[1].y = t;
    e[2].x = r; e[2].y = b;
    e[3].x = l; e[3].y = b;
    PROF(gPf.sprites++);
    #ifdef E7_PROFILE
    {
        float sp[4][3] = { { l, t, w }, { r, t, w }, { r, b, w }, { l, b, w } };
        gPf.fillSprite += profFill(sp, 4, 0, 0, 640, 360);
    }
    #endif
    uint32 c = gRowColor[gWater][vg];
    for (int32 i = 0; i < 4; i++)
    {
        e[i].z = zc;
        e[i].w = w;
        e[i].color = c;
    }
    spriteUV(e, sprite);
}

// ---- 2D (virtual FRAME_WIDTH x FRAME_HEIGHT space) ---------------------------

static X_INLINE Batch& batch2D(int32 z, int32 kind)
{
    z = X_CLAMP(z, 0, 3);
    return gBatch[B_2D + z * 3 + kind];
}

static X_INLINE void rect2D(EV* e, float x0, float y0, float x1, float y1)
{
    PROF(gPf.quads2D++);
    PROF(gPf.fill2D += (x1 - x0) * (y1 - y0) * 4.0f);
    const float sx = 2.0f / FRAME_WIDTH;
    const float sy = 2.0f / FRAME_HEIGHT;
    x0 = x0 * sx - 1.0f; x1 = x1 * sx - 1.0f;
    y0 = y0 * sy - 1.0f; y1 = y1 * sy - 1.0f;
    e[0].x = x0; e[0].y = y0;
    e[1].x = x1; e[1].y = y0;
    e[2].x = x1; e[2].y = y1;
    e[3].x = x0; e[3].y = y1;
    for (int32 i = 0; i < 4; i++)
    {
        e[i].z = 0.0f;
        e[i].w = 1.0f;
    }
}

void renderGlyph(int32 vx, int32 vy, int32 index)
{
    const Sprite* sprite = level.sprites + index;

    int32 l = vx + sprite->l;
    int32 r = vx + sprite->r;
    int32 t = vy + sprite->t;
    int32 b = vy + sprite->b;

    if (l == r || t == b) return;
    if (r < 0 || b < 0) return;
    if (l >= FRAME_WIDTH || t >= FRAME_HEIGHT) return;

    EV* e = batchQuad(batch2D(0, 2));
    if (!e) return;
    rect2D(e, float(l), float(t), float(r), float(b));
    uint32 c = gRowColor[0][ROW_GLYPH];
    for (int32 i = 0; i < 4; i++) {
        e[i].color = c;
    }
    spriteUV(e, sprite);
}

void renderFill(int32 x, int32 y, int32 width, int32 height, int32 shade, int32 z)
{
    EV* e = batchQuad(batch2D(z, 0));
    if (!e) return;
    rect2D(e, float(x), float(y), float(x + width), float(y + height));
    uint32 c = gRowColor[0][X_CLAMP(shade, 0, 31)];
    for (int32 i = 0; i < 4; i++) {
        e[i].color = c;
    }
}

static void renderLine(int32 x, int32 y, int32 width, int32 height, int32 index, int32 z)
{
    EV* e = batchQuad(batch2D(z, 1));
    if (!e) return;
    rect2D(e, float(x), float(y), float(x + width), float(y + height));
    const float* c = gPalRGB[index & 0xFF];
    uint32 color = packColor(c[0], c[1], c[2]);
    for (int32 i = 0; i < 4; i++) {
        e[i].color = color;
    }
}

#define BAR_HEIGHT  5

static const int32 BAR_COLORS[BAR_MAX][5] = {
    {  8, 11,  8,  6, 24 },
    { 32, 41, 32, 19, 21 },
    { 28, 29, 28, 26, 27 },
    { 43, 44, 43, 42, 41 },
};

void renderBorder(int32 x, int32 y, int32 width, int32 height, int32 color1, int32 color2, int32 z)
{
    renderLine(x + 1, y, width - 2, 1, color1, z);
    renderLine(x + 1, y + height - 1, width - 2, 1, color2, z);
    renderLine(x, y, 1, height, color1, z);
    renderLine(x + width - 1, y, 1, height, color2, z);
}

void renderBar(int32 x, int32 y, int32 width, int32 value, BarType type)
{
    int32 ix = x + 1;
    int32 iy = y + 1;
    int32 w = value * width >> 8;

    if (w > 0)
    {
        for (int32 i = 0; i < 5; i++) {
            renderLine(ix, iy++, w, 1, BAR_COLORS[type][i], 0);
        }
    }

    if (w < width) {
        renderFill(x + 1 + w, y + 1, width - w, BAR_HEIGHT, 27, 0);
    }

    renderBorder(x, y, width + 2, BAR_HEIGHT + 2, 19, 17, 0);
}

static void setDynPointers(const EV* e)
{
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(EV), &e->x);
    glVertexAttribPointer(1, 2, GL_SHORT, GL_FALSE, sizeof(EV), &e->u);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(EV), &e->color);
}

static void drawQuadNow(int32 prog, const EV* e)
{
    static const uint16 idx[6] = { 0, 1, 2, 0, 2, 3 };
    leaveRoomMode();
    useProg(prog);
    setDynPointers(e);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, idx);
    PROF(gPf.draws++);
}

void renderBackground(const void* background)
{
    if (!gGLReady || !background) return;

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);

    EV e[4];

    if (background == &gBgMarker)
    {
        if (!gBgValid) return;
        // the frozen game frame, grayed out (the texture is stored top row first)
        rect2D(e, 0, 0, FRAME_WIDTH, FRAME_HEIGHT);
        e[0].u = 0; e[0].v = 0;
        e[1].u = 1; e[1].v = 0;
        e[2].u = 1; e[2].v = 1;
        e[3].u = 0; e[3].v = 1;
        for (int32 i = 0; i < 4; i++) e[i].color = 0xFFFFFFFF;
        glBindTexture(GL_TEXTURE_2D, gBg.color);
        drawQuadNow(P_GRAY, e);
        glBindTexture(GL_TEXTURE_2D, gAtlas);
        return;
    }

    // title screen: 240x160 8-bit picture
    if (!gTitleTex) glGenTextures(1, &gTitleTex);
    glBindTexture(GL_TEXTURE_2D, gTitleTex);
    if (gTitleSrc != background)
    {
        uint16 pal[256];
        currentPalette(pal);
        uint16* tmp = new uint16[240 * 160];
        const uint8* src = (const uint8*)background;
        for (int32 i = 0; i < 240 * 160; i++)
        {
            uint32 c = pal[src[i]];
            uint32 r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
            tmp[i] = uint16((r << 11) | ((g << 1 | g >> 4) << 5) | b);
        }
        setTexParams(GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 256, 256, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, NULL);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 240, 160, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, tmp);
        delete[] tmp;
        gTitleSrc = background;
    }

    // keep its 3:2 shape
    float h = float(FRAME_HEIGHT);
    float w = h * 1.5f;
    float x = (FRAME_WIDTH - w) * 0.5f;
    rect2D(e, x, 0, x + w, h);
    e[0].u = 0;   e[0].v = 0;
    e[1].u = 480; e[1].v = 0;
    e[2].u = 480; e[2].v = 320;
    e[3].u = 0;   e[3].v = 320;
    for (int32 i = 0; i < 4; i++) e[i].color = packColor(1.0f, 1.0f, 1.0f);

    useProg(P_TEX);
    glUniform2f(gProg[P_TEX].uUVScale, 0.5f / 256.0f, 0.5f / 256.0f);
    drawQuadNow(P_TEX, e);
    glUniform2f(gProg[P_TEX].uUVScale, 0.5f / gAtlasW, 0.5f / gAtlasH);

    glBindTexture(GL_TEXTURE_2D, gAtlas);
}

void* copyBackground()
{
    // called while the game updates (no frame in progress): render the world once
    // more into the background texture
    if (gGLReady)
    {
        prepareFrame();
        RectMinMax vp = viewport;
        bindTarget(&gBg);
        setViewport(RectMinMax(0, 0, FRAME_WIDTH, FRAME_HEIGHT));
        e7_draw_world();
        flush_c();
        setViewport(vp);
        unbindTarget();
        gBgValid = true;
    }
    return &gBgMarker;
}

int32 sphereIsVisible_c(int32 sx, int32 sy, int32 sz, int32 r)
{
    Matrix &m = matrixGet();

    if (abs(sx) < r && abs(sy) < r && abs(sz) < r)
        return 1;

    int32 z = DP33(m.e20, m.e21, m.e22, sx, sy, sz) >> FIXED_SHIFT;

    if (z < -r)
        return 0;
    if (z < r)
        return 1;

    int32 x = DP33(m.e00, m.e01, m.e02, sx, sy, sz) >> FIXED_SHIFT;
    int32 y = DP33(m.e10, m.e11, m.e12, sx, sy, sz) >> FIXED_SHIFT;

    float k = E7_FOCAL / float(z);
    int32 px = int32(float(x) * k) + (FRAME_WIDTH / 2);
    int32 py = int32(float(y) * k) + (FRAME_HEIGHT / 2);
    int32 pr = int32(float(r) * k) + 2;

    if (px - pr > viewport.x1 ||
        px + pr < viewport.x0 ||
        py - pr > viewport.y1 ||
        py + pr < viewport.y0) return 0;

    return 1;
}

static void drawBatch(int32 index, int32 prog)
{
    Batch &b = gBatch[index];
    if (b.iCount)
    {
        useProg(prog);
        setDynPointers(b.v);
        glDrawElements(GL_TRIANGLES, b.iCount, GL_UNSIGNED_SHORT, b.idx);
        PROF(gPf.draws++);
        PROF(gPf.streamBytes += b.vCount * sizeof(EV) + b.iCount * sizeof(uint16));
    }
    b.vCount = b.iCount = 0;
}

void flush_c()
{
    gVCount = 0;

    if (!gGLReady) {
        for (int32 i = 0; i < B_MAX; i++) gBatch[i].vCount = gBatch[i].iCount = 0;
        return;
    }

    gRoomMode = true;       // force the full reset
    leaveRoomMode();

    // 3D
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);

    drawBatch(B_OPAQUE, P_TEX);
    drawBatch(B_FLAT, P_FLAT);
    drawBatch(B_ALPHA, P_TEX_A);

    if (gBatch[B_SHADOW].iCount)
    {
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ZERO, GL_SRC_COLOR);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(-2.0f, -16.0f);
        drawBatch(B_SHADOW, P_MUL);
        glDisable(GL_POLYGON_OFFSET_FILL);
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
    }

    // 2D, back to front by layer
    glDisable(GL_DEPTH_TEST);
    if (gTexLinear) atlasFilter(false);
    for (int32 z = 3; z >= 0; z--)
    {
        int32 base = B_2D + z * 3;
        if (gBatch[base + 0].iCount)
        {
            glEnable(GL_BLEND);
            glBlendFunc(GL_ZERO, GL_SRC_COLOR);
            drawBatch(base + 0, P_MUL);
            glDisable(GL_BLEND);
        }
        drawBatch(base + 1, P_FLAT);
        drawBatch(base + 2, P_TEX_A);
    }
    if (gTexLinear) atlasFilter(true);
}
