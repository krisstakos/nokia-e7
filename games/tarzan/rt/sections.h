#ifndef TZ_SECTIONS_H
#define TZ_SECTIONS_H
#include "recomp.h"
typedef struct { u32 addr; void *fn; const char *name; } tz_entry;
typedef struct { u32 rom, vram, size; const tz_entry *fn; int nfn; const char *name; } tz_section;
extern const tz_section tz_sections[];
extern const int tz_nsections;
#endif
