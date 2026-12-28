/* Open C has no <byteswap.h>; the game's C++ translation also wants glibc's endian macros */
#ifndef E7_BYTESWAP_H
#define E7_BYTESWAP_H
#define bswap_16(x) __builtin_bswap16(x)
#define bswap_32(x) __builtin_bswap32(x)
#define bswap_64(x) __builtin_bswap64(x)
#ifndef __LITTLE_ENDIAN
#define __LITTLE_ENDIAN 1234
#endif
#ifndef __BYTE_ORDER
#define __BYTE_ORDER __LITTLE_ENDIAN
#endif
#ifndef __WORDSIZE
#define __WORDSIZE 32
#endif
#endif
