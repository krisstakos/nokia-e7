/*
 * Compile-time layout pins for the E7 (ILP32) flavour of the host data the
 * port builds from the ROM (D573). The E7 reads the N64 struct layout with
 * little-endian fields; these asserts fail the build if the ARM EABI layout of
 * a struct ever stops matching what the converter writes.
 *
 * D37 audio-bank re-layout (port/src/romdata.c, AF_* offsets).
 */
#include <stddef.h>
#include <ultra64.h>
#include <PR/libaudio.h>
#include "bondtypes.h"
#include "game/bg.h"

#define PIN(cond) _Static_assert(cond, #cond)

PIN(sizeof(void *) == 4);

PIN(offsetof(ALBankFile, bankArray) == 4);
PIN(offsetof(ALBank, percussion) == 8);
PIN(offsetof(ALBank, instArray) == 12);
PIN(offsetof(ALInstrument, soundArray) == 16);
PIN(offsetof(ALSound, envelope) == 0);
PIN(offsetof(ALSound, keyMap) == 4);
PIN(offsetof(ALSound, wavetable) == 8);
PIN(offsetof(ALSound, samplePan) == 12);
PIN(sizeof(ALSound) == 16);
PIN(offsetof(ALWaveTable, len) == 4);
PIN(offsetof(ALWaveTable, type) == 8);
PIN(offsetof(ALWaveTable, flags) == 9);
PIN(offsetof(ALWaveTable, waveInfo.adpcmWave.loop) == 12);
PIN(offsetof(ALWaveTable, waveInfo.adpcmWave.book) == 16);
PIN(offsetof(ALWaveTable, waveInfo.rawWave.loop) == 12);
PIN(sizeof(ALWaveTable) <= 20 + 4);
PIN(sizeof(Gwords) == 8);
PIN(sizeof(Gdma_le) == 8);
PIN(sizeof(Gtri_le) == 8);
PIN(sizeof(Gloadtile_le) == 8);
PIN(sizeof(Gtexture) == 8);
PIN(sizeof(Gsetcombine) == 8);
PIN(sizeof(Gsettile) == 8);
PIN(sizeof(Gfx) == 8);
PIN(sizeof(struct fontchar) == 24);
PIN(offsetof(struct fontchar, pixeldata) == 20);
/* Usetup*Z (d88 ilp32): every table keeps its N64 record size */
PIN(sizeof(stagesetup) == 40);
PIN(sizeof(PadRecord) == 44);
PIN(sizeof(BoundPadRecord) == 68);
PIN(sizeof(waypoint) == 16);
PIN(sizeof(waygroup) == 12);
PIN(sizeof(PathRecord) == 8);
PIN(sizeof(AIListRecord) == 8);
PIN(sizeof(SetupIntroCamera) == 40);
PIN(sizeof(ObjectRecord) == 128);
PIN(sizeof(DoorRecord) == 256);
PIN(sizeof(GuardRecord) == 28);
/* bg (d69 ilp32): 8-byte portal records, 24-byte room records; stan prefix */
PIN(sizeof(bg_portal_data_entry) == 8);
PIN(sizeof(bg_room_data) == 24);
