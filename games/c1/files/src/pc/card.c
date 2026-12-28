/* File-backed replacement for the PSX memory card (src/psx/card.c).
 *
 * The original card code is an asynchronous state machine over BIOS events. The GOOL
 * scripts only see: CardControl(op, part) return codes, card_flags_ro, card_part_count_ro
 * and card_partinfos[]. This module keeps one save slot in a file and answers those
 * requests synchronously. The file is replaced atomically (write temp, then rename) so
 * a crash or kill mid-save leaves the previous save intact.
 */
#include "gool.h"
#include "globals.h"
#include "pc/card.h"
#include "globals.h"
#include "level.h"

#ifdef TARGET_SYMBIAN
#include "e7/e7_host.h"
#define CARDLOG(...) e7_log(__VA_ARGS__)
#else
#define CARDLOG(...) ((void)0)
#endif

#define SAVE_MAGIC   0x56533143 /* "C1SV" little endian */
#define SAVE_VERSION 1
#define SAVE_WORDS   12

#define PINFO_DONE     1
#define PINFO_IMGS(n)  ((n) << 1)
#define PINFO_VALID    8
#define PINFO_BAD      0x10
#define PINFO_NOTDMG   0x20000

static int card_loaded = 0;     /* card info has been read from disk */
static int slot_valid = 0;      /* a good save exists */
static uint32_t slot_progress;  /* saved progress bits (keys/gems/level count) */

static const char *SaveDir(void) {
#ifdef TARGET_SYMBIAN
  return e7host_user_path();
#else
  return ".";
#endif
}

static void SavePath(char *buf, size_t size, const char *suffix) {
  snprintf(buf, size, "%s/c1save.dat%s", SaveDir(), suffix);
}

static uint32_t Checksum(const uint32_t *w, int n) {
  uint32_t sum = 0x12345678;
  int i;

  for (i = 0; i < n; i++) {
    sum += w[i];
    sum = sum | (sum << 3) | (sum >> 29);
  }
  return sum;
}

/* gather the persistent globals into a word array (same fields as the PSX save block) */
static void Pack(uint32_t *w) {
  memset(w, 0, SAVE_WORDS * sizeof(uint32_t));
  w[0] = SAVE_MAGIC;
  w[1] = SAVE_VERSION;
  w[2] = ((uint32_t)key_count << 10) | ((uint32_t)gem_count << 5) | (uint32_t)level_count;
  w[3] = (uint32_t)level_count;
  w[4] = (uint32_t)init_life_count;
  w[5] = dword_8006190C;
  w[6] = (uint32_t)mono;
  w[7] = sfx_vol;
  w[8] = mus_vol;
  w[9] = item_pool1;
  w[10] = item_pool2;
  w[11] = Checksum(w, SAVE_WORDS - 1);
}

static int Unpack(const uint32_t *w) {
  if (w[0] != SAVE_MAGIC || w[1] != SAVE_VERSION) return 0;
  if (w[11] != Checksum(w, SAVE_WORDS - 1)) return 0;
  LevelResetGlobals(1);
  level_count = (int)w[3];
  init_life_count = (int)w[4];
  dword_8006190C = w[5];
  mono = (int)w[6];
  sfx_vol = w[7];
  mus_vol = w[8];
  item_pool1 = w[9];
  item_pool2 = w[10];
  levels_unlocked = (int)w[3];
  cur_map_level = (int)w[3];
  return 1;
}

static int ReadFile(uint32_t *w) {
  char path[300];
  uint8_t b[SAVE_WORDS * 4];
  FILE *fp;
  int i, ok;

  SavePath(path, sizeof(path), "");
  fp = fopen(path, "rb");
  if (!fp) return 0;
  ok = (fread(b, 1, sizeof(b), fp) == sizeof(b));
  fclose(fp);
  if (!ok) return 0;
  for (i = 0; i < SAVE_WORDS; i++) /* fixed little endian on disk */
    w[i] = b[i*4] | (b[i*4+1] << 8) | (b[i*4+2] << 16) | ((uint32_t)b[i*4+3] << 24);
  return 1;
}

static int WriteFile(const uint32_t *w) {
  char path[300], tmp[310];
  uint8_t b[SAVE_WORDS * 4];
  FILE *fp;
  int i, ok;

  for (i = 0; i < SAVE_WORDS; i++) {
    b[i*4] = w[i]; b[i*4+1] = w[i] >> 8; b[i*4+2] = w[i] >> 16; b[i*4+3] = w[i] >> 24;
  }
  SavePath(path, sizeof(path), "");
  SavePath(tmp, sizeof(tmp), ".tmp");
  fp = fopen(tmp, "wb");
  if (!fp) return 0;
  ok = (fwrite(b, 1, sizeof(b), fp) == sizeof(b));
  ok = (fflush(fp) == 0) && ok;
  ok = (fclose(fp) == 0) && ok;
  if (!ok) { remove(tmp); return 0; }
  if (rename(tmp, path) != 0) { /* some platforms will not rename over an existing file */
    remove(path);
    if (rename(tmp, path) != 0) { remove(tmp); return 0; }
  }
  return 1;
}

/* publish the slot to the GOOL-visible globals */
static void Publish(void) {
  int i;

  for (i = 0; i < 15; i++) card_partinfos[i] = 0;
  card_part_count_ro = slot_valid ? 1 : 0;
  if (slot_valid)
    card_partinfos[0] = PINFO_IMGS(1) | PINFO_VALID | (slot_progress << 5) | PINFO_NOTDMG | PINFO_DONE;
}

static void Scan(void) {
  uint32_t w[SAVE_WORDS];

  slot_valid = ReadFile(w) && w[0] == SAVE_MAGIC && w[1] == SAVE_VERSION
    && w[11] == Checksum(w, SAVE_WORDS - 1);
  slot_progress = slot_valid ? w[2] : 0;
  card_loaded = 1;
  card_flags_ro = 0;
  Publish();
}

void CardPcInit(void) { Scan(); }

void CardPcKill(void) { card_loaded = 0; }

int CardPcSave(void) {
  uint32_t w[SAVE_WORDS];

  Pack(w);
  if (!WriteFile(w)) { card_flags_ro = CARD_FLAG_ERROR; return 1; }
  Scan();
  return 0;
}

int CardPcLoad(void) {
  uint32_t w[SAVE_WORDS];

  if (!ReadFile(w) || !Unpack(w)) { card_flags_ro = CARD_FLAG_ERROR; return 1; }
  card_flags_ro = 0;
  return 0;
}

int CardPcFormat(void) {
  char path[300];

  SavePath(path, sizeof(path), "");
  remove(path);
  Scan();
  return 0;
}

int CardControl(int op, int part_idx) {
  if (!card_loaded) Scan();
  CARDLOG("card: op %d part %d", op, part_idx);
  switch (op) {
  case 2:  /* clear flag 6 */
    return 0;
  case 3:  /* write part with idx */
  case 6:  /* write part with name */
    return CardPcSave();
  case 4:  /* read gool globals from part */
    return CardPcLoad();
  case 5:  /* format card */
    return CardPcFormat();
  case 7:  /* wait for new-device event: none ever happens */
    return 1;
  case 8:  /* wait for soft event: 1 means timeout */
    return 0;
  case 9:  /* copy filename into buffer */
    return 0;
  case 10: /* force check: rescan the file */
    Scan();
    return 0;
  default:
    return 1;
  }
}
