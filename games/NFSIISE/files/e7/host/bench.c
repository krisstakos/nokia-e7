/* LD_PRELOAD frame meter for the host reference build: every 200 swaps, prints frames per
 * second and the swapping (game) thread's own CPU time per frame to stderr.
 * Run with GALLIUM_NOOP=1 and the GPU work disappears. The game busy-waits for its 60 Hz
 * tick between frames, so CPU time alone says nothing; BENCH_SPEED=K makes the game's clock
 * (SDL_GetTicks and the 1 ms timer that drives its tick events) run K times faster, so the game
 * never waits and the frame rate measures the cost of the game code itself.
 *   gcc -m32 -shared -fPIC -O2 bench.c -o bench.so -ldl -lpthread */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
#include <pthread.h>
#include <unistd.h>

/* the clock speed starts at 1 and switches to BENCH_SPEED once /tmp/bench_go exists (created
 * when the race is running, so the menus are driven at normal speed; the game's own signal
 * handlers rule out a signal); the game's clock stays continuous */
static volatile double s_k = 1;
static double s_base_real, s_base_virt;
static uint32_t (*s_real_ticks)(void);
static uint32_t real_ticks(void)
{
	if (!s_real_ticks) s_real_ticks = (uint32_t (*)(void))dlsym(RTLD_NEXT, "SDL_GetTicks");
	return s_real_ticks();
}
static double speed(void) { return s_k; }
static void go_fast(void)
{
	const char *e = getenv("BENCH_SPEED");
	const double r = real_ticks();
	s_base_virt = s_base_virt + (r - s_base_real) * s_k;
	s_base_real = r;
	s_k = e ? atof(e) : 4;
	if (s_k <= 0) s_k = 1;
}

uint32_t SDL_GetTicks(void)
{
	return (uint32_t)(s_base_virt + (real_ticks() - s_base_real) * s_k);
}

typedef uint32_t (*TimerCb)(uint32_t, void *);
struct T { TimerCb cb; void *param; uint32_t interval; };
static void *timer_thread(void *a)
{
	struct T *t = a;
	for (;;)
	{
		uint32_t next = t->cb(t->interval, t->param);
		if (!next) return NULL;
		usleep((useconds_t)(next * 1000 / speed()));
	}
}
int SDL_AddTimer(uint32_t interval, TimerCb cb, void *param)
{
	static int id;
	pthread_t th;
	struct T *t = malloc(sizeof *t);
	t->cb = cb; t->param = param; t->interval = interval;
	pthread_create(&th, NULL, timer_thread, t);
	return ++id;
}
int SDL_RemoveTimer(int id) { (void)id; return 1; }

static double now(clockid_t c)
{
	struct timespec t;
	clock_gettime(c, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

/* draw calls per frame: a race frame has hundreds, a menu or loading screen a handful, so a
 * scripted run that missed the race shows up in the numbers */
/* the menu globe is ~3000 vertices, a race frame 9000 and more */
#define RACE_VERTS 6000
static volatile unsigned s_draws, s_verts, s_frameVerts;
void glDrawArrays(unsigned mode, int first, int count)
{
	static void (*real)(unsigned, int, int);
	if (!real)
		real = (void (*)(unsigned, int, int))dlsym(RTLD_NEXT, "glDrawArrays");
	++s_draws;
	s_verts += count;
	s_frameVerts += count;
	real(mode, first, count);
}

void SDL_GL_SwapWindow(void *win)
{
	static void (*real)(void *);
	static int n;
	static double w0, c0;
	if (!real)
		real = (void (*)(void *))dlsym(RTLD_NEXT, "SDL_GL_SwapWindow");
	real(win);
	{
		/* 60 fps until the measurement starts: with the no-op GL driver the menus would run at
		 * thousands of frames per second, and a scripted key press would auto-repeat */
		static double last;
		static int measuring;
		if (!measuring)
		{
			const double t = now(CLOCK_MONOTONIC), wait = last + 1.0 / 60 - t;
			if (wait > 0)
				usleep((useconds_t)(wait * 1e6));
			last = now(CLOCK_MONOTONIC);
			measuring = access("/tmp/bench_go", F_OK) == 0;
		}
	}
	{
		/* /tmp/in_race once the frames look like a race (thousands of vertices; menus and
		 * movies have a few), for the scripts driving the menus */
		static int racing, done;
		racing = s_frameVerts > RACE_VERTS ? racing + 1 : 0;
		s_frameVerts = 0;
		if (racing == 30 && !done)
		{
			FILE *f = fopen("/tmp/in_race", "w");
			if (f)
				fclose(f);
			done = 1;
		}
	}
	{
		static int polled, fast;
		if (!fast && ++polled % 30 == 0 && access("/tmp/bench_go", F_OK) == 0)
		{
			fast = 1;
			go_fast();
			n = 0;                         /* start measuring from here */
		}
	}
	if (n == 0)
	{
		w0 = now(CLOCK_MONOTONIC);
		c0 = now(CLOCK_THREAD_CPUTIME_ID);
		s_draws = 0;
		s_verts = 0;
	}
	if (++n == 201)
	{
		double w = now(CLOCK_MONOTONIC), c = now(CLOCK_THREAD_CPUTIME_ID);
		fprintf(stderr, "bench: %.1f fps, game thread %.3f ms cpu/frame, %u draws/frame, %u vertices/frame\n", 200 / (w - w0), (c - c0) * 1000 / 200, s_draws / 200, s_verts / 200);
		s_draws = 0;
		s_verts = 0;
		n = 1;
		w0 = w;
		c0 = c;
	}
}

/* scripted mouse (run.sh "t:X,Y"): /tmp/mouse holds "x y button" in window pixels; with it
 * present the game sees that instead of the X server's pointer (Xvfb without a window manager
 * doesn't deliver pointer motion reliably) -- the same way the phone feeds touches */
static int mouse_file(int *x, int *y, int *b)
{
	FILE *f = fopen("/tmp/mouse", "r");
	if (!f) return 0;
	int n = fscanf(f, "%d %d %d", x, y, b);
	fclose(f);
	return n == 3;
}
static int s_mx = -1, s_my = -1;
uint32_t SDL_GetMouseState(int *x, int *y)
{
	int mx, my, b;
	if (!mouse_file(&mx, &my, &b))
	{
		static uint32_t (*real)(int *, int *);
		if (!real) real = (uint32_t (*)(int *, int *))dlsym(RTLD_NEXT, "SDL_GetMouseState");
		return real(x, y);
	}
	if (x) *x = mx;
	if (y) *y = my;
	return b ? 1 : 0;
}
uint32_t SDL_GetRelativeMouseState(int *x, int *y)
{
	int mx, my, b;
	if (!mouse_file(&mx, &my, &b))
	{
		static uint32_t (*real)(int *, int *);
		if (!real) real = (uint32_t (*)(int *, int *))dlsym(RTLD_NEXT, "SDL_GetRelativeMouseState");
		return real(x, y);
	}
	if (x) *x = s_mx < 0 ? 0 : mx - s_mx;
	if (y) *y = s_my < 0 ? 0 : my - s_my;
	s_mx = mx; s_my = my;
	return b ? 1 : 0;
}
