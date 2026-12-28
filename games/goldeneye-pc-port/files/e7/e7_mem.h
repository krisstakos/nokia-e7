/* E7 fixed-address memory (e7/e7_mem.cpp). */
#ifndef E7_MEM_H
#define E7_MEM_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Commit len bytes of zeroed, writable memory at exactly addr. Returns addr,
 * or NULL (with the reason in the log) if addr is outside the reservation. */
void *e7MemCommitAt(uintptr_t addr, size_t len);
/* the reserved window, for diagnostics */
void e7MemWindow(uintptr_t *base, size_t *size);
/* reserve the window now, without logging (main, before Qt/GL) */
void e7MemReserve(void);
/* Map the process's own memory (exe code/data, heaps, stacks: every chunk of
 * this process except the reservation). Call after the game threads exist;
 * cheap to call again. */
void e7MemScanHost(void);
/* Is a a live host address (inside a scanned range)? fast3d's seg_addr uses
 * it to keep host pointers from being read as N64 segment refs (D573). */
int e7MemIsHost(uintptr_t a);
#ifdef __cplusplus
}
#endif
#endif
