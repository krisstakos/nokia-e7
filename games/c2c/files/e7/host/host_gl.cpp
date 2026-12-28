/* Headless GLES2 for the host test (x86 builds): Mesa's surfaceless EGL
 * platform, so the hardware renderer (e7/qt/c2c_hwgl.cpp) runs and its
 * frames can be compared with gpu_unai's. */
#include <stdio.h>
#include <stdlib.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include "c2c_hwgl.h"

static GLuint g_readFbo;

extern "C" int host_gl_init(int scale)
{
	PFNEGLGETPLATFORMDISPLAYEXTPROC getdpy =
		(PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay d = getdpy ? getdpy(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, 0) : EGL_NO_DISPLAY;
	const EGLint cfgAttr[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
	const EGLint ctxAttr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLConfig cfg;
	EGLint n = 0;
	EGLContext c;
	if (d == EGL_NO_DISPLAY || !eglInitialize(d, 0, 0)) {
		fprintf(stderr, "host_gl: no EGL display\n");
		return 0;
	}
	eglBindAPI(EGL_OPENGL_ES_API);
	if (!eglChooseConfig(d, cfgAttr, &cfg, 1, &n) || n < 1) {
		fprintf(stderr, "host_gl: no GLES2 config\n");
		return 0;
	}
	c = eglCreateContext(d, cfg, EGL_NO_CONTEXT, ctxAttr);
	/* a pbuffer stands in for the phone's window (the self-test reads it back) */
	const EGLint pbAttr[] = { EGL_WIDTH, 640, EGL_HEIGHT, 360, EGL_NONE };
	EGLSurface pb = c == EGL_NO_CONTEXT ? EGL_NO_SURFACE : eglCreatePbufferSurface(d, cfg, pbAttr);
	if (c == EGL_NO_CONTEXT || !eglMakeCurrent(d, pb, pb, c)) {
		fprintf(stderr, "host_gl: no context\n");
		return 0;
	}
	fprintf(stderr, "host_gl: %s\n", (const char *)glGetString(GL_RENDERER));
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	return c2c_hwgl_init(scale);
}

/* replays the queued frames; 1 when the last one is drawn by the GPU */
extern "C" int host_gl_frame(void)
{
	static int gpu_frame;
	int cpu = 0;
	if (c2c_hwgl_update(&cpu))
		gpu_frame = !cpu;
	return gpu_frame;
}

/* the displayed area as RGB888 rows (w*scale x h*scale) */
extern "C" unsigned char *host_gl_read(int *w, int *h)
{
	struct c2c_hwgl_view v;
	unsigned char *rgba, *rgb;
	int i, s;
	c2c_hwgl_view(&v);
	s = v.tex_w / 1024;
	*w = v.w * s, *h = v.h * s;
	if (!g_readFbo) {
		glGenFramebuffers(1, &g_readFbo);
		glBindFramebuffer(GL_FRAMEBUFFER, g_readFbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, v.tex, 0);
	}
	glBindFramebuffer(GL_FRAMEBUFFER, g_readFbo);
	rgba = (unsigned char *)malloc(*w * *h * 4);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadPixels(v.x * s, v.y * s, *w, *h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	rgb = rgba;
	for (i = 0; i < *w * *h; i++) {
		rgb[i * 3] = rgba[i * 4];
		rgb[i * 3 + 1] = rgba[i * 4 + 1];
		rgb[i * 3 + 2] = rgba[i * 4 + 2];
	}
	return rgb;
}

extern "C" void host_gl_cache_stats(unsigned *decoded, unsigned *resets, unsigned *fallback)
{
	c2c_hwgl_cache_stats(decoded, resets, fallback);
}

extern "C" void host_gl_timing(char *buf, int size)
{
	c2c_hwgl_timing(buf, size);
}
