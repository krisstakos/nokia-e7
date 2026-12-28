/* force-included into the game's C files: Open C wants these for select()/fd_set/timeval */
#include <sys/types.h>
#include <sys/time.h>
#include <sys/select.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#ifndef SYMBIAN_GLCHAR_DEFINED
#define SYMBIAN_GLCHAR_DEFINED
typedef char GLchar;
#endif
