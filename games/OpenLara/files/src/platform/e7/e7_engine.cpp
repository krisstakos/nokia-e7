/*
 * Engine side of the Nokia E7 port. This is the classic OpenLara fixed-point
 * engine (the one that runs on GBA / 3DO / 32X) built through its __GBA_WIN__
 * code path (GBA level data, mono 8-bit mixer), with the software rasterizer
 * replaced by the GLES2 renderer in render_gl.cpp.
 */
#include "game.h"
#include "e7_host.h"
#include "e7vibra.h"

int32 gE7LookX, gE7LookY;
int32 gE7Turn = 256;   // the touch stick's turn speed (fixed/lara.h, e7_limitTurn)

const void* TRACKS_AD4;
const void* TITLE_SCR;
const void* levelData;

int32 fps;
int32 frameIndex = 0;
int32 fpsCounter = 0;
uint32 curSoundBuffer = 0;

extern int8 soundBuffer[2 * SND_SAMPLES + 32];

// render_gl.cpp
#ifdef E7_PROFILE
#include <sys/time.h>
#include <GLES2/gl2.h>
void e7_prof_frame(int32 updUs, int32 renUs);
void e7_prof_scene(int scene);
void e7_gl_begin();
void e7_gl_end();

// camera sweep: every room of the level, 8 view directions each, one frame per view
static int g_sweep = -1;
static int g_loadLevel2;

static bool sweepStep()
{
    if (g_sweep < 0)
        return false;
    if (!players[0] || !players[0]->extraL) { g_sweep = -1; return false; }

    int32 room = g_sweep >> 3;
    if (room >= level.roomsCount) {
        g_sweep = -1;
        e7_prof_scene(0);
        return false;
    }
    int32 dir = g_sweep & 7;
    g_sweep++;

    const RoomInfo* info = rooms[room].info;
    Camera &cam = players[0]->extraL->camera;
    cam.view.room = rooms + room;
    cam.view.pos.x = (info->x << 8) + info->xSectors * 512;
    cam.view.pos.z = (info->z << 8) + info->zSectors * 512;
    cam.view.pos.y = (info->yTop + info->yBottom) / 2;
    matrixSetView(cam.view.pos, 0, dir * 0x2000);
    e7_prof_scene(1000 + room);

    e7_gl_begin();
    gameRender();
    e7_gl_end();
    glFinish();
    e7_prof_frame(0, 0);
    return true;
}
#endif
void e7_gl_set_palette(const uint16* palette);
void e7_gl_set_size(int w, int h);
void e7_gl_set_view_dist(int dist);
void e7_gl_set_screen(int w, int h);
void e7_gl_set_offscreen(int on);
void e7_gl_set_tex_filter(int on);
void e7_gl_begin();
void e7_gl_end();
unsigned int e7_gl_texture();
unsigned int e7_gl_snapshot();
int e7_gl_direct();

// used by render_gl.cpp for one-off captures (inventory / menu backgrounds)
void e7_draw_world()
{
    if (isCutsceneLevel()) {
        drawCinematicRooms();
    } else if (players[0] && players[0]->extraL) {
        drawRooms(&players[0]->extraL->camera);
    }
}

void e7_draw_frame()
{
    gameRender();
}

static char g_data[256];
static char g_user[256];
static int  g_lastTick;
static int  g_started;
static int  g_fpsTime;
static int  g_swapAB;
static unsigned int g_prevCtl;

static void path(char *out, size_t n, const char *dir, const char *name)
{
    snprintf(out, n, "%s/%s", dir, name);
}

static void* readFile(const char *dir, const char *name)
{
    char buf[300];
    path(buf, sizeof(buf), dir, name);
    FILE *f = fopen(buf, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8* data = new uint8[size];
    if (fread(data, 1, size, f) != (size_t)size) {
        delete[] data;
        fclose(f);
        return NULL;
    }
    fclose(f);
    return data;
}

// ---- os layer required by the engine ----------------------------------------

void osSetPalette(const uint16* palette)
{
    e7_gl_set_palette(palette);
}

int32 osGetSystemTimeMS()
{
    return g_lastTick;
}

bool osSaveSettings()
{
    char buf[300];
    path(buf, sizeof(buf), g_user, "settings.dat");
    FILE* f = fopen(buf, "wb");
    if (!f) return false;
    fwrite(&gSettings, sizeof(gSettings), 1, f);
    fclose(f);
    return true;
}

bool osLoadSettings()
{
    char buf[300];
    path(buf, sizeof(buf), g_user, "settings.dat");
    FILE* f = fopen(buf, "rb");
    if (!f) return false;
    uint8 version;
    if (fread(&version, 1, 1, f) != 1 || version != gSettings.version) {
        fclose(f);
        return false;
    }
    bool ok = fread((uint8*)&gSettings + 1, sizeof(gSettings) - 1, 1, f) == 1;
    fclose(f);
    return ok;
}

// ---- save game ----------------------------------------------------------------
// The manual slot (passport, like the GBA) is savegame.dat; the quick-resume slot
// written when the app goes to the background is resume.dat. Both are a SaveGame
// header + item data, written to a temp file first and swapped in with the previous
// file kept as .bak, so a crash / full disk / battery pull never destroys the last
// good save. Loads are validated before anything in memory is touched.

struct SaveSlot {
    const char* file;
    const char* tmp;
    const char* bak;
};

static const SaveSlot SLOT_MANUAL = { "savegame.dat", "savegame.tmp", "savegame.bak" };
static const SaveSlot SLOT_RESUME = { "resume.dat",   "resume.tmp",   "resume.bak"   };

// the slot the engine's osSaveGame / osLoadGame / osCheckSave use
static const SaveSlot* g_slot = &SLOT_MANUAL;

#define SAVE_FILE   g_slot->file
#define SAVE_TMP    g_slot->tmp
#define SAVE_BAK    g_slot->bak

static bool saveHeaderValid(const SaveGame &h)
{
    return h.version == SAVEGAME_VER
        && h.dataSize > 0
        && h.dataSize <= sizeof(gSaveData)
        && h.level < LVL_LOAD;
}

// reads and validates a whole save file into hdr / data
static bool readSave(const char* name, SaveGame &hdr, uint8* data)
{
    char buf[300];
    path(buf, sizeof(buf), g_user, name);
    FILE* f = fopen(buf, "rb");
    if (!f) return false;

    bool ok = fread(&hdr, sizeof(hdr), 1, f) == 1
           && saveHeaderValid(hdr)
           && fread(data, hdr.dataSize, 1, f) == 1;

    // nothing may follow the item data
    if (ok) {
        uint8 extra;
        ok = fread(&extra, 1, 1, f) == 0;
    }
    fclose(f);
    return ok;
}

bool osCheckSave()
{
    static uint8 tmpData[sizeof(gSaveData)];
    SaveGame hdr;
    return readSave(SAVE_FILE, hdr, tmpData) || readSave(SAVE_BAK, hdr, tmpData);
}

bool osSaveGame()
{
    if (!saveHeaderValid(gSaveGame))
        return false;

    char tmpPath[300], datPath[300], bakPath[300];
    path(tmpPath, sizeof(tmpPath), g_user, SAVE_TMP);
    path(datPath, sizeof(datPath), g_user, SAVE_FILE);
    path(bakPath, sizeof(bakPath), g_user, SAVE_BAK);

    FILE* f = fopen(tmpPath, "wb");
    if (!f) return false;
    bool ok = fwrite(&gSaveGame, sizeof(gSaveGame), 1, f) == 1
           && fwrite(gSaveData, gSaveGame.dataSize, 1, f) == 1
           && fflush(f) == 0;
    ok = (fclose(f) == 0) && ok;

    if (ok)
    {
        // verify what actually landed on the card
        static uint8 check[sizeof(gSaveData)];
        SaveGame hdr;
        ok = readSave(SAVE_TMP, hdr, check)
          && memcmp(&hdr, &gSaveGame, sizeof(hdr)) == 0
          && memcmp(check, gSaveData, hdr.dataSize) == 0;
    }

    if (!ok) {
        remove(tmpPath);
        return false;
    }

    // dat -> bak, tmp -> dat (rename does not replace an existing file everywhere)
    remove(bakPath);
    rename(datPath, bakPath);
    if (rename(tmpPath, datPath) != 0)
    {
        rename(bakPath, datPath);   // put the old save back
        remove(tmpPath);
        return false;
    }
    return true;
}

bool osLoadGame()
{
    static uint8 data[sizeof(gSaveData)];
    SaveGame hdr;

    if (!readSave(SAVE_FILE, hdr, data) && !readSave(SAVE_BAK, hdr, data))
        return false;   // gSaveGame / gSaveData stay untouched

    gSaveGame = hdr;
    memcpy(gSaveData, data, hdr.dataSize);
    return true;
}

// Lara is hit or smashes into a wall: a short buzz (on/off + strength: e7vibra_config)
void osJoyVibrate(int32 index, int32 L, int32 R)
{
    if (index == 0) e7vibra_pulse(220, X_MAX(L, R) * 100 / 255);
}

const void* osLoadScreen(LevelID id)
{
    return TITLE_SCR;
}

const void* osLoadLevel(LevelID id)
{
    char name[64];
    snprintf(name, sizeof(name), "data/%s.PKD", (const char*)gLevelInfo[id].data);

    void* data = readFile(g_data, name);
    if (!data)
        return NULL;

    delete[] (uint8*)levelData;
    levelData = data;

    if (!TRACKS_AD4)
        TRACKS_AD4 = readFile(g_data, "data/TRACKS.AD4"); // optional: no music without it

    if (!TITLE_SCR)
    {
        TITLE_SCR = readFile(g_data, "data/TITLE.SCR");
        if (!TITLE_SCR)
            return NULL;
    }

    return levelData;
}

// ---- host API --------------------------------------------------------------

extern "C" {

// ---- quick resume -------------------------------------------------------------

static void removeSlot(const SaveSlot &slot)
{
    char buf[300];
    path(buf, sizeof(buf), g_user, slot.file); remove(buf);
    path(buf, sizeof(buf), g_user, slot.bak);  remove(buf);
    path(buf, sizeof(buf), g_user, slot.tmp);  remove(buf);
}

// writes resume.dat if the game is in a state worth resuming; returns true if written
static bool resumeSave()
{
    if (gLevelID == LVL_TR1_TITLE) {
        removeSlot(SLOT_RESUME);    // back at the title on purpose: next launch starts there
        return false;
    }

    if (gNextLevel != LVL_MAX || isCutsceneLevel() || !players[0] || players[0]->health <= 0)
        return false;               // keep the previous resume point

    // gameSave() fills gSaveGame / gSaveData, which also back the manual slot in
    // memory: keep them as they were
    static uint8 keepData[sizeof(gSaveData)];
    SaveGame keep = gSaveGame;
    memcpy(keepData, gSaveData, sizeof(gSaveData));

    g_slot = &SLOT_RESUME;
    bool ok = gameSave();
    g_slot = &SLOT_MANUAL;

    gSaveGame = keep;
    memcpy(gSaveData, keepData, sizeof(gSaveData));
    return ok;
}

// continues from resume.dat (at launch); returns true if a game was resumed
static bool resumeLoad()
{
    g_slot = &SLOT_RESUME;
    bool ok = osCheckSave() && osLoadGame();
    g_slot = &SLOT_MANUAL;
    if (!ok)
        return false;

    // gameLoad() falls back to the in-memory save if the file vanished meanwhile;
    // it was just read, so this loads the resume point
    gameLoad();

    // the title inventory was open: close it
    inventory.state = INV_STATE_NONE;
    inventory.page = INV_PAGE_MAIN;
    gNextLevel = LVL_MAX;

    // gameLoad() leaves the resume data in gSaveGame / gSaveData; a later failed
    // read of the manual slot must not fall back to it
    gSaveGame.dataSize = 0;
    return players[0] != NULL;
}

int e7_init(const char *datadir, const char *userdir)
{
    snprintf(g_data, sizeof(g_data), "%s", datadir);
    snprintf(g_user, sizeof(g_user), "%s", userdir);

    sndInit();
    gameInit();
    resumeLoad();

    g_started = 1;
    g_lastTick = 0;
    return 1;
}

void e7_suspend(void)
{
    if (!g_started)
        return;
    resumeSave();
}

void e7_shutdown(void)
{
    if (!g_started)
        return;
    resumeSave();
    g_started = 0;
    osSaveSettings();
    gameFree();
}

int e7_frame(int now_ms)
{
    if (!g_started)
        return 0;

    g_lastTick = now_ms;

    // the game logic runs at 30 Hz
    int32 frame = now_ms / 33;
    int32 count = frame - frameIndex;
    if (count <= 0)
        return 0;
    if (frameIndex == 0)
        count = 1;
    frameIndex = frame;

#ifdef E7_PROFILE
    if (g_loadLevel2) { g_loadLevel2 = 0; startLevel(LVL_TR1_2); }
    if (sweepStep()) return 1;
    struct timeval t0, t1, t2;
    gettimeofday(&t0, NULL);
#endif
    gameUpdate(count);
#ifdef E7_PROFILE
    gettimeofday(&t1, NULL);
#endif

    e7_gl_begin();
    gameRender();
    e7_gl_end();
#ifdef E7_PROFILE
    glFinish();
    gettimeofday(&t2, NULL);
    e7_prof_frame(int32((t1.tv_sec - t0.tv_sec) * 1000000 + (t1.tv_usec - t0.tv_usec)) / count,
                  int32((t2.tv_sec - t1.tv_sec) * 1000000 + (t2.tv_usec - t1.tv_usec)));
#endif

    fpsCounter++;
    if (now_ms - g_fpsTime >= 1000)
    {
        fps = fpsCounter * 1000 / (now_ms - g_fpsTime);
        fpsCounter = 0;
        g_fpsTime = now_ms;
    }
    return 1;
}

unsigned int e7_frame_texture(void)
{
    return e7_gl_texture();
}

void e7_set_render_size(int w, int h)
{
    e7_gl_set_size(w, h);
}

void e7_set_view_dist(int sectors)
{
    if (sectors < 4) sectors = 4;
    if (sectors > 20) sectors = 20;
    e7_gl_set_view_dist(sectors << 10);
}

void e7_set_tex_filter(int on)
{
    e7_gl_set_tex_filter(on);
}

void e7_set_offscreen(int on)
{
    e7_gl_set_offscreen(on);
}

void e7_set_screen(int w, int h)
{
    e7_gl_set_screen(w, h);
}

int e7_frame_direct(void)
{
    return e7_gl_direct();
}

unsigned int e7_snapshot(void)
{
    if (!g_started)
        return 0;
    return e7_gl_snapshot();
}

void e7_set_turn(int scale256)
{
    gE7Turn = scale256 < 0 ? 0 : scale256 > 256 ? 256 : scale256;
}

void e7_set_analog_look(float x, float y)
{
    gE7LookX = int32(x * 192);
    gE7LookY = int32(y * 192);
}

void e7_set_controls(unsigned int m, int swap_ab)
{
    if (!g_started)
        return;

    uint32 k = 0;
    if (m & E7_UP)    k |= IK_UP;
    if (m & E7_DOWN)  k |= IK_DOWN;
    if (m & E7_LEFT)  k |= IK_LEFT;
    if (m & E7_RIGHT) k |= IK_RIGHT;
    if (m & E7_MENU)  k |= IK_SELECT;
    if (m & E7_START) k |= IK_START;

    // the GBA scheme: A = action, B = jump, R = walk, L modifies
    // (L+A draw weapons, L+B roll, L+R look)
    gSettings.controls_swap = 0;
    if (m & E7_ACTION) k |= IK_A;
    if (m & E7_JUMP)   k |= IK_B;
    if (m & E7_WALK)   k |= IK_R;
    if (m & E7_LOOK)   k |= IK_L | IK_R;
    if (m & E7_DRAW)   k |= IK_L | IK_A;
    if (m & E7_ROLL)   k |= IK_L | IK_B;

    keys = k;

    // weapon hot keys (edge triggered)
    unsigned int hit = m & ~g_prevCtl;
    g_prevCtl = m;
#ifdef E7_PROFILE
    if ((hit & E7_WEAP4) && g_sweep < 0) g_sweep = 0;
    if (hit & E7_WEAP3) g_loadLevel2 = 1;
#endif
    if (hit & (E7_WEAP1 | E7_WEAP2 | E7_WEAP3 | E7_WEAP4))
    {
        if (players[0] && players[0]->extraL)
        {
            if (hit & E7_WEAP1) players[0]->extraL->goalWeapon = WEAPON_PISTOLS;
            if (hit & E7_WEAP2) players[0]->extraL->goalWeapon = WEAPON_MAGNUMS;
            if (hit & E7_WEAP3) players[0]->extraL->goalWeapon = WEAPON_UZIS;
            if (hit & E7_WEAP4) players[0]->extraL->goalWeapon = WEAPON_SHOTGUN;
        }
    }
}

void e7_set_audio(int sfx, int music)
{
    if (!g_started)
        return;
    gSettings.audio_sfx = sfx ? 1 : 0;
    gSettings.audio_music = music ? 1 : 0;
    if (!music)
        sndStopTrack();
}

int e7_audio_pull(short *dst, int frames)
{
    static int8 block[SND_SAMPLES];
    static int  pos = SND_SAMPLES; // consumed
    int written = 0;

    while (written < frames)
    {
        if (pos >= SND_SAMPLES)
        {
            if (g_started) {
                sndFill(block);
            } else {
                memset(block, SND_ENCODE(0), sizeof(block));
            }
            pos = 0;
        }

        int n = SND_SAMPLES - pos;
        if (n > frames - written)
            n = frames - written;

        for (int i = 0; i < n; i++)
        {
            int v = ((int)(uint8)block[pos + i] - 128) << 8;
            // mono -> stereo
            dst[(written + i) * 2 + 0] = (short)v;
            dst[(written + i) * 2 + 1] = (short)v;
        }
        pos += n;
        written += n;
    }

    return written * 4;
}

int e7_in_game(void)
{
    return g_started && inventory.state == INV_STATE_NONE && inventory.page != INV_PAGE_TITLE;
}

} // extern "C"
