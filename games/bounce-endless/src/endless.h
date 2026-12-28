#ifndef ENDLESS_H
#define ENDLESS_H
#include "bb.h"
typedef struct {
    int on, over, record, lost;             /* being played; the clock has run out; the farthest yet; falling */
    int metres, coins, rings, falls, pieces, level, shifts;
    int score, rate;                        /* the game's score; the same per minute */
    float seconds, passed;
} EndlessRun;
/* Time Trial: a minute, always the same track, best score. Rush: no end, best score per minute.
 * Explore: no end, how far and with how many falls. Survival: rings keep the clock going. */
enum { M_TRIAL, M_RUSH, M_EXPLORE, M_SURVIVAL, MODES };
typedef struct {
    int metres, coins, seconds, runs, unlocked;                 /* Survival, and all runs */
    int mode, trialScore, trialMetres, rushRate, rushMetres, exploreMetres, exploreFalls;
} EndlessBest;
extern EndlessRun bb_run;
extern EndlessBest bb_best;
int endless_awake(u32 scene, int on);       /* around the engine's walk through all objects */
void endless_before(u32 scene), endless_after(u32 scene);
void endless_load(void), endless_save(void);
void camera_shift(const float *d), camera_snap(void);          /* hooks.c */
void endless_draw(void);                    /* our words over the game's picture */
u32 endless_menu_keys(u32 want);             /* the choice of modes on the map takes the keys it needs */
int endless_menu_tap(int x, int y);
void draw_box(float x0, float y0, float x1, float y1, u32 rgba);                      /* draw.c */
void draw_text(float x, float y, float size, int align, float alpha, const char *t);   /* draw.c */
int node_name(u32 node, char *out, int cap);  /* hooks.c */
extern int bb_world;                        /* how the track looks: 0 beans, 1 mushrooms, 2 hypno */
extern unsigned bb_map_seen;                /* the picture in which the map last ran */
extern int bb_map_here;                     /* the ball is on our island: 1, still shut: 2 */
int endless_bot(float *sx, float *sy, float rx, float rz);
#endif
