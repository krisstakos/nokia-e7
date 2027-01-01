/* Controllers, the Controller Pak (the game's saves, kept in one file) and the Rumble Pak. */
#include <stdio.h>
#include <stdlib.h>
#include "os.h"

/* ---- pads ---- */
static struct { u16 b; s8 x, y; } pad[4];
void tz_set_pad(int port, uint16_t b, int x, int y)
{
	if (port < 0 || port > 3) return;
	pad[port].b = b; pad[port].x = (s8)x; pad[port].y = (s8)y;
}

/* Port 1 holds the Rumble Pak and port 2 the Controller Pak, so that both work at once. */
#define RUMBLE_PORT 0
#define PAK_PORT 1

static void status(u32 a)
{
	int i;
	for (i = 0; i < 4; i++) {
		SH(a + i * 4, i < 2 ? 5 : 0); SB(a + i * 4 + 2, i < 2 ? 1 : 0); SB(a + i * 4 + 3, i < 2 ? 0 : 8);
	}
}
u32 hle_osContInit(u32 mq, u32 bits, u32 st) { (void)mq; SB(bits, 3); status(st); return 0; }
u32 hle_osContStartQuery(u32 mq) { tz_send(mq, 0); return 0; }
u32 hle_osContGetQuery(u32 st) { status(st); return 0; }
u32 hle_osContGetInitData(u32 bits, u32 st) { SB(bits, 3); status(st); return 0; }
u32 hle_osContStartReadData(u32 mq) { tz_send(mq, 0); return 0; }
u32 hle_osContGetReadData(u32 a)
{
	int i;
	for (i = 0; i < 4; i++, a += 6) {
		SH(a, pad[i].b); SB(a + 2, pad[i].x); SB(a + 3, pad[i].y); SB(a + 4, i < 2 ? 0 : 8);
	}
	return 0;
}

/* no EEPROM in this cartridge */
u32 hle_osEepromProbe(u32 mq) { (void)mq; return 0; }
u32 hle_osEepromLongRead(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 8; }
u32 hle_osEepromLongWrite(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 8; }
u32 hle_osEepromRead(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 8; }
u32 hle_osEepromWrite(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 8; }

/* ---- rumble ---- */
#define PFS_CHANNEL(p) LW((p) + 8)
#define PFS_ERR_NOPACK 1
#define PFS_ERR_INVALID 5
#define PFS_ERR_DATA_FULL 7
#define PFS_ERR_DIR_FULL 8
#define PFS_ERR_EXIST 9
#define PFS_ERR_ID_FATAL 10
#define PFS_ERR_DEVICE 11
u32 hle_osMotorInit(u32 mq, u32 pfs, u32 ch)
{
	SW(pfs + 4, mq); SW(pfs + 8, ch);
	return ch == RUMBLE_PORT ? 0 : PFS_ERR_DEVICE;
}
u32 hle___osMotorAccess(u32 pfs, u32 on, u32 c) { (void)c; if (PFS_CHANNEL(pfs) == RUMBLE_PORT) tzp_rumble(on != 0); return 0; }

/* ---- Controller Pak ---- */
#define NOTES 16
#define PAGES 123
typedef struct { u32 size, game; u16 company; u8 used, pad; u8 ext[4], name[16]; } Note;
static struct { u32 magic; Note n[NOTES]; } dir;
static u8 *data[NOTES];
static char path[512];
static int dirty;
#define MAGIC 0x315a5450u

void tz_save_flush(void)
{
	FILE *f; int i, ok; char tmp[520];
	if (!dirty || !path[0]) return;
	snprintf(tmp, sizeof tmp, "%s.new", path);
	f = fopen(tmp, "wb");
	if (!f) { tzp_log("save: can't write %s", tmp); return; }
	dir.magic = MAGIC;
	ok = fwrite(&dir, sizeof dir, 1, f) == 1;
	for (i = 0; i < NOTES; i++) if (dir.n[i].used) ok &= fwrite(data[i], 1, dir.n[i].size, f) == dir.n[i].size;
	ok &= fclose(f) == 0;
	if (!ok) { tzp_log("save: writing failed"); remove(tmp); return; }
	remove(path);
	if (rename(tmp, path)) { tzp_log("save: rename failed"); return; }
	dirty = 0;
}

const char *tz_pfs_open(const char *p)
{
	FILE *f; int i;
	snprintf(path, sizeof path, "%s", p ? p : "");
	f = path[0] ? fopen(path, "rb") : 0;
	if (!f) return 0;
	if (fread(&dir, sizeof dir, 1, f) != 1 || dir.magic != MAGIC) memset(&dir, 0, sizeof dir);
	for (i = 0; i < NOTES; i++) {
		if (!dir.n[i].used) continue;
		if (dir.n[i].size > PAGES * 256 || !(data[i] = (u8 *)calloc(1, dir.n[i].size)) || fread(data[i], 1, dir.n[i].size, f) != dir.n[i].size) {
			tzp_log("save: damaged note %d dropped", i); dir.n[i].used = 0;
		}
	}
	fclose(f);
	return 0;
}

static u32 pages(void) { u32 n = 0; int i; for (i = 0; i < NOTES; i++) if (dir.n[i].used) n += (dir.n[i].size + 255) / 256; return n; }
/* ---- auto save ----
 * The game offers to save after a main level only. When it has booked a finished level, the same 512 bytes that
 * its save screen would write (resetBonusProgressRecord, computeSaveChecksum) go into a note of our own, which its
 * Load Game screen lists like any other. */
int tz_level_done;
#define PROGRESS 0x800DD23Cu              /* 72 bytes: options, difficulty, level, lives, tokens, 22 x (percent, done and medals) */
#define BLOCK 0x200
#define DONE_AT (0x1A + 0x1C + 1)         /* the second byte of each level in the block, bit 7 = done */
static u32 crc(const u8 *p, int n)
{
	u32 c = 0xffff; int i;
	while (n--) { c ^= *p++; for (i = 0; i < 8; i++) c = c & 1 ? c >> 1 ^ 0x8408 : c >> 1; }
	return ~c & 0xffff;                   /* low byte first in the file */
}
static int own(const char *ext_of)        /* the note with this name, made if there is none; names in the Pak's letters */
{
	Note w; int i;
	memset(&w, 0, sizeof w); memset(w.name, 0x0f, 16);
	for (i = 0; ext_of[i]; i++) w.name[i] = ext_of[i] == ' ' ? 0x0f : ext_of[i] - 'A' + 0x1a;
	w.used = 1; w.size = BLOCK; w.company = 0x3532; w.game = 0x4E544145u;
	for (i = 0; i < NOTES; i++) if (dir.n[i].used && dir.n[i].company == w.company && dir.n[i].game == w.game && dir.n[i].size == BLOCK && !memcmp(dir.n[i].name, w.name, 16)) return i;
	for (i = 0; i < NOTES && dir.n[i].used; i++) { }
	if (i == NOTES || pages() + BLOCK / 256 > PAGES) return -1;
	free(data[i]); if (!(data[i] = (u8 *)calloc(1, BLOCK))) return -1;
	dir.n[i] = w;
	return i;
}
int tz_autosave(void)
{
	u8 b[BLOCK]; u32 c; int i, k, other = 0;
	if (!tz_level_done) return 0;
	tz_level_done = 0;
	memset(b, 0, sizeof b);
	b[5] = 0x7b; tz_read(b + 6, PROGRESS, 20); tz_read(b + 0x1a, PROGRESS, 72);
	c = crc(b + 2, BLOCK - 2); b[0] = (u8)c; b[1] = (u8)(c >> 8);
	if ((i = own("TARZAN AUTO")) < 0) { tzp_log("auto save: the Controller Pak is full"); return 0; }
	/* levels done there but not here: another game's progress. It is kept under a second name. */
	for (k = 0; k < 22; k++) if (data[i][DONE_AT + k * 2] & ~b[DONE_AT + k * 2] & 0x80) other = 1;
	if (other && (k = own("TARZAN OLD")) >= 0) memcpy(data[k], data[i], BLOCK);
	memcpy(data[i], b, BLOCK);
	dirty = 1; tz_save_flush();
	tzp_log("auto save: level %d done, next stage %d%s", (signed char)b[0x1a + 0x15], (signed char)b[0x1a + 0x17], other ? ", the other game's save kept" : "");
	return !dirty;
}

static u32 check(u32 pfs)
{
	if (!(LW(pfs) & 1)) return PFS_ERR_INVALID;
	return PFS_CHANNEL(pfs) == PAK_PORT ? 0 : PFS_ERR_NOPACK;
}
u32 hle_osPfsIsPlug(u32 mq, u32 pat) { (void)mq; SB(pat, 1 << PAK_PORT); return 0; }
u32 hle_osPfsInitPak(u32 mq, u32 pfs, u32 ch)
{
	SW(pfs, 0); SW(pfs + 4, mq); SW(pfs + 8, ch);
	if (ch != PAK_PORT) return ch == RUMBLE_PORT ? PFS_ERR_ID_FATAL : PFS_ERR_NOPACK;   /* a Rumble Pak has no file system */
	SW(pfs, 1);
	return 0;
}
u32 hle_osPfsRepairId(u32 p, u32 b, u32 c, u32 d) { (void)b; (void)c; (void)d; return check(p); }
u32 hle_osPfsChecker(u32 p, u32 b, u32 c, u32 d) { (void)b; (void)c; (void)d; return check(p); }
u32 hle_osPfsFreeBlocks(u32 p, u32 out, u32 c) { u32 e = check(p); (void)c; if (!e) SW(out, (PAGES - pages()) * 256); return e; }
u32 hle_osPfsNumFiles(u32 p, u32 max, u32 used)
{
	u32 e = check(p), n = 0; int i;
	if (e) return e;
	for (i = 0; i < NOTES; i++) n += dir.n[i].used;
	SW(max, NOTES); SW(used, n);
	return 0;
}
static int find(u32 company, u32 game, u32 name, u32 ext)
{
	u8 nm[16], ex[4]; int i;
	tz_read(nm, name, 16); tz_read(ex, ext, 4);
	for (i = 0; i < NOTES; i++)
		if (dir.n[i].used && dir.n[i].company == (u16)company && dir.n[i].game == game && !memcmp(dir.n[i].name, nm, 16) && !memcmp(dir.n[i].ext, ex, 4)) return i;
	return -1;
}
u32 hle_osPfsFindFile(u32 p, u32 company, u32 game, u32 name)
{
	u32 e = check(p); int i;
	if (e) return e;
	i = find(company, game, name, ARG5);
	SW(ARG6, i);
	return i < 0 ? PFS_ERR_INVALID : 0;
}
u32 hle_osPfsAllocateFile(u32 p, u32 company, u32 game, u32 name)
{
	u32 ext = ARG5, size = (ARG6 + 255) & ~255u, out = ARG7, e = check(p); int i;
	if (e) return e;
	if (find(company, game, name, ext) >= 0) return PFS_ERR_EXIST;
	for (i = 0; i < NOTES && dir.n[i].used; i++) { }
	if (i == NOTES) { SW(out, -1); return PFS_ERR_DIR_FULL; }
	if (!size || pages() + size / 256 > PAGES) return PFS_ERR_DATA_FULL;
	free(data[i]);
	if (!(data[i] = (u8 *)calloc(1, size))) return PFS_ERR_DATA_FULL;
	dir.n[i].used = 1; dir.n[i].size = size; dir.n[i].company = (u16)company; dir.n[i].game = game;
	tz_read(dir.n[i].name, name, 16); tz_read(dir.n[i].ext, ext, 4);
	SW(out, i);
	dirty = 1;
	return 0;
}
u32 hle_osPfsDeleteFile(u32 p, u32 company, u32 game, u32 name)
{
	u32 e = check(p); int i;
	if (e) return e;
	if ((i = find(company, game, name, ARG5)) < 0) return PFS_ERR_INVALID;
	dir.n[i].used = 0; free(data[i]); data[i] = 0; dirty = 1;
	return 0;
}
u32 hle_osPfsReadWriteFile(u32 p, u32 no, u32 write, u32 off)
{
	u32 n = ARG5, a = ARG6, e = check(p);
	if (e) return e;
	if (no >= NOTES || !dir.n[no].used || off > dir.n[no].size || n > dir.n[no].size - off) return PFS_ERR_INVALID;
	if (write & 0xff) { tz_read(data[no] + off, a, n); dirty = 1; }
	else tz_write(a, data[no] + off, n);
	return 0;
}
u32 hle_osPfsFileState(u32 p, u32 no, u32 st, u32 d)
{
	u32 e = check(p);
	(void)d;
	if (e) return e;
	if (no >= NOTES || !dir.n[no].used) return PFS_ERR_INVALID;
	SW(st, dir.n[no].size); SW(st + 4, dir.n[no].game); SH(st + 8, dir.n[no].company);
	tz_write(st + 10, dir.n[no].ext, 4); tz_write(st + 14, dir.n[no].name, 16);
	return 0;
}
