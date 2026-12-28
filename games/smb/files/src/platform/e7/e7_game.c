// Glue between smbcore and the Qt frontend: what main_sdl.c does, minus SDL.
#include "e7_game.h"
#include "e7_audio.h"
#include "smbcore/mario.h"
#include "render_raster.h"
#include "palette_builtin.h"

#include <stdlib.h>
#include <string.h>

struct game {
  struct SMB_state *state;
  struct SMBraster *raster;
  unsigned char *rom;
  size_t rom_len;
  size_t rom_pos;
  uint8_t *pixels;            // RGB24, E7_W * E7_H
  struct SMB_buttons buttons;
  int render;
  int audio_on;
  int16_t samples[2048];
  int nsamples;
};

static struct game g;

// kept outside `g`: e7game_init() clears it, and the frontend sets these first
static int progress_beaten;
static void (*progress_save)(int);

void e7game_set_progress(int games_beaten, void (*save)(int)) {
  progress_beaten = games_beaten < 0 ? 0 : games_beaten > 255 ? 255 : games_beaten;
  progress_save = save;
}

static bool read_rom_bytes(void *ud, u8 *buf, size_t size) {
  (void)ud;
  if (g.rom_pos + size > g.rom_len) return false;
  memcpy(buf, g.rom + g.rom_pos, size);
  g.rom_pos += size;
  return true;
}

static bool seek_rom(void *ud, size_t offset) {
  (void)ud;
  if (offset > g.rom_len) return false;
  g.rom_pos = offset;
  return true;
}

static u8 smb2j_load_games_beaten(void *ud) { (void)ud; return (u8)progress_beaten; }
static bool smb2j_save_games_beaten(void *ud, u8 n) {
  (void)ud;
  progress_beaten = n;
  if (progress_save) progress_save(n);
  return true;
}

static void update_pattern_tables(void *ud, const u8 *chr) {
  (void)ud;
  SMBraster_update_pattern_tables(g.raster, chr);
}
static void update_palette(void *ud, const u8 *idx) {
  (void)ud;
  SMBraster_update_palette(g.raster, idx);
}
static void draw_tile(void *ud, const struct SMB_tile tile) {
  (void)ud;
  if (g.render) SMBraster_draw_tile(g.raster, tile);
}

static void apu_write_register(void *ud, u16 addr, u8 data) {
  (void)ud;
  if (g.audio_on) e7audio_write_register(addr, data);
}
static void apu_end_frame(void *ud) {
  (void)ud;
  if (g.audio_on) g.nsamples = e7audio_end_frame(g.samples, (int)(sizeof g.samples / sizeof g.samples[0]));
}

static void joy1(void *ud, struct SMB_buttons *b) { (void)ud; *b = g.buttons; }
static void joy2(void *ud, struct SMB_buttons *b) { (void)ud; memset(b, 0, sizeof *b); }

int e7game_init(const unsigned char *rom, size_t len, int audio_rate) {
  struct SMB_callbacks cb;
  memset(&g, 0, sizeof g);

  g.rom = malloc(len);
  g.state = malloc(SMB_state_size());
  g.raster = malloc(SMBraster_size());
  g.pixels = malloc((size_t)E7_W * E7_H * 3);
  if (!g.rom || !g.state || !g.raster || !g.pixels) goto fail;
  memcpy(g.rom, rom, len);
  g.rom_len = len;

  if (!SMBraster_init(g.raster)) goto fail;
  SMBraster_provide_palette_lookup(g.raster, &PALETTE_BUILTIN[0][0]);
  memset(g.pixels, 0, (size_t)E7_W * E7_H * 3);
  SMBraster_set_buffer(g.raster, g.pixels, E7_W);

  if (audio_rate > 0 && e7audio_init(audio_rate)) g.audio_on = 1;

  memset(&cb, 0, sizeof cb);
  cb.read_rom_bytes = read_rom_bytes;
  cb.seek_rom = seek_rom;
  cb.smb2j_load_games_beaten = smb2j_load_games_beaten;
  cb.smb2j_save_games_beaten = smb2j_save_games_beaten;
  cb.apu_write_register = apu_write_register;
  cb.apu_end_frame = apu_end_frame;
  cb.update_pattern_tables = update_pattern_tables;
  cb.update_palette = update_palette;
  cb.draw_tile = draw_tile;
  cb.joy1 = joy1;
  cb.joy2 = joy2;

  if (!SMB_state_init(g.state, &cb)) goto fail;
  return 0;

fail:
  e7game_fini();
  return -1;
}

void e7game_fini(void) {
  if (g.audio_on) e7audio_fini();
  if (g.raster) SMBraster_fini(g.raster);
  free(g.rom);
  free(g.state);
  free(g.raster);
  free(g.pixels);
  memset(&g, 0, sizeof g);
}

void e7game_set_buttons(unsigned m) {
  g.buttons.a      = (m & E7_BTN_A) != 0;
  g.buttons.b      = (m & E7_BTN_B) != 0;
  g.buttons.select = (m & E7_BTN_SELECT) != 0;
  g.buttons.start  = (m & E7_BTN_START) != 0;
  g.buttons.u      = (m & E7_BTN_UP) != 0;
  g.buttons.d      = (m & E7_BTN_DOWN) != 0;
  g.buttons.l      = (m & E7_BTN_LEFT) != 0;
  g.buttons.r      = (m & E7_BTN_RIGHT) != 0;
}

void e7game_frame(int render) {
  g.render = render;
  g.nsamples = 0;
  if (render) SMBraster_clear(g.raster);
  SMB_tick(g.state);
}

const uint8_t *e7game_pixels(void) { return g.pixels; }

int e7game_audio(int16_t *out, int max) {
  int n = g.nsamples < max ? g.nsamples : max;
  memcpy(out, g.samples, (size_t)n * sizeof(int16_t));
  return n;
}
