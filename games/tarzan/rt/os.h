#ifndef TZ_OS_H
#define TZ_OS_H
#include "recomp.h"
#include "tarzan.h"
#define ARG5 LW(tz_sp + 0x10)
#define ARG6 LW(tz_sp + 0x14)
#define ARG7 LW(tz_sp + 0x18)
/* copies between N64 memory (any alignment) and host byte arrays */
void tz_read(void *dst, u32 a, u32 n);
void tz_write(u32 a, const void *src, u32 n);
void tz_event(int ev);                    /* what osSetEventMesg registered for it */
void tz_send(u32 mq, u32 msg);
extern u32 *tz_rom;                       /* the ROM as native words */
extern u32 tz_rom_size;
extern int tz_in_level;                   /* the gameplay overlay is loaded */
void tz_ai_buffer(u32 addr, u32 size);
void tz_gfx_task(u32 dl);                 /* gfx.c: runs a display list */
void tz_audio_task(u32 cmds, u32 size, u32 ucode_data);   /* musyx.c */
void tz_ram_written(u32 a, u32 n);        /* gfx.c: DMA went there */
#endif
