/*
 * sdl_e7.c -- the part of SDL2 the wrapper uses that the phone's static SDL (a "minimal
 * UNIX" build: timers, threads, mutexes, the event queue; dummy video/audio) lacks, as
 * --wrap replacements: the window and its GL context (owned by the Qt frontend), the sound
 * device (the game's mixer is pulled on its own thread into a ring that Qt drains), message
 * boxes, and one virtual joystick, the tilted phone, with the touch buttons as its buttons.
 * Keys and fingers come from Qt as ordinary SDL events through SDL_PushEvent.
 */
#include <SDL2/SDL.h>
#include <GLES2/gl2.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sched.h>
#include "e7_host.h"

int nfs_main(int argc, char **argv);       /* Wrapper.c's main(), renamed with -Dmain=nfs_main */

/* ---- debug trace (E7_TRACE=1 builds) -------------------------------------- */
#ifdef E7_TRACE
#include <stdio.h>
extern volatile int e7_audio_fill;
extern volatile unsigned e7_timer_started, e7_timer_ticks;
extern volatile unsigned e7_texture_phase, e7_texture_uploads;
volatile unsigned e7_tr_ring[256], e7_tr_pos;
static volatile unsigned e7_mix_blocks;
static void *trace_thread(void *arg)
{
	unsigned sample;
	(void)arg;
	for (sample = 0; sample < 30; ++sample)
	{
		unsigned pos, i;
		FILE *f;
		SDL_Delay(1000);
		pos = e7_tr_pos;
		f = fopen("e7trace.txt", "a");
		if (!f)
			continue;
		fprintf(f, "t=%u calls=%u timer=%u/%u mixer=%u audio=%d texture=%u/%u last:",
		        SDL_GetTicks(), pos, e7_timer_started, e7_timer_ticks, e7_mix_blocks,
		        e7_audio_fill, e7_texture_uploads, e7_texture_phase);
		for (i = pos > 48 ? pos - 48 : 0; i != pos; ++i)
			fprintf(f, " %u", e7_tr_ring[i & 255]);
		fprintf(f, "\n");
		fclose(f);
	}
	return NULL;
}
#endif

/* ---- entry --------------------------------------------------------------- */

int e7_game_main(const char *datadir)
{
	static char arg0[] = "nfs2se";
	char *argv[2] = { arg0, NULL };
	if (datadir && *datadir && chdir(datadir) != 0)
	{
		e7host_message("Need For Speed II SE", "Can't enter the game folder.", 2);
		return -1;
	}
#ifdef E7_TRACE
	{
		pthread_t t;
		remove("e7trace.txt");
		if (pthread_create(&t, NULL, trace_thread, NULL) == 0)
			pthread_detach(t);
	}
#endif
	return nfs_main(1, argv);
}

/* The race loop calls this while it waits for the next 60 Hz game tick (it used to spin there,
 * see e7/opt/optimize.py, pass "idle"): give the one core to the GUI thread (input, sound) and
 * the GL driver instead. A yield, not a sleep: Symbian's sleep granularity could miss the tick. */
void nfs_idle(void)
{
	sched_yield();
}

/* ---- collisions -> the vibra motor ------------------------------------- */
/* Every force-feedback jolt of the game, whatever the controls (optimize.py pass "ff").
 * The game scales them by the impact: wall and car hits 7000 / 400 ms (slow) .. 9000 / 300 ..
 * 10000 / 200 ms (fast), scrapes along a wall 8000 / 90 ms, smaller bumps from 4200, crashes
 * up to 650 ms. A wheel wants a hard hit short and sharp; the phone's motor needs time to
 * spin up, so here the strength and the length both grow with the hit:
 *   scrape: a light tick; light hit: weak and short; heavy hit: full and longer;
 *   a long jolt (>= 500 ms, the big crashes): a long buzz on top. */
void e7_ff_jolt(int32_t dir, int32_t ms, int32_t mag)
{
	int level, len;
	(void)dir;
	if (mag <= 0 || ms <= 0)
		return;
	if (mag > 10000)
		mag = 10000;
	if (ms < 150)
	{
		level = mag / 250;                 /* 8000 -> 32 */
		len = 70;
	}
	else
	{
		level = (mag - 5000) / 50;         /* 7000 -> 40, 9000 -> 80, 10000 -> 100 */
		if (level < 15)
			level = 15;
		len = 60 + level * 24 / 10;        /* 156 .. 300 ms */
		if (ms >= 500 && len < 450)
			len = 450;
	}
	e7vibra_pulse(len, level);
}

/* ---- init: only timers and events are real ------------------------------- */

int __wrap_SDL_Init(Uint32 flags)
{
	extern int __real_SDL_Init(Uint32);
	return __real_SDL_Init(flags & (SDL_INIT_TIMER | SDL_INIT_EVENTS));
}
int __wrap_SDL_InitSubSystem(Uint32 flags)
{
	extern int __real_SDL_InitSubSystem(Uint32);
	return __real_SDL_InitSubSystem(flags & (SDL_INIT_TIMER | SDL_INIT_EVENTS));
}

/* ---- window and GL ------------------------------------------------------- */

static int s_window;

int __wrap_SDL_GL_SetAttribute(SDL_GLattr a, int v) { (void)a; (void)v; return 0; }

SDL_Window *__wrap_SDL_CreateWindow(const char *title, int x, int y, int w, int h, Uint32 flags)
{
	(void)title; (void)x; (void)y; (void)w; (void)h; (void)flags;
	s_window = 1;
	return (SDL_Window *)&s_window;
}
void __wrap_SDL_DestroyWindow(SDL_Window *win) { (void)win; s_window = 0; }
void __wrap_SDL_GetWindowSize(SDL_Window *win, int *w, int *h)
{
	int ww, hh;
	(void)win;
	e7host_get_size(&ww, &hh);
	if (w) *w = ww;
	if (h) *h = hh;
}
void __wrap_SDL_GL_GetDrawableSize(SDL_Window *win, int *w, int *h) { __wrap_SDL_GetWindowSize(win, w, h); }
int __wrap_SDL_SetWindowFullscreen(SDL_Window *win, Uint32 flags) { (void)win; (void)flags; return 0; }
Uint32 __wrap_SDL_GetWindowFlags(SDL_Window *win) { (void)win; return SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN_DESKTOP; }
void __wrap_SDL_SetWindowIcon(SDL_Window *win, SDL_Surface *icon) { (void)win; (void)icon; }
int __wrap_SDL_ShowCursor(int toggle) { (void)toggle; return 0; }
void __wrap_SDL_WarpMouseInWindow(SDL_Window *win, int x, int y) { (void)win; (void)x; (void)y; }
SDL_TouchDeviceType __wrap_SDL_GetTouchDeviceType(SDL_TouchID id) { (void)id; return SDL_TOUCH_DEVICE_DIRECT; }

SDL_GLContext __wrap_SDL_GL_CreateContext(SDL_Window *win)
{
	(void)win;
	if (!e7host_gl_make_current())
		return NULL;
	return (SDL_GLContext)&s_window;
}
void __wrap_SDL_GL_DeleteContext(SDL_GLContext ctx) { (void)ctx; e7host_gl_done_current(); }
int __wrap_SDL_GL_SetSwapInterval(int interval) { (void)interval; return 0; }   /* the widget's format decides */
void __wrap_SDL_GL_SwapWindow(SDL_Window *win) { (void)win; e7host_gl_swap(); }

/* The renderer saves and restores the viewport and scissor box around every swap with
 * glGetIntegerv. Not every GLES2 implementation (EKA2L1's, for one) answers those queries, and
 * restoring zeros draws nothing, so they are tracked here instead -- also a driver round trip
 * less per frame. */
void __real_glViewport(GLint, GLint, GLsizei, GLsizei);
void __real_glScissor(GLint, GLint, GLsizei, GLsizei);
void __real_glGetIntegerv(GLenum, GLint *);
static GLint s_vp[4], s_sc[4];
void __wrap_glViewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
	s_vp[0] = x; s_vp[1] = y; s_vp[2] = w; s_vp[3] = h;
	__real_glViewport(x, y, w, h);
}
void __wrap_glScissor(GLint x, GLint y, GLsizei w, GLsizei h)
{
	s_sc[0] = x; s_sc[1] = y; s_sc[2] = w; s_sc[3] = h;
	__real_glScissor(x, y, w, h);
}
void __wrap_glGetIntegerv(GLenum pname, GLint *v)
{
	if (pname == GL_VIEWPORT) memcpy(v, s_vp, sizeof s_vp);
	else if (pname == GL_SCISSOR_BOX) memcpy(v, s_sc, sizeof s_sc);
	else __real_glGetIntegerv(pname, v);
}

/* libGLESv2 is linked directly: a name -> address table of what the renderer asks for */
#define P(f) { #f, (void *)f },
void *__wrap_SDL_GL_GetProcAddress(const char *name)
{
	static const struct { const char *name; void *fn; } procs[] = {
		P(glGetShaderiv) P(glGetProgramiv) P(glGetShaderInfoLog) P(glGetProgramInfoLog)
		P(glCreateShader) P(glDeleteShader) P(glShaderSource) P(glCompileShader)
		P(glCreateProgram) P(glDeleteProgram) P(glAttachShader) P(glLinkProgram)
		P(glGetAttribLocation) P(glGetUniformLocation) P(glUseProgram) P(glUniform1i)
		P(glUniformMatrix4fv) P(glVertexAttribPointer) P(glUniform3f) P(glUniform1f)
		P(glEnableVertexAttribArray) P(glDisableVertexAttribArray) P(glGenFramebuffers)
		P(glBindFramebuffer) P(glFramebufferTexture2D) P(glGenRenderbuffers)
		P(glBindRenderbuffer) P(glRenderbufferStorage) P(glFramebufferRenderbuffer)
		P(glCheckFramebufferStatus) P(glDeleteFramebuffers) P(glDeleteRenderbuffers)
	};
	unsigned i;
	for (i = 0; i < sizeof procs / sizeof *procs; ++i)
		if (strcmp(procs[i].name, name) == 0)
			return procs[i].fn;
	return NULL;
}

/* ---- message boxes ------------------------------------------------------- */

int __wrap_SDL_ShowSimpleMessageBox(Uint32 flags, const char *title, const char *msg, SDL_Window *win)
{
	(void)win;
	e7host_message(title, msg, (flags & SDL_MESSAGEBOX_ERROR) ? 2 : (flags & SDL_MESSAGEBOX_WARNING) ? 1 : 0);
	return 0;
}
int __wrap_SDL_ShowMessageBox(const SDL_MessageBoxData *d, int *buttonid)
{
	int i, def = 0;
	e7host_message(d->title, d->message, (d->flags & SDL_MESSAGEBOX_ERROR) ? 2 : (d->flags & SDL_MESSAGEBOX_WARNING) ? 1 : 0);
	for (i = 0; i < d->numbuttons; ++i)
		if (d->buttons[i].flags & SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT)
			def = d->buttons[i].buttonid;
	if (buttonid) *buttonid = def;
	return 0;
}

/* ---- sound: the game's callback runs on our own thread, into a ring ------- */

#define RING 32768                             /* bytes: ~185 ms at 22050 Hz stereo */
static unsigned char s_ring[RING];
static int s_rd, s_wr, s_fill;                 /* guarded by s_rmx */
static pthread_mutex_t s_rmx = PTHREAD_MUTEX_INITIALIZER;
static SDL_AudioSpec s_spec;
static volatile int s_arun, s_apaused;
static pthread_t s_athread;
static int s_aopen;

/* The mixer is paced by the clock, not by the output: the game waits for sounds to end (the race
 * start waits for one), so the mixer must advance in real time even when the audio output stalls
 * (EKA2L1, a busy DevSound, the app in the background). It keeps LEAD_MS of sound ahead of real
 * time; when the output falls a whole ring behind, the oldest sound is dropped. */
#define LEAD_MS 100
volatile int e7_audio_fill;                    /* debug: the ring fill, for the trace */
static void *audio_thread(void *arg)
{
	unsigned char tmp[4096];
	const int len = (int)(s_spec.samples * s_spec.channels * 2);
	const unsigned bps = (unsigned)s_spec.freq * 4;   /* bytes per second, 16-bit stereo */
	unsigned t0 = 0;
	unsigned long long made = 0;                   /* bytes produced since t0 */
	(void)arg;
	if (len > (int)sizeof tmp)
		return NULL;
	while (s_arun)
	{
		unsigned now;
		if (s_apaused)
		{
			t0 = 0;
			SDL_Delay(5);
			continue;
		}
		now = SDL_GetTicks();
		if (!t0)
		{
			t0 = now;
			made = 0;
		}
		if (made > (unsigned long long)(now - t0 + LEAD_MS) * bps / 1000)
		{
			SDL_Delay(5);
			continue;
		}
		memset(tmp, 0, len);
		s_spec.callback(s_spec.userdata, tmp, len);
#ifdef E7_TRACE
		++e7_mix_blocks;
#endif
		made += len;
		pthread_mutex_lock(&s_rmx);
		{
			int n;
			if (RING - s_fill < len)
			{
				/* the output is a ring behind: drop the oldest */
				const int drop = len - (RING - s_fill);
				s_rd = (s_rd + drop) % RING;
				s_fill -= drop;
			}
			for (n = 0; n < len; ++n)
			{
				s_ring[s_wr] = tmp[n];
				s_wr = (s_wr + 1) % RING;
			}
			s_fill += len;
			e7_audio_fill = s_fill;
		}
		pthread_mutex_unlock(&s_rmx);
	}
	return NULL;
}

SDL_AudioDeviceID __wrap_SDL_OpenAudioDevice(const char *name, int iscapture, const SDL_AudioSpec *want,
                                             SDL_AudioSpec *have, int allowed)
{
	(void)name; (void)allowed;
	if (iscapture || !want || want->freq <= 0 || want->channels != 2
	    || want->format != AUDIO_S16SYS || !want->callback || !want->samples
	    || want->samples * 4 > 4096)
		return 0;
	if (s_aopen)
		return 0;
	s_spec = *want;
	pthread_mutex_lock(&s_rmx);
	s_rd = s_wr = s_fill = 0;
	pthread_mutex_unlock(&s_rmx);
	s_apaused = 1;
	s_arun = 1;
	if (pthread_create(&s_athread, NULL, audio_thread, NULL) != 0)
	{
		s_arun = 0;
		return 0;
	}
	if (!e7host_audio_open(want->freq))
	{
		s_arun = 0;
		pthread_join(s_athread, NULL);
		return 0;
	}
	if (have) *have = *want;                  /* the frontend resamples */
	s_aopen = 1;
	return 1;
}
void __wrap_SDL_PauseAudioDevice(SDL_AudioDeviceID dev, int pause_on) { (void)dev; s_apaused = pause_on; }
void __wrap_SDL_CloseAudioDevice(SDL_AudioDeviceID dev)
{
	(void)dev;
	if (!s_aopen) return;
	s_arun = 0;
	pthread_join(s_athread, NULL);
	e7host_audio_close();
	s_aopen = 0;
}

int e7_audio_pull(char *dst, int maxbytes)
{
	int n;
	pthread_mutex_lock(&s_rmx);
	n = s_fill < maxbytes ? s_fill : maxbytes;
	{
		int i;
		for (i = 0; i < n; ++i)
		{
			dst[i] = (char)s_ring[s_rd];
			s_rd = (s_rd + 1) % RING;
		}
	}
	s_fill -= n;
	pthread_mutex_unlock(&s_rmx);
	return n;
}

/* ---- the virtual joystick: the tilted phone ------------------------------ */

#define JOY_BUTTONS 8
static volatile int s_jpresent, s_jsteer;
static volatile unsigned s_jbuttons;
static int s_jopen_token;

void e7_joy_set(int present, int steer, unsigned buttons)
{
	s_jpresent = present;
	s_jsteer = steer;
	s_jbuttons = buttons;
}

int __wrap_SDL_NumJoysticks(void) { return s_jpresent ? 1 : 0; }
const char *__wrap_SDL_JoystickNameForIndex(int i) { return (i == 0 && s_jpresent) ? "E7 Tilt" : NULL; }
const char *__wrap_SDL_JoystickPathForIndex(int i) { return (i == 0 && s_jpresent) ? "e7:tilt" : NULL; }
SDL_Joystick *__wrap_SDL_JoystickOpen(int i) { return (i == 0 && s_jpresent) ? (SDL_Joystick *)&s_jopen_token : NULL; }
void __wrap_SDL_JoystickClose(SDL_Joystick *j) { (void)j; }
SDL_bool __wrap_SDL_JoystickGetAttached(SDL_Joystick *j) { (void)j; return s_jpresent ? SDL_TRUE : SDL_FALSE; }
const char *__wrap_SDL_JoystickName(SDL_Joystick *j) { (void)j; return "E7 Tilt"; }
int __wrap_SDL_JoystickNumAxes(SDL_Joystick *j) { (void)j; return 1; }
int __wrap_SDL_JoystickNumButtons(SDL_Joystick *j) { (void)j; return JOY_BUTTONS; }
int __wrap_SDL_JoystickNumHats(SDL_Joystick *j) { (void)j; return 0; }
volatile unsigned e7_joy_axis_reads;   /* how often the game reads the steering axis */
Sint16 __wrap_SDL_JoystickGetAxis(SDL_Joystick *j, int axis) { (void)j; if (axis == 0) e7_joy_axis_reads++; return axis == 0 ? (Sint16)s_jsteer : 0; }
Uint8 __wrap_SDL_JoystickGetButton(SDL_Joystick *j, int b) { (void)j; return (b >= 0 && b < JOY_BUTTONS) ? (Uint8)((s_jbuttons >> b) & 1) : 0; }
Uint8 __wrap_SDL_JoystickGetHat(SDL_Joystick *j, int h) { (void)j; (void)h; return SDL_HAT_CENTERED; }
void __wrap_SDL_JoystickUpdate(void) { }
int __wrap_SDL_JoystickEventState(int state) { (void)state; return 0; }
/* reported as a game controller so the game uses rumble: the phone's vibra motor */
SDL_JoystickType __wrap_SDL_JoystickGetType(SDL_Joystick *j) { (void)j; return SDL_JOYSTICK_TYPE_GAMECONTROLLER; }
SDL_bool __wrap_SDL_JoystickHasRumble(SDL_Joystick *j) { (void)j; return SDL_TRUE; }
int __wrap_SDL_JoystickRumble(SDL_Joystick *j, Uint16 low, Uint16 high, Uint32 ms)
{
	int level = ((int)low > (int)high ? low : high) * 100 / 65535;
	(void)j;
	if (level <= 0 || ms == 0) return 0;
	e7vibra_pulse(ms > 400 ? 400 : (int)ms, level);
	return 0;
}

/* no force feedback devices */
int __wrap_SDL_NumHaptics(void) { return 0; }
SDL_Haptic *__wrap_SDL_HapticOpenFromJoystick(SDL_Joystick *j) { (void)j; return NULL; }
SDL_Haptic *__wrap_SDL_HapticOpen(int i) { (void)i; return NULL; }
SDL_bool __wrap_SDL_HapticOpened(int i) { (void)i; return SDL_FALSE; }
const char *__wrap_SDL_HapticName(int i) { (void)i; return NULL; }
void __wrap_SDL_HapticClose(SDL_Haptic *h) { (void)h; }

/* ---- events from Qt ------------------------------------------------------ */

void e7_key(int sym, int scancode, int down)
{
	SDL_Event e;
	memset(&e, 0, sizeof e);
	e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
	e.key.state = down ? SDL_PRESSED : SDL_RELEASED;
	e.key.keysym.sym = sym;
	e.key.keysym.scancode = (SDL_Scancode)scancode;
	SDL_PushEvent(&e);
}
void e7_text(const char *utf8)
{
	SDL_Event e;
	memset(&e, 0, sizeof e);
	e.type = SDL_TEXTINPUT;
	strncpy(e.text.text, utf8, sizeof e.text.text - 1);
	SDL_PushEvent(&e);
}
/* Fingers that miss the touch buttons are the mouse: the menus are mouse driven, so a tap on an
 * item moves the cursor there and clicks it (instead of the wrapper's touchpad mode: a drag moves
 * the cursor, a tap is Enter). The first such finger owns the cursor. The game polls the mouse
 * once a frame: a press is reported only after a few polls have seen the cursor at the finger (the item
 * under it lights up first), and a tap shorter than a frame is latched so that it isn't lost. */
#define HOVER_POLLS 4
static volatile int s_mfinger, s_mx, s_my, s_mdown, s_mlatch, s_mseen, s_mlastx, s_mlasty;

/* finger (0..1 of the screen) -> window pixels as the wrapper reads them: it scales the whole
 * window to 640x480, but the picture is 4:3 in the middle of the 16:9 screen (KeepAspectRatio) */
static void finger_to_window(float fx, float fy, int *x, int *y)
{
	int w, h;
	e7host_get_size(&w, &h);
	int vw = w, vh = h;
	if (vw * 3 > vh * 4) vw = vh * 4 / 3; else vh = vw * 3 / 4;
	float gx = (fx * w - (w - vw) / 2) / vw, gy = (fy * h - (h - vh) / 2) / vh;
	gx = gx < 0 ? 0 : gx > 1 ? 1 : gx;
	gy = gy < 0 ? 0 : gy > 1 ? 1 : gy;
	*x = (int)(gx * (w - 1) + 0.5f);
	*y = (int)(gy * (h - 1) + 0.5f);
}
void e7_finger(int id, float x, float y, float dx, float dy, int phase)
{
	(void)dx; (void)dy;
	if (phase == 0 && s_mfinger == 0)
		s_mfinger = id;
	if (id != s_mfinger)
		return;
	if (phase != 2 || x != 0 || y != 0)
	{
		int wx, wy;
		finger_to_window(x, y, &wx, &wy);
		s_mx = wx; s_my = wy;
	}
	if (phase == 0) { s_mseen = 0; s_mdown = 1; s_mlatch = 1; }
	else if (phase == 2) { s_mdown = 0; s_mfinger = 0; }
}
void e7_cancel_touch(void)
{
	s_mlatch = 0;
	s_mdown = 0;
	s_mfinger = 0;
}
Uint32 __wrap_SDL_GetMouseState(int *x, int *y)
{
	if (x) *x = s_mx;
	if (y) *y = s_my;
	return (s_mseen >= HOVER_POLLS && (s_mdown || s_mlatch)) ? SDL_BUTTON_LMASK : 0;
}
/* the game reads the mouse only in its menus: the frontend hides the driving buttons there */
static volatile Uint32 s_mpoll;
int e7_menu_active(void)
{
	const Uint32 t = s_mpoll;
	return t && SDL_GetTicks() - t < 700;
}
Uint32 __wrap_SDL_GetRelativeMouseState(int *x, int *y)
{
	s_mpoll = SDL_GetTicks() | 1;
	const int mx = s_mx, my = s_my;
	if (x) *x = mx - s_mlastx;
	if (y) *y = my - s_mlasty;
	s_mlastx = mx; s_mlasty = my;
	if (s_mseen < HOVER_POLLS)
	{
		/* these polls move the cursor and let the menu light the item under it up (it
		 * follows the cursor a few frames late); the press comes after them. A real motion
		 * is needed for the wrapper to take the position: nudge it on the first poll if the
		 * finger hit the cursor's spot exactly */
		if (s_mseen++ == 0 && x && y && *x == 0 && *y == 0) *x = 1;
		return 0;
	}
	if (s_mdown || s_mlatch)
	{
		s_mlatch = 0;
		return SDL_BUTTON_LMASK;
	}
	return 0;
}
void e7_focus(int active)
{
	SDL_Event e;
	memset(&e, 0, sizeof e);
	e.type = active ? SDL_APP_DIDENTERFOREGROUND : SDL_APP_WILLENTERBACKGROUND;
	SDL_PushEvent(&e);
}
void e7_quit_request(void)
{
	SDL_Event e;
	memset(&e, 0, sizeof e);
	e.type = SDL_QUIT;
	SDL_PushEvent(&e);
}
