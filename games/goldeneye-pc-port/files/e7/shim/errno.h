/* E7: Open C's <stdio.h> includes <errno.h>, which makes `errno` a macro
 * (glibc's stdio.h doesn't). The N64 headers (include/PR/os.h) have struct
 * fields named `errno`, so in the port files that include both the macro
 * turns those fields into `__errno`. Keep the declarations, drop the macro;
 * host errno is read as E7_ERRNO where needed. */
#ifndef E7_SHIM_ERRNO_H
#define E7_SHIM_ERRNO_H
#include_next <errno.h>
#ifndef __cplusplus /* libstdc++ needs the macro; no C++ file parses os.h fields */
#undef errno
#endif
#define E7_ERRNO (*__errno())
#endif
