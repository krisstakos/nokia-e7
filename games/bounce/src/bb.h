/* Shared by the port's own code. The game (bb_code/bb_data, nr_code) is the
 * original ARM program, placed by the linker; its addresses are written as in
 * the original file and turned into real ones with G(), D() and N(). */
#ifndef BB_H
#define BB_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef uint32_t u32; typedef int32_t s32; typedef uint16_t u16; typedef int16_t s16; typedef uint8_t u8;

extern u8 bb_code[], bb_data[], nr_code[];
#define G(a) ((u32)bb_code + ((a) - 0x8000u))
#define D(a) ((u32)bb_data + ((a) - 0x400000u))
#define N(a) ((u32)nr_code + (a))
#define R32(a) (*(volatile u32 *)(a))
#define RF(a)  (*(volatile float *)(a))
#define R16(a) (*(volatile u16 *)(a))
#define R8(a)  (*(volatile u8 *)(a))
typedef u32 (*fn4)(u32, u32, u32, u32);
#define CALL(f, a, b, c, d) (((fn4)(f))((u32)(a), (u32)(b), (u32)(c), (u32)(d)))
/* a block the game got from us (also filters the garbage in unset fields) */
extern u32 bb_heap_lo, bb_heap_hi;
#define HP(a) ((u32)(a) >= bb_heap_lo && (u32)(a) < bb_heap_hi && !((u32)(a) & 3))

/* logical screen: 2D art is made for 240 lines, 3D is exact on any size */
#define SCR_W 428
#define SCR_H 240

/* ------------------------------------------------ what the host calls */
int  bb_init(const char *pak_file, const char *save_dir);
/* runs the game up to its next picture; 0 when it has ended */
int  bb_frame(void);
void bb_draw(int w, int h);         /* GL context current; returns nothing drawn if !bb_has_picture() */
int  bb_has_picture(void);
enum { K_UP = 0x20000, K_DOWN = 0x40000, K_LEFT = 0x80000, K_RIGHT = 0x100000, K_SELECT = 0x10000,
       K_JUMP = 0x1000000, K_FORM = 0x2000000, K_LSK = 0x1000, K_RSK = 0x2000 };
void bb_keys(u32 down);             /* all keys held now, K_ bits */
void bb_stick(float x, float y);    /* analog move, y up; 0,0 = not used */
void bb_input_kind(int kind);       /* for the tutorial texts: 0 touch, 1 keyboard, 2 gamepad, 3 gamepad with tilt */
int  bb_in_game(void);              /* 1 while the ball is being played */
int  bb_ok_is_softkey(void);        /* this screen has an OK softkey and no list */
int  bb_on_menu_page(void);         /* a menu, not the map or a message */
int  bb_menu_tap(int x, int y);     /* logical coordinates; 1 when it hit something */
int  bb_gl_init(void);              /* once, GL context current; bb_frame() also needs it (textures) */
/* the two entries of ours in the game's Options menu */
int  bb_settings_wanted(void);      /* "Gamepad" was chosen (says so once) */
int  bb_tilt_toggled(void);         /* "Tilt" was chosen (says so once) */
int bb_smooth_toggled(void);        /* "Smoothing" there was chosen */
void bb_show_smooth(int on);        /* sets it, for the menu and gl.c */
extern int bb_smooth;
void bb_show_tilt(int on);          /* what its text says */
typedef struct { u32 tris, verts, batches, sprites, uploads, texBytes; } bb_stats;
extern bb_stats bb_stat;

/* ------------------------------------------------ what the host has */
unsigned long long host_time_us(void);
int  host_audio_queued(void);                   /* samples not played yet, 8000 Hz mono */
void host_audio_write(const s16 *pcm, int samples);
void host_log(const char *line);

/* ------------------------------------------------ inside */
void bb_log(const char *fmt, ...);
void bb_yield(void);
void *bb_i_malloc(u32 n);
void bb_i_free(void *p);
void platform_init(void);
void audio_pump(void);
void input_apply(void);
u32  bb_app(void), bb_flow(void), bb_settings(void), bb_top_scene(void), bb_game_scene(void);
void frame_start(void);
void frame_finish(void);
extern u32 bb_frame_no;
extern float bb_last_dt;
extern u32 bb_framebuffer;
void tex_forget(u32 lo, u32 hi);
const char *bb_save_dir(void);
#ifdef __cplusplus
}
#endif
#endif
