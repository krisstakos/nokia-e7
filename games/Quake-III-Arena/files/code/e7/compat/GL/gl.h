/*
 * Compat <GL/gl.h> for the Nokia E7 port: the Quake III renderer is written
 * against desktop OpenGL 1.x. It gets GLES2's types plus the 1.x names it
 * uses; the calls themselves are the qgl* pointers that e7/qgl_e7.c fills
 * with a fixed-function emulation on GLES2 shaders.
 */
#ifndef E7_GL_COMPAT_H
#define E7_GL_COMPAT_H

#include <GLES2/gl2.h>

typedef double GLdouble;
typedef double GLclampd;

#define GL_POLYGON				0x0009
#define GL_QUADS				0x0007
#define GL_QUAD_STRIP			0x0008
#define GL_MODELVIEW			0x1700
#define GL_PROJECTION			0x1701
#define GL_TEXTURE				0x1702
#define GL_MODELVIEW_MATRIX		0x0BA6
#define GL_PROJECTION_MATRIX	0x0BA7
#define GL_ALPHA_TEST			0x0BC0
#define GL_TEXTURE_ENV			0x2300
#define GL_TEXTURE_ENV_MODE		0x2200
#define GL_MODULATE				0x2100
#define GL_DECAL				0x2101
#define GL_ADD					0x0104
#define GL_FLAT					0x1D00
#define GL_SMOOTH				0x1D01
#define GL_POINT				0x1B00
#define GL_LINE					0x1B01
#define GL_FILL					0x1B02
#define GL_CLAMP				0x2900
#define GL_COLOR_INDEX			0x1900
#define GL_RGB4					0x804F
#define GL_RGB5					0x8050
#define GL_RGB8					0x8051
#define GL_RGBA2				0x8055
#ifndef GL_RGBA4
#define GL_RGBA4				0x8056
#endif
#define GL_RGBA8				0x8058
#define GL_R3_G3_B2				0x2A10
#define GL_INTENSITY			0x8049
#define GL_INTENSITY8			0x804B
#define GL_ALPHA8				0x803C
#define GL_LUMINANCE8			0x8040
#define GL_LUMINANCE8_ALPHA8	0x8045
#define GL_VERTEX_ARRAY			0x8074
#define GL_NORMAL_ARRAY			0x8075
#define GL_COLOR_ARRAY			0x8076
#define GL_TEXTURE_COORD_ARRAY	0x8078
#define GL_CLIP_PLANE0			0x3000
#define GL_TEXTURE_BORDER_COLOR	0x1004
#define GL_PERSPECTIVE_CORRECTION_HINT	0x0C50
#define GL_POINT_SMOOTH			0x0B10
#define GL_LINE_SMOOTH			0x0B20
#define GL_FOG					0x0B60
#define GL_LIGHTING				0x0B50
#define GL_NORMALIZE			0x0BA1
#define GL_DOUBLE				0x140A
#define GL_BACK_LEFT			0x0402
#define GL_BACK_RIGHT			0x0403
#define GL_FRONT_LEFT			0x0400
#define GL_COMPILE				0x1300
#define GL_UNPACK_ROW_LENGTH	0x0CF2
#define GL_MAX_ACTIVE_TEXTURES_ARB	0x84E2
#define GL_STACK_OVERFLOW		0x0503
#define GL_STACK_UNDERFLOW		0x0504

#endif
