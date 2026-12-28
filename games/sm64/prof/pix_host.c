/* The game on this PC with real GLES2 (Mesa, no window): writes every nth
 * picture as raw RGB, to compare the E7 renderer with the stock one (pix.sh).
 *   pix <first> <last> <step> <out.raw> */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include "e7_host.h"
#include "host_common.h"
extern int16_t gCurrLevelNum;
static int first, last, step, errors;
static FILE *out;
static int draws;

void e7host_swap_buffers(void) {
    static uint8_t px[640 * 360 * 4];
    if ((int)frame < first || ((int)frame - first) % step) return;
    glReadPixels(0, 0, 640, 360, GL_RGBA, GL_UNSIGNED_BYTE, px);
    for (GLenum e; (e = glGetError()); errors++) fprintf(stderr, "frame %d GL error %x\n", (int)frame, e);
    for (int i = 0; i < 640 * 360; i++) memmove(px + i * 3, px + i * 4, 3);
    fwrite(px, 3, 640 * 360, out);
    printf("%d %d\n", (int)frame, gCurrLevelNum);
}
int main(int argc, char **argv) {
    if (argc < 5) return 2;
    first = atoi(argv[1]); last = atoi(argv[2]); step = atoi(argv[3]);
    out = fopen(argv[4], "wb");
    PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (void *)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay d = gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    EGLConfig c; EGLint n;
    static const EGLint ca[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_NONE };
    static const EGLint sa[] = { EGL_WIDTH, 640, EGL_HEIGHT, 360, EGL_NONE }, xa[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    if (!eglInitialize(d, NULL, NULL) || !eglChooseConfig(d, ca, &c, 1, &n) || !n) { fprintf(stderr, "no EGL\n"); return 1; }
    eglBindAPI(EGL_OPENGL_ES_API);
    EGLSurface s = eglCreatePbufferSurface(d, c, sa);
    EGLContext x = eglCreateContext(d, c, NULL, xa);
    if (!eglMakeCurrent(d, s, s, x)) { fprintf(stderr, "no context\n"); return 1; }
    host_start();
    static char arg0[] = "pix"; static char *gargv[] = { arg0, NULL };
    sm64_init(1, gargv);
    for (frame = 0; (int)frame <= last; frame++) {
        host_before_frame();
        if (touch && frame == 200) { e7_touch_down(1, 100, 250); e7_touch_move(1, 130, 230); e7_touch_down(2, 588, 300); }
        sm64_frame();
    }
    fclose(out);
    (void)draws;
    return errors ? 1 : 0;
}
void e7prof_mark_frame(void) { }
void e7prof_mark_gfx_begin(void) { }
void e7prof_mark_gfx_end(void) { }
void e7prof_mark_audio_begin(void) { }
void e7prof_mark_audio_end(void) { }
