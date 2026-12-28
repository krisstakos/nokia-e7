/* GLES 2.0 entry points by name for glad on the E7 (e7/e7_glproc.c). */
#ifndef E7_GLPROC_H
#define E7_GLPROC_H
#ifdef __cplusplus
extern "C" {
#endif
/* a GLES 2.0 core function, else an extension via eglGetProcAddress, else NULL */
void *e7GlProc(const char *name);
/* per-frame time of the slowest GL calls since the last call (perf line) */
void e7GlPerfReport(int frames, char *out, int len);
#ifdef __cplusplus
}
#endif
#endif
