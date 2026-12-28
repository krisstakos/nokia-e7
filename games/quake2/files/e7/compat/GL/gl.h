/*
 * Compat <GL/gl.h> for the E7: ref_gl is written against desktop OpenGL 1.x. We
 * give it GLES2's types plus the 1.x names it uses; the calls themselves are
 * implemented by e7/qgl_e7.c (a fixed-function emulation on GLES2 shaders).
 */
#ifndef E7_GL_COMPAT_H
#define E7_GL_COMPAT_H

#include <GLES2/gl2.h>

/* ref_gl declares int GL_TEXTURE0/GL_TEXTURE1 variables */
#undef GL_TEXTURE0
#undef GL_TEXTURE1

typedef double GLdouble;
typedef double GLclampd;

#define GL_POLYGON				0x0009
#define GL_QUADS				0x0007
#define GL_QUAD_STRIP			0x0008
#define GL_MODELVIEW			0x1700
#define GL_PROJECTION			0x1701
#define GL_MODELVIEW_MATRIX		0x0BA6
#define GL_PROJECTION_MATRIX	0x0BA7
#define GL_ALPHA_TEST			0x0BC0
#define GL_TEXTURE_ENV			0x2300
#define GL_TEXTURE_ENV_MODE		0x2200
#define GL_MODULATE				0x2100
#define GL_REPLACE				0x1E01
#define GL_DECAL				0x2101
#define GL_FLAT					0x1D00
#define GL_SMOOTH				0x1D01
#define GL_POINT				0x1B00
#define GL_LINE					0x1B01
#define GL_FILL					0x1B02
#define GL_CLAMP				0x2900
#define GL_COLOR_INDEX			0x1900
#define GL_RGB5					0x8050
#define GL_RGB8					0x8051
#define GL_RGBA8				0x8058
#define GL_RGB4					0x804F
#define GL_RGBA2				0x8055
#define GL_R3_G3_B2				0x2A10
#define GL_INTENSITY			0x8049
#define GL_INTENSITY8			0x804B
#define GL_INTENSITY4			0x804A
#define GL_ALPHA8				0x803C
#define GL_LUMINANCE8			0x8040
#define GL_VERTEX_ARRAY			0x8074
#define GL_COLOR_ARRAY			0x8076
#define GL_TEXTURE_COORD_ARRAY	0x8078
#define GL_TEXTURE0_ARB			0x84C0
#define GL_TEXTURE1_ARB			0x84C1
#define GL_TEXTURE0_SGIS		0x835E
#define GL_TEXTURE1_SGIS		0x835F
#define GL_POINT_SIZE_MIN_EXT	0x8126
#define GL_POINT_SIZE_MAX_EXT	0x8127
#define GL_POINT_FADE_THRESHOLD_SIZE_EXT	0x8128
#define GL_DISTANCE_ATTENUATION_EXT			0x8129
#define GL_SHARED_TEXTURE_PALETTE_EXT		0x81FB
#define GL_PERSPECTIVE_CORRECTION_HINT		0x0C50
#define GL_POINT_SMOOTH			0x0B10
#define GL_LINE_SMOOTH			0x0B20
#define GL_FOG					0x0B60
#define GL_LIGHTING				0x0B50
#define GL_NICEST				0x1102
#define GL_FASTEST				0x1101
#define GL_NO_ERROR				0
#ifndef GL_BACK_LEFT
#define GL_BACK_LEFT			0x0402
#endif
#define GL_FRONT_LEFT			0x0400

/* resolved by ref_gl through qwglGetProcAddress */
void *e7_GetProcAddress (const char *name);
#define qwglGetProcAddress(n)	e7_GetProcAddress (n)

#endif
