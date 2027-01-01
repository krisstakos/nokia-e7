/* An off-screen GLES2 surface (EGL) for the host test. */
#include <stdio.h>
#include <stdlib.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include "host_gl.h"
#include "gfx.h"
static int W, H;
void host_gl_init(int w, int h)
{
	EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY); EGLConfig c; EGLint n, ca[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_DEPTH_SIZE, 16, EGL_NONE };
	EGLint pa[] = { EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE }, xa[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	W = w; H = h; tz_gfx_opt.w = w; tz_gfx_opt.h = h;
	if (!eglInitialize(d, 0, 0)) { puts("eglInitialize failed"); exit(1); }
	eglBindAPI(EGL_OPENGL_ES_API);
	if (!eglChooseConfig(d, ca, &c, 1, &n) || n < 1) { puts("no EGL config"); exit(1); }
	{ EGLSurface s = eglCreatePbufferSurface(d, c, pa); EGLContext x = eglCreateContext(d, c, EGL_NO_CONTEXT, xa); if (!eglMakeCurrent(d, s, s, x)) { puts("eglMakeCurrent failed"); exit(1); } }
	printf("GL: %s\n", glGetString(GL_RENDERER));
}
void host_gl_shot(const char *path)
{
	unsigned char *p = malloc(W * H * 4); FILE *f = fopen(path, "wb"); int x, y;
	glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, p);
	if (f) { fprintf(f, "P6\n%d %d\n255\n", W, H); for (y = H - 1; y >= 0; y--) for (x = 0; x < W; x++) fwrite(p + (y * W + x) * 4, 1, 3, f); fclose(f); }
	free(p);
}
