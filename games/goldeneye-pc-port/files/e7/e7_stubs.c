/* E7 stand-ins for PC-only port services (the E7 build leaves out
 * port/src/updatecheck.c: there is no HTTPS client on the phone side). */
#include <stddef.h>
#include "updatecheck.h"

void updateCheckStart(void) {}
const char *updateCheckAvailable(void) { return NULL; }
void updateCheckOpenReleases(void) {}
