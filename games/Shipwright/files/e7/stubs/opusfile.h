/* E7: no libopus. Opus is only used by custom music packs; an Opus sample
 * fails to open and plays as silence. Vorbis custom music still works. */
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct OggOpusFile OggOpusFile;
static inline OggOpusFile* op_open_memory(const unsigned char* d, size_t n, int* err) { (void)d; (void)n; if (err) *err = -1; return NULL; }
static inline int op_pcm_seek(OggOpusFile* f, int64_t pos) { (void)f; (void)pos; return -1; }
static inline int op_read(OggOpusFile* f, int16_t* pcm, int n, int* li) { (void)f; (void)pcm; (void)n; (void)li; return -1; }
static inline void op_free(OggOpusFile* f) { (void)f; }
