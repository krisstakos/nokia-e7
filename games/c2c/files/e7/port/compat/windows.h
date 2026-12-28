/* c2c E7/host port: the PCSX-R core was a Windows DLL; this stands in for
   <windows.h> so it builds as a static library on Symbian and Linux. */
#ifndef C2C_COMPAT_WINDOWS_H
#define C2C_COMPAT_WINDOWS_H
#include <strings.h>
#define CALLBACK
typedef void *HWND;
#ifndef _stricmp
#define _stricmp strcasecmp
#endif
#endif
