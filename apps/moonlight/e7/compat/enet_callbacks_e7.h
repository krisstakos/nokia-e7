/* enet/callbacks.c keeps { malloc, free, abort } in a static table. On
 * Symbian a data pointer to an imported function is not allowed (elf2e32:
 * "Import relocation does not refer to code segment"), so point it at local
 * wrappers instead. Force-included into callbacks.c only. */
#include <stdlib.h>
static void *e7_enet_malloc(size_t n) { return malloc(n); }
static void e7_enet_free(void *p) { free(p); }
static void e7_enet_abort(void) { abort(); }
#define malloc e7_enet_malloc
#define free e7_enet_free
#define abort e7_enet_abort
