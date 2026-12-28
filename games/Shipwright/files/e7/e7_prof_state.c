/* Game state for the phone frontend's perf log and sampler (e7/qt/main.cpp) and
 * the headless E7 profile (e7/prof/prof_host.cpp), which have no game headers. */
#include "global.h"

extern PlayState* gPlayState;

/* 0: not in Play (logos, title menu, file select), 1: Play running the title
   attract demo, 2: Play in a save file */
int e7prof_state(void) {
    if (!gPlayState) return 0;
    return gSaveContext.gameMode == GAMEMODE_NORMAL ? 2 : 1;
}

int e7prof_scene(void) {
    return gPlayState ? gPlayState->sceneNum : -1;
}

int e7prof_room(void) {
    return gPlayState ? gPlayState->roomCtx.curRoom.num : -1;
}
