/*
 * The Symbian^3 SDK's GLES2 headers predate a few later Khronos additions that
 * modern GLES2 code expects. Force-include this (-include symbian_gles2.h)
 * into code that uses GLES2.
 */
#ifndef SYMBIAN_GLES2_H
#define SYMBIAN_GLES2_H

#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#ifndef SYMBIAN_GLCHAR_DEFINED
#define SYMBIAN_GLCHAR_DEFINED
typedef char GLchar;
#endif

#endif
