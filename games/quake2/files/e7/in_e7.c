/*
 * in_e7.c -- input for the E7: QWERTY keyboard, multitouch controls, and the
 * on-screen button model the Qt frontend draws.
 *
 *  keyboard : Qt key code -> Quake key number -> the normal bind system, so the
 *             stock "customize controls" menu rebinds everything.
 *  touch    : left side = floating move stick, right side = look drag,
 *             round/rect buttons run console commands (+attack, weapnext ...),
 *             in menus a tap = press the row under the finger.
 */
#include "../client/client.h"
#include <math.h>
#include "../client/qmenu.h"
#include "e7_host.h"

/* ---------------------------------------------------------------------- */
/* defaults for the E7 keyboard, executed after default.cfg                 */

const char *e7_default_cfg =
	"unbind ,\nunbind .\nunbind /\nunbind PGUP\nunbind PGDN\nunbind DEL\nunbind INS\nunbind MOUSE3\n"
	"bind w +forward\n"
	"bind s +back\n"
	"bind a +moveleft\n"
	"bind d +moveright\n"
	"bind UPARROW +forward\n"
	"bind DOWNARROW +back\n"
	"bind LEFTARROW +left\n"
	"bind RIGHTARROW +right\n"
	"bind r +lookup\n"
	"bind v +lookdown\n"
	"bind CTRL +attack\n"
	"bind SPACE +moveup\n"
	"bind c +movedown\n"
	"bind SHIFT +speed\n"
	"bind q weapprev\n"
	"bind e weapnext\n"
	"bind f inven\n"
	"bind z centerview\n"
	"bind x score\n"
	"bind BACKSPACE togglemenu\n"
	"bind TAB inven\n"
	"bind h keyguide\n"
	"set cl_run 1\n"
	"set crosshair 1\n";

/* ---------------------------------------------------------------------- */

cvar_t	*e7_touch;		/* 0 off, 1 auto (hidden while the keyboard is used), 2 always */
cvar_t	*e7_look;
cvar_t	*e7_swap;		/* 1: look on the left, move stick on the right */
cvar_t	*e7_tilt;		/* 0 off, 1 steer (roll turns), 2 steer + pitch */
cvar_t	*e7_tiltsens;	/* 1..10 */
cvar_t	*e7_tiltinv;	/* 1 = flip the direction */
cvar_t	*e7_tvhide;		/* 1: while an HDMI cable is in, only the MENU button is drawn */

/* HDMI TV out: 1 cable in, 0 out, -1 unknown; set by the frontend (e7_tv_out) */
static int		tv_out = -1;

/* accelerometer, m/s^2 in device axes, low-passed; see e7_accel() */
static float	acc[3];
static int		acc_have, acc_calib;
static float	rx, ry, z0;		/* screen-right direction in the device x/y plane, neutral z */		/* degrees per virtual pixel of drag */

extern cvar_t *cl_forwardspeed, *cl_sidespeed;
void CL_WriteConfiguration (void);

#define VW 640
#define VH 360

static int		kbd_mode;			/* a key was used since the last touch */
static int		cur_mode;			/* 0 game, 1 menu, 2 console/other */
static float	look_dx, look_dy;	/* accumulated drag, virtual pixels */
static float motion_yaw, motion_pitch;
static float	stick_f, stick_s;	/* -1..1 */
static float pad_axes[4];
static int pad_connected;
static int pad_key[16];
static unsigned pad_commands;
static unsigned pad_buttons;

enum { R_NONE, R_STICK, R_LOOK, R_BTN, R_TAP };
typedef struct { int used, id, role, btn, x0, y0, x, y; } touch_t;
static touch_t touches[8];

typedef struct {
	short x, y, w, h;
	char round;
	const char *label;
	const char *down, *up;		/* up == NULL: tap button, `down` runs once */
} btndef_t;

static const btndef_t game_btns[] = {
	{ 520, 196, 108, 108, 1, "FIRE",  "+attack",   "-attack" },
	{ 424, 262,  80,  80, 1, "JUMP",  "+moveup",   "-moveup" },
	{ 440, 176,  66,  66, 1, "DUCK",  "+movedown", "-movedown" },
	{ 330,  10,  60,  38, 0, "PREV",  "weapprev",  NULL },
	{ 396,  10,  60,  38, 0, "NEXT",  "weapnext",  NULL },
	{ 462,  10,  60,  38, 0, "USE",   "invuse",    NULL },
	{ 528,  10,  44,  38, 0, "INV",   "inven",     NULL },
	{ 580,  10,  50,  38, 0, "MENU",  "togglemenu", NULL },
};
#define NGAME (int)(sizeof(game_btns)/sizeof(game_btns[0]))
static const btndef_t back_btn = { 10, 306, 96, 44, 0, "BACK", "togglemenu", NULL };

static char pressed[16];

/* Taps shorter than a frame: Qt delivers the press and the release between two
   engine frames, both land in the same command buffer run and cancel out
   (touch "-attack" with no key number wipes the impulse bit; a keyboard tap
   stamped twice in the same millisecond gives +moveup 0 msec). So the release
   of a key or button pressed since the last command frame is held back: it goes
   out at the IN_Commands after next, so CL_SendCmd has seen the press first.
   *_late: 1 = held back, 2 = the press has been through one CL_SendCmd. */
static char	key_new[256], key_late[256];	/* Quake key numbers */
static char	btn_new[16], btn_late[16];		/* game_btns[] */

/* ---- layout: per-button centre + size%, global opacity; edited on screen and
   saved in the archived cvars e7_layout / e7_opacity (so they live in config.cfg) */
static cvar_t	*e7_layout, *e7_opacity;
static short	bx[NGAME], by[NGAME], bs[NGAME];
static int		edit_mode, edit_sel = -1, edit_paused;
enum { R_DRAG = 10 };

static const btndef_t edit_btns[] = {
	{  40, 150, 56, 56, 1, "OP-",   NULL, NULL },
	{ 102, 150, 56, 56, 1, "OP+",   NULL, NULL },
	{ 170, 150, 56, 56, 1, "SZ-",   NULL, NULL },
	{ 232, 150, 56, 56, 1, "SZ+",   NULL, NULL },
	{ 300, 150, 56, 56, 1, "RESET", NULL, NULL },
	{ 362, 150, 56, 56, 1, "DONE",  NULL, NULL },
};
#define NEDIT (int)(sizeof(edit_btns)/sizeof(edit_btns[0]))

static void Layout_Default (void)
{
	int i;
	for (i = 0; i < NGAME; i++)
	{
		bx[i] = game_btns[i].x + game_btns[i].w / 2;
		by[i] = game_btns[i].y + game_btns[i].h / 2;
		bs[i] = 100;
	}
}

static void Layout_Load (void)
{
	const char *p = e7_layout->string;
	int i;

	Layout_Default ();
	for (i = 0; i < NGAME && *p; i++)
	{
		int cx, cy, sz, n = 0;
		if (sscanf (p, "%d,%d,%d;%n", &cx, &cy, &sz, &n) < 3 || n == 0)
			break;
		if (cx >= 0 && cx <= VW && cy >= 0 && cy <= VH && sz >= 40 && sz <= 250)
		{
			bx[i] = cx; by[i] = cy; bs[i] = sz;
		}
		p += n;
	}
}

static void Layout_Save (void)
{
	char buf[256];
	int i, n = 0;

	for (i = 0; i < NGAME; i++)
		n += sprintf (buf + n, "%d,%d,%d;", bx[i], by[i], bs[i]);
	Cvar_Set ("e7_layout", buf);
	CL_WriteConfiguration ();
}

static void Layout_Rect (int i, int *x, int *y, int *w, int *h)
{
	*w = game_btns[i].w * bs[i] / 100;
	*h = game_btns[i].h * bs[i] / 100;
	*x = bx[i] - *w / 2;
	*y = by[i] - *h / 2;
}

static int InRect (int rx, int ry, int rw, int rh, int round, int x, int y, int pad)
{
	if (round)
	{
		int cx = rx + rw / 2, cy = ry + rh / 2, r = rw / 2 + pad;
		return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
	}
	return x >= rx - pad && x < rx + rw + pad && y >= ry - pad && y < ry + rh + pad;
}

static int InGameBtn (int i, int x, int y, int pad)
{
	int rx, ry, rw, rh;
	Layout_Rect (i, &rx, &ry, &rw, &rh);
	return InRect (rx, ry, rw, rh, game_btns[i].round, x, y, pad);
}

/* e7_swapsides 0|1: swap the stick and look areas; the buttons stay where they are */
static void SwapSides_f (void)
{
	int want = Cmd_Argc () > 1 ? atoi (Cmd_Argv (1)) != 0 : !(int) e7_swap->value;

	Cvar_SetValue ("e7_swap", (float) want);
}

/* which side the buttons are on is read from where FIRE (button 0) actually is,
   so it also works for a layout saved by an older version */
int e7_buttons_left (void)
{
	return bx[0] < VW / 2;
}

/* e7_buttonside 0|1: 0 = buttons on the right, 1 = on the left (mirrors the layout) */
static void ButtonSide_f (void)
{
	int want = Cmd_Argc () > 1 ? atoi (Cmd_Argv (1)) != 0 : !e7_buttons_left (), i;

	if (want == e7_buttons_left ())
		return;
	for (i = 0; i < NGAME; i++)
		bx[i] = VW - bx[i];
	Layout_Save ();
}

static float Opacity (void)
{
	float o = e7_opacity ? e7_opacity->value : 1.0f;
	return o < 0.2f ? 0.2f : (o > 1.0f ? 1.0f : o);
}

static int Overlay_Visible (void)
{
	if (edit_mode)
		return 1;
	if (e7_touch->value < 1)
		return 0;
	if (e7_touch->value < 2 && kbd_mode)
		return 0;
	return 1;
}

static int Mode (void)
{
	if (edit_mode) return 3;
	if (cls.key_dest == key_menu) return 1;
	if (cls.key_dest == key_game) return 0;
	return 2;
}

int e7_aim_available(void)
{
	return cls.state == ca_active && Mode() == 0;
}

void e7_motion_aim(int engaged, float yaw, float pitch)
{
	if (engaged) {
		motion_yaw += yaw;
		motion_pitch += pitch;
	} else {
		motion_yaw = motion_pitch = 0;
	}
}

static void ToVirtual (int x, int y, int *vx, int *vy)
{
	int w, h;
	e7host_get_size (&w, &h);
	if (w < 1) w = VW;
	if (h < 1) h = VH;
	*vx = x * VW / w;
	*vy = y * VH / h;
}

static int InBtn (const btndef_t *b, int x, int y)
{
	int pad = 8;
	if (b->round)
	{
		int cx = b->x + b->w / 2, cy = b->y + b->h / 2, r = b->w / 2 + pad;
		return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
	}
	return x >= b->x - pad && x < b->x + b->w + pad && y >= b->y - pad && y < b->y + b->h + pad;
}

static void Cmd (const char *c)
{
	Cbuf_AddText ((char *) c);
	Cbuf_AddText ("\n");
}

static void ReleaseAll (void)
{
	int i;
	for (i = 0; i < 8; i++)
	{
		if (touches[i].used && touches[i].role == R_BTN && touches[i].btn < NGAME && game_btns[touches[i].btn].up)
			Cmd (game_btns[touches[i].btn].up);
		touches[i].used = 0;
	}
	for (i = 0; i < NGAME; i++)
		if (btn_late[i])
			Cmd (game_btns[i].up);
	memset (btn_late, 0, sizeof(btn_late));
	memset (pressed, 0, sizeof(pressed));
	stick_f = stick_s = 0;
}

/* ---------------------------------------------------------------------- */
/* touch                                                                    */

static touch_t *Find (int id)
{
	int i;
	for (i = 0; i < 8; i++)
		if (touches[i].used && touches[i].id == id)
			return &touches[i];
	return NULL;
}

/* ---- edit mode: drag to move, toolbar to resize / fade / reset / finish */
static void Edit_End (void)
{
	Layout_Save ();
	edit_mode = 0;
	edit_sel = -1;
	if (edit_paused)
		Cbuf_AddText ("pause\n");
	edit_paused = 0;
}

static void Edit_Begin_f (void)
{
	if (cls.state != ca_active && cls.state != ca_connected)
	{
		Com_Printf ("start a game first\n");
		return;
	}
	if (e7_touch->value < 1)
		Cvar_SetValue ("e7_touch", 1);
	edit_mode = 1;
	edit_sel = -1;
	if (!Cvar_VariableValue ("paused"))
	{
		Cbuf_AddText ("pause\n");
		edit_paused = 1;
	}
}

static void Edit_Down (touch_t *t, int vx, int vy)
{
	int i;

	for (i = 0; i < NEDIT; i++)
		if (InRect (edit_btns[i].x, edit_btns[i].y, edit_btns[i].w, edit_btns[i].h, 1, vx, vy, 4))
		{
			float o = Opacity ();
			switch (i)
			{
			case 0: Cvar_SetValue ("e7_opacity", o - 0.1f < 0.2f ? 0.2f : o - 0.1f); break;
			case 1: Cvar_SetValue ("e7_opacity", o + 0.1f > 1.0f ? 1.0f : o + 0.1f); break;
			case 2: if (edit_sel >= 0 && bs[edit_sel] > 50)  bs[edit_sel] -= 10; break;
			case 3: if (edit_sel >= 0 && bs[edit_sel] < 200) bs[edit_sel] += 10; break;
			case 4: Layout_Default (); Cvar_SetValue ("e7_opacity", 1.0f); edit_sel = -1; break;
			case 5: Edit_End (); break;
			}
			t->used = 0;
			return;
		}
	for (i = NGAME - 1; i >= 0; i--)
		if (InGameBtn (i, vx, vy, 4))
		{
			edit_sel = i;
			t->role = R_DRAG; t->btn = i;
			t->x0 = vx - bx[i]; t->y0 = vy - by[i];
			return;
		}
	edit_sel = -1;
	t->used = 0;
}

static void Edit_Move (touch_t *t, int vx, int vy)
{
	int i = t->btn, rx, ry, rw, rh, cx, cy;

	Layout_Rect (i, &rx, &ry, &rw, &rh);
	cx = vx - t->x0; cy = vy - t->y0;
	if (cx < rw / 2) cx = rw / 2;
	if (cx > VW - rw / 2) cx = VW - rw / 2;
	if (cy < rh / 2) cy = rh / 2;
	if (cy > VH - rh / 2) cy = VH - rh / 2;
	bx[i] = cx; by[i] = cy;
}

void e7_joystick (int connected, const float axes[4], unsigned buttons)
{
	static const struct {
		const char *down, *up;
		int menu_key;
	} map[] = {
		{ "inven", NULL, 0 }, { NULL, NULL, 0 }, { NULL, NULL, 0 },
		{ NULL, NULL, K_ESCAPE },
		{ "invprev", NULL, K_UPARROW }, { NULL, NULL, K_RIGHTARROW },
		{ "invnext", NULL, K_DOWNARROW }, { NULL, NULL, K_LEFTARROW },
		{ "+movedown 3002", "-movedown 3002", 0 }, { "+attack 3001", "-attack 3001", 0 },
		{ "weapprev", NULL, 0 }, { "weapnext", NULL, 0 },
		{ "invuse", NULL, 0 }, { "+movedown 3003", "-movedown 3003", K_ESCAPE },
		{ "+moveup 3004", "-moveup 3004", K_ENTER }, { "invuse", NULL, 0 }
	};
	int mode = Mode (), i;
	if (connected && !pad_connected) ReleaseAll ();
	if (!connected) buttons = 0;
	for (i = 0; i < (int)(sizeof(map) / sizeof(map[0])); i++)
	{
		unsigned mask = 1u << i;
		int was = (pad_buttons & mask) != 0, now = (buttons & mask) != 0;
		if (was && !now && pad_key[i])
		{
			Key_Event (pad_key[i], false, Sys_Milliseconds ());
			pad_key[i] = 0;
		}
		if ((pad_commands & mask) && (!now || mode != 0))
		{
			Cmd (map[i].up);
			pad_commands &= ~mask;
		}
		if (now && !was)
		{
			int k = i == 3 || mode != 0 ? map[i].menu_key : 0;
			if (k)
			{
				Key_Event (k, true, Sys_Milliseconds ());
				pad_key[i] = k;
			}
			else if (mode == 0 && map[i].down)
			{
				Cmd (map[i].down);
				if (map[i].up) pad_commands |= mask;
			}
		}
	}
	pad_buttons = buttons;
	pad_connected = connected;
	for (i = 0; i < 4; i++) pad_axes[i] = connected ? axes[i] : 0;
}

void e7_touch_up (int id);
void e7_touch_down (int id, int x, int y)
{
	touch_t *t = NULL;
	int i, vx, vy;
	if (pad_connected && Mode () == 0) return;

	kbd_mode = 0;
	if (e7_touch == NULL)
		return;
	/* the phone can lose a finger's release (seen with two fingers down): a new
	   press with a number still held ends the stale touch instead of being
	   ignored, else a stale stick turned every later left-side touch into look */
	if (Find (id))
		e7_touch_up (id);
	for (i = 0; i < 8 && !t; i++)
		if (!touches[i].used) t = &touches[i];
	if (!t)
		return;
	ToVirtual (x, y, &vx, &vy);
	memset (t, 0, sizeof(*t));
	t->used = 1; t->id = id; t->x0 = t->x = vx; t->y0 = t->y = vy;
	t->role = R_NONE;

	if (edit_mode)
	{
		Edit_Down (t, vx, vy);
		return;
	}
	if (Mode () != 0)
	{
		if (Overlay_Visible () && InBtn (&back_btn, vx, vy))
		{
			t->role = R_BTN; t->btn = 100;
			return;
		}
		t->role = R_TAP;
		return;
	}
	if (e7_touch->value < 1)
	{
		t->used = 0;
		return;
	}
	for (i = 0; i < NGAME; i++)
		if (InGameBtn (i, vx, vy, 8))
		{
			t->role = R_BTN; t->btn = i;
			pressed[i] = 1;
			if (btn_late[i])
				btn_late[i] = 0;	/* tapped again before the release went out: still down */
			else
				Cmd (game_btns[i].down);
			btn_new[i] = 1;
			return;
		}
	{
		int stick_taken = 0;
		for (i = 0; i < 8; i++)
			if (touches[i].used && touches[i].role == R_STICK) stick_taken = 1;
		{
			int in_stick_area = e7_swap->value ? (vx >= 360) : (vx < 280);
			t->role = (in_stick_area && !stick_taken) ? R_STICK : R_LOOK;
		}
	}
}

void e7_touch_move (int id, int x, int y)
{
	touch_t *t = Find (id);
	int vx, vy;

	if (!t)
		return;
	ToVirtual (x, y, &vx, &vy);
	if (t->role == R_LOOK)
	{
		look_dx += vx - t->x;
		look_dy += vy - t->y;
	}
	t->x = vx; t->y = vy;
	if (t->role == R_DRAG)
		Edit_Move (t, vx, vy);
	if (t->role == R_STICK)
	{
		const float R = 64.0f;
		float dx = (vx - t->x0) / R, dy = (vy - t->y0) / R, len = (float) sqrt (dx*dx + dy*dy);

		if (len > 1.0f) { dx /= len; dy /= len; len = 1.0f; }
		if (len < 0.15f) { dx = dy = 0; }
		stick_s = dx;
		stick_f = -dy;
	}
}

void e7_touch_up (int id)
{
	touch_t *t = Find (id);

	if (!t)
		return;
	if (t->role == R_STICK)
		stick_f = stick_s = 0;
	else if (t->role == R_BTN)
	{
		if (t->btn == 100)
		{
			int vx = t->x, vy = t->y;
			if (InBtn (&back_btn, vx, vy))
			{
				Key_Event (K_ESCAPE, true, Sys_Milliseconds ());
				Key_Event (K_ESCAPE, false, Sys_Milliseconds ());
			}
		}
		else if (t->btn < NGAME)
		{
			pressed[t->btn] = 0;
			if (game_btns[t->btn].up)
			{
				if (btn_new[t->btn])
					btn_late[t->btn] = 1;
				else
					Cmd (game_btns[t->btn].up);
			}
		}
	}
	else if (t->role == R_TAP)
	{
		int dx = t->x - t->x0, dy = t->y - t->y0;
		if (dx * dx + dy * dy < 20 * 20 && Mode () == 1)
			M_Touch (t->x * (int) viddef.width / VW, t->y * (int) viddef.height / VH);
		else if (Mode () == 2 && dx * dx + dy * dy < 400)
			;	/* console: the BACK button is the way out */
	}
	t->used = 0;
}

/* a new touch sequence (first finger down, Qt's TouchBegin): no finger is
   down any more, so any touch still held lost its release */
void e7_touch_begin (void)
{
	int i;
	for (i = 0; i < 8; i++)
		if (touches[i].used)
			e7_touch_up (touches[i].id);
}

void e7_touch_all_up (void)
{
	ReleaseAll ();
}

/* ---------------------------------------------------------------------- */
/* keyboard                                                                 */

static int Q2Key (int qk)
{
	if (qk >= 'A' && qk <= 'Z') return qk - 'A' + 'a';
	if (qk >= 0x20 && qk <= 0x7e) return qk;
	switch (qk)
	{
	case 0x01000000: return K_ESCAPE;
	case 0x01000001: return K_TAB;
	case 0x01000003: return K_BACKSPACE;
	case 0x01000004: case 0x01000005: case 0x01010000: return K_ENTER;
	case 0x01000006: return K_INS;
	case 0x01000007: return K_DEL;
	case 0x01000008: return K_PAUSE;
	case 0x01000010: return K_HOME;
	case 0x01000011: return K_END;
	case 0x01000012: return K_LEFTARROW;
	case 0x01000013: return K_UPARROW;
	case 0x01000014: return K_RIGHTARROW;
	case 0x01000015: return K_DOWNARROW;
	case 0x01000016: return K_PGUP;
	case 0x01000017: return K_PGDN;
	case 0x01000020: return K_SHIFT;
	case 0x01000021: return K_CTRL;
	case 0x01000023: return K_ALT;
	}
	if (qk >= 0x01000030 && qk <= 0x0100003b) return K_F1 + (qk - 0x01000030);
	return -1;
}

static int pressed_keys[256];

int e7_key_event (int qt_key, int down, int unicode)
{
	int k = Q2Key (qt_key);

	if (k < 0 || e7_touch == NULL)
		return 0;
	/* the E7 has no Esc key: Backspace backs out of menus (except in text fields) */
	if (k == K_BACKSPACE && cls.key_dest == key_menu)
	{
		extern menuframework_s *qmenu_lastdrawn;
		menucommon_s *it = qmenu_lastdrawn ? (menucommon_s *) Menu_ItemAtCursor (qmenu_lastdrawn) : NULL;
		if (!it || it->type != MTYPE_FIELD)
			k = K_ESCAPE;
	}
	if (down)
	{
		kbd_mode = 1;
		key_new[k] = 1;
		if (key_late[k])
		{	/* pressed again before the held-back release went out: still down */
			key_late[k] = 0;
			return 1;
		}
	}
	else if (key_new[k])
	{	/* pressed since the last frame: release after the next one */
		if (pressed_keys[k])
			key_late[k] = 1;
		return 1;
	}
	pressed_keys[k] = down ? 1 : 0;
	Key_Event (k, down ? true : false, Sys_Milliseconds ());
	return 1;
}

void e7_all_keys_up (void)
{
	int i;
	memset (key_late, 0, sizeof(key_late));
	for (i = 0; i < 256; i++)
		if (pressed_keys[i])
		{
			pressed_keys[i] = 0;
			Key_Event (i, false, Sys_Milliseconds ());
		}
}

/* ---------------------------------------------------------------------- */
/* overlay model for the frontend                                           */

static void AddBtn (e7_overlay_t *o, int x, int y, int w, int h, int round, int pressed_, int fixed, const char *label)
{
	e7_btn_t *b;
	if (o->nbtn >= E7_MAX_BTN)
		return;
	b = &o->btn[o->nbtn++];
	b->x = x; b->y = y; b->w = w; b->h = h;
	b->round = round; b->pressed = pressed_; b->fixed = fixed;
	strncpy (b->label, label, sizeof(b->label) - 1);
}

static int TvHide (void)
{
	return tv_out == 1 && e7_tvhide && e7_tvhide->value != 0;
}

void e7_tv_out (int connected)
{
	if (connected == tv_out)
		return;
	tv_out = connected;
	if (e7_tvhide)		/* engine is up */
	{
		Cvar_ForceSet ("e7_hdmi", connected == 1 ? "1" : "0");
		if (connected >= 0)
			Com_Printf ("HDMI %s\n", connected ? "connected: picture mirrored to the TV" : "disconnected");
	}
}

void e7_overlay_get (e7_overlay_t *o)
{
	int i, mode;

	memset (o, 0, sizeof(*o));
	if (!e7_touch)
		return;
	mode = Mode ();
	if (pad_connected && mode == 0) return;
	o->visible = Overlay_Visible ();
	o->opacity = Opacity ();
	o->edit = edit_mode;
	if (!o->visible)
		return;
	/* on the TV: a clean picture, the phone is the controller. Buttons and
	 * stick still work where they are; only MENU is drawn to find the way out */
	if (mode == 0 && TvHide ())
	{
		for (i = 0; i < NGAME; i++)
			if (!strcmp (game_btns[i].label, "MENU"))
			{
				int rx, ry, rw, rh;
				Layout_Rect (i, &rx, &ry, &rw, &rh);
				AddBtn (o, rx, ry, rw, rh, game_btns[i].round, pressed[i], 0, game_btns[i].label);
			}
		return;
	}
	if (mode == 0 || mode == 3)
	{
		for (i = 0; i < NGAME; i++)
		{
			int rx, ry, rw, rh;
			Layout_Rect (i, &rx, &ry, &rw, &rh);
			AddBtn (o, rx, ry, rw, rh, game_btns[i].round, mode == 3 ? i == edit_sel : pressed[i], 0, game_btns[i].label);
		}
		if (mode == 3)
		{
			char info[48];
			for (i = 0; i < NEDIT; i++)
				AddBtn (o, edit_btns[i].x, edit_btns[i].y, edit_btns[i].w, edit_btns[i].h, 1, 0, 1, edit_btns[i].label);
			if (edit_sel >= 0)
				sprintf (info, "#%s  size %d%%  opacity %d%%", game_btns[edit_sel].label, bs[edit_sel], (int) (Opacity () * 100 + 0.5f));
			else
				sprintf (info, "#drag a button  opacity %d%%", (int) (Opacity () * 100 + 0.5f));
			AddBtn (o, 40, 100, 378, 36, 0, 0, 1, info);
		}
		for (i = 0; i < 8; i++)
			if (mode == 0 && touches[i].used && touches[i].role == R_STICK)
			{
				float fx = stick_s, fy = -stick_f;
				o->stick = 1;
				o->sx = touches[i].x0; o->sy = touches[i].y0;
				o->kx = o->sx + (short)(fx * 64); o->ky = o->sy + (short)(fy * 64);
			}
	}
	else
		AddBtn (o, back_btn.x, back_btn.y, back_btn.w, back_btn.h, 0, 0, 1, back_btn.label);
}

/* ---------------------------------------------------------------------- */
/* engine hooks                                                             */

/*
 * Tilt. The phone is held in landscape. The sensor reads the reaction to gravity
 * (z = +9.8 lying face up), so in the x/y plane it points to the screen's top.
 * At calibration that gives "down" d = -a/|a|, and screen-right r = d rotated 90
 * degrees counter-clockwise as seen from the front = (-d.y, d.x). Leaning the
 * right edge down then moves the reading along -r. This way it works whichever
 * way round the phone is landscape.
 */
void e7_accel (float x, float y, float z)
{
	if (!acc_have)
	{
		acc[0] = x; acc[1] = y; acc[2] = z;
		acc_have = 1;
		acc_calib = 1;
	}
	else
	{
		acc[0] += (x - acc[0]) * 0.25f;
		acc[1] += (y - acc[1]) * 0.25f;
		acc[2] += (z - acc[2]) * 0.25f;
	}
}

static void Tilt_Calibrate_f (void)
{
	float l = (float) sqrt (acc[0] * acc[0] + acc[1] * acc[1]);

	if (l > 2.0f)
	{
		float dx = -acc[0] / l, dy = -acc[1] / l;
		rx = -dy; ry = dx;
	}
	else
	{
		rx = 1; ry = 0;			/* held flat: no way to tell, assume portrait axes */
	}
	z0 = acc[2];
	acc_calib = 0;
	Com_Printf ("tilt calibrated\n");
}

static void Tilt_Apply (void)
{
	float roll, pitch, dir, rate;

	if (e7_tilt->value < 1 || !acc_have || Mode () != 0)
		return;
	if (acc_calib)
		Tilt_Calibrate_f ();
	roll = -(acc[0] * rx + acc[1] * ry) / 9.81f;		/* + = right edge down */
	pitch = (acc[2] - z0) / 9.81f;
	dir = e7_tiltinv->value ? -1.0f : 1.0f;
	rate = 200.0f * (e7_tiltsens->value / 5.0f);			/* deg/s at 1 g */

	if (roll > 0.05f) roll -= 0.05f; else if (roll < -0.05f) roll += 0.05f; else roll = 0;
	cl.viewangles[YAW] -= dir * roll * rate * cls.frametime;
	if (e7_tilt->value >= 2)
	{
		if (pitch > 0.06f) pitch -= 0.06f; else if (pitch < -0.06f) pitch += 0.06f; else pitch = 0;
		cl.viewangles[PITCH] += dir * pitch * rate * cls.frametime;
	}
}

/* Esc is special-cased in Key_Event rather than being a command; make one for
   the MENU button and the Backspace bind */
static void ToggleMenu_f (void)
{
	Key_Event (K_ESCAPE, true, Sys_Milliseconds ());
	Key_Event (K_ESCAPE, false, Sys_Milliseconds ());
}

/* ---- vibration: the phone's motor (common/e7vibra, in the Qt frontend) ---- */
void e7vibra_config (int enabled, int strength);
void e7vibra_pulse (int ms, int level);
cvar_t	*e7_vibra;			/* 0/1 */
cvar_t	*e7_vibra_strength;	/* 10..100 % */

static void Vibra_Config (void)
{
	if (e7_vibra)
		e7vibra_config ((int)e7_vibra->value, (int)e7_vibra_strength->value);
}

/* our own weapon fired (cl_fx.c) */
void E7_VibraShot (int weapon, int silenced)
{
	int ms = 60, level = 40;
	switch (weapon)
	{
	case MZ_LOGIN: case MZ_LOGOUT: case MZ_RESPAWN: case MZ_ITEMRESPAWN:
		return;
	case MZ_BLASTER: case MZ_BLUEHYPERBLASTER: case MZ_HYPERBLASTER: case MZ_BLASTER2:
		ms = 40; level = 30; break;
	case MZ_MACHINEGUN: case MZ_CHAINGUN1: case MZ_CHAINGUN2: case MZ_CHAINGUN3:
		ms = 50; level = 45; break;
	case MZ_SHOTGUN: case MZ_SHOTGUN2:
		ms = 100; level = 70; break;
	case MZ_SSHOTGUN:
		ms = 130; level = 90; break;
	case MZ_GRENADE:
		ms = 90; level = 50; break;
	case MZ_ROCKET:
		ms = 120; level = 70; break;
	case MZ_RAILGUN:
		ms = 160; level = 90; break;
	case MZ_BFG:
		ms = 300; level = 100; break;
	}
	if (silenced)
		level /= 2;
	e7vibra_pulse (ms, level);
}

/* an explosion (cl_tent.c): felt within ~600 units, stronger when close */
void E7_VibraExplosion (vec3_t pos, int big)
{
	vec3_t	d;
	float	dist, f;

	VectorSubtract (pos, cl.refdef.vieworg, d);
	dist = VectorLength (d);
	if (dist >= 600)
		return;
	f = 1.0f - dist / 600.0f;
	e7vibra_pulse (big ? 400 : 250, (int)((big ? 100 : 85) * f) + 1);
}

/* lost health since the last frame: a hit, stronger for more damage */
/* ---- screen brightness: fixed while the game is in front (common/e7brightness) ---- */
void e7brightness_apply (int percent);
int  e7brightness_level (void);
cvar_t	*e7_brightness;		/* 0 auto (the light sensor), 1 low, 2 mid, 3 high */

static void Brightness_Frame (void)
{
	static const int levels[4] = { 0, 30, 60, 100 };
	int i = e7_brightness ? (int)e7_brightness->value : 2;
	if (i < 0) i = 0;
	if (i > 3) i = 3;
	if (levels[i] != e7brightness_level ())
		e7brightness_apply (levels[i]);
}

static void Vibra_Frame (void)
{
	static int	last_health = -9999, last_server = -1;
	int			health;

	Vibra_Config ();
	if (cls.state != ca_active || !cl.frame.valid)
	{
		last_health = -9999;
		return;
	}
	health = cl.frame.playerstate.stats[STAT_HEALTH];
	if (cl.servercount != last_server)
	{
		last_server = cl.servercount;
		last_health = health;
	}
	if (last_health != -9999 && health < last_health && last_health > 0)
	{
		int dmg = last_health - health;
		e7vibra_pulse (dmg >= 40 ? 400 : 120 + dmg * 7, dmg >= 30 ? 100 : 40 + dmg * 2);
	}
	last_health = health;
}

void IN_Init (void)
{
	Cmd_AddCommand ("togglemenu", ToggleMenu_f);
	Cmd_AddCommand ("e7_edit", Edit_Begin_f);
	Cmd_AddCommand ("e7_swapsides", SwapSides_f);
	Cmd_AddCommand ("e7_buttonside", ButtonSide_f);
	e7_touch = Cvar_Get ("e7_touch", "1", CVAR_ARCHIVE);
	e7_look = Cvar_Get ("e7_look", "0.4", CVAR_ARCHIVE);
	e7_swap = Cvar_Get ("e7_swap", "0", CVAR_ARCHIVE);
	e7_layout = Cvar_Get ("e7_layout", "", CVAR_ARCHIVE);
	e7_opacity = Cvar_Get ("e7_opacity", "1", CVAR_ARCHIVE);
	Layout_Load ();
	Cvar_Get ("e7_seenguide", "0", CVAR_ARCHIVE);
	/* the layout changed (arrows used to look): re-apply it over an older saved config.cfg */
	if (Cvar_VariableValue ("e7_cfgver") < 2)
	{
		Cbuf_AddText ((char *) e7_default_cfg);
		Cbuf_AddText ("set e7_cfgver 2\n");
	}
	Cvar_Get ("e7_cfgver", "0", CVAR_ARCHIVE);
	e7_tilt = Cvar_Get ("e7_tilt", "0", CVAR_ARCHIVE);
	e7_tiltsens = Cvar_Get ("e7_tiltsens", "5", CVAR_ARCHIVE);
	e7_tiltinv = Cvar_Get ("e7_tiltinv", "0", CVAR_ARCHIVE);
	e7_tvhide = Cvar_Get ("e7_tvhide", "1", CVAR_ARCHIVE);
	e7_vibra = Cvar_Get ("e7_vibra", "1", CVAR_ARCHIVE);
	e7_vibra_strength = Cvar_Get ("e7_vibra_strength", "70", CVAR_ARCHIVE);
	Vibra_Config ();
	e7_brightness = Cvar_Get ("e7_brightness", "2", CVAR_ARCHIVE);
	Cvar_Get ("e7_hdmi", tv_out == 1 ? "1" : "0", CVAR_NOSET);
	Cmd_AddCommand ("e7_calibrate", Tilt_Calibrate_f);
}

void IN_Shutdown (void)
{
}

/* CL_SendCommand, just before Cbuf_Execute and CL_SendCmd */
void IN_Commands (void)
{
	int i;

	/* held-back tap releases (see key_new): out once the press went through a CL_SendCmd */
	for (i = 0; i < 256; i++)
		if (key_late[i] == 2)
		{
			key_late[i] = 0;
			pressed_keys[i] = 0;
			Key_Event (i, false, Sys_Milliseconds ());
		}
		else if (key_late[i])
			key_late[i] = 2;
	for (i = 0; i < NGAME; i++)
		if (btn_late[i] == 2)
		{
			btn_late[i] = 0;
			Cmd (game_btns[i].up);
		}
		else if (btn_late[i])
			btn_late[i] = 2;
	/* presses until now are executed and sent below */
	memset (key_new, 0, sizeof(key_new));
	memset (btn_new, 0, sizeof(btn_new));
}

void IN_Frame (void)
{
	int m = Mode ();
	static int frames;

	Vibra_Frame ();
	Brightness_Frame ();

	/* first launch: show the key guide once the game is up */
	if (++frames == 90 && !Cvar_VariableValue ("e7_seenguide"))
	{
		Cbuf_AddText ("keyguide\nset e7_seenguide 1\n");
	}
	if (m != cur_mode)
	{
		ReleaseAll ();
		cur_mode = m;
	}
}

void IN_Activate (qboolean active)
{
}

void IN_Move (usercmd_t *cmd)
{
	float run = cl_forwardspeed->value * 2;

	if (stick_f != 0 || stick_s != 0)
	{
		/* a little curve: fine control near the centre */
		float f = stick_f * (float) fabs (stick_f) , s = stick_s * (float) fabs (stick_s);
		cmd->forwardmove += (short) (f * run);
		cmd->sidemove += (short) (s * cl_sidespeed->value * 2);
	}
	if (pad_connected && Mode () == 0)
	{
		cmd->forwardmove -= (short)(pad_axes[1] * run);
		cmd->sidemove += (short)(pad_axes[0] * cl_sidespeed->value * 2);
		cl.viewangles[YAW] -= pad_axes[2] * 120 * cls.frametime;
		cl.viewangles[PITCH] += pad_axes[3] * 90 * cls.frametime;
		if (e7_aim_available()) {
			cl.viewangles[YAW] -= motion_yaw;
			cl.viewangles[PITCH] += motion_pitch;
		}
	}
	else Tilt_Apply ();
	motion_yaw = motion_pitch = 0;
	if (look_dx != 0 || look_dy != 0)
	{
		cl.viewangles[YAW] -= look_dx * e7_look->value;
		cl.viewangles[PITCH] += look_dy * e7_look->value;
		look_dx = look_dy = 0;
	}
}

void CDAudio_Activate (qboolean active)
{
}
