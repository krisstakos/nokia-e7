#ifndef E7_GLES_H
#define E7_GLES_H
/* window-pixel coordinates; used by the touch overlay */
void e7gl_fill_rect(int x, int y, int w, int h, int r, int g, int b, int a);
void e7gl_batch_rect(int x, int y, int w, int h, int r, int g, int b, int a);
void e7gl_batch_flush(void);
void e7gl_batch_tri(float x0, float y0, float x1, float y1, float x2, float y2, int r, int g, int b, int a);
void e7gl_batch_arc(float cx, float cy, float ro, float ri, int i0, int i1, int r, int g, int b, int a);
void e7gl_unit(int i, float *c, float *s);   /* unit circle table, 28 steps, 0 = +x clockwise */
void e7gl_batch_circle(float cx, float cy, float rad, int r, int g, int b, int a);
void e7gl_batch_ring(float cx, float cy, float ro, float ri, int r, int g, int b, int a);
void e7gl_window_size(int *w, int *h);
void GLFreePrims(void);   /* release the primitive buffer (kept across level changes) */
#endif
