/* Headless test build for the PC: virtual time, scripted input, pictures as PPM, sound as WAV.
 *   tarzan-host ROM FRAMES [-o DIR] [-e N] [-s SAVE] [-i "frame+len:hexbuttons[:x:y],..."] [-r WxH] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <signal.h>
#include <execinfo.h>
#include <time.h>
#include <unistd.h>
#include "tarzan.h"
#include "host_gl.h"

void e7prof_frame(void) __attribute__((weak));          /* prof/: once per picture */
void __attribute__((noinline)) e7prof_hot_on(void) { __asm__ volatile(""); }
static uint64_t clk = 1;
static FILE *wav; static uint32_t wavn; static int wavrate = 22050;
static uint32_t frame;
void tzp_log(const char *f, ...) { va_list a; va_start(a, f); printf("[%5u] ", frame); vprintf(f, a); putchar('\n'); va_end(a); fflush(stdout); }
const char *tzp_button_name(int bit) { return bit == TZ_A ? "SPACE" : 0; }
uint64_t tzp_time(void) { return clk += 40; }
void tzp_audio(const int16_t *s, int n, int rate) { if (wav) { fwrite(s, 4, n, wav); wavn += n; wavrate = rate; } }
void tzp_rumble(int on) { static int last = -1; if (on != last) tzp_log("rumble %d", on); last = on; }
static void trace(void) { void *b[48]; fflush(stdout); backtrace_symbols_fd(b, backtrace(b, 48), 1); }
void tzp_fatal(const char *m) { tzp_log("FATAL: %s", m); trace(); _exit(3); }
static void crash(int s) { printf("signal %d at frame %u\n", s, frame); trace(); _exit(4); }

static struct { uint32_t f, n, b; int x, y; } in[256]; static int nin;
static void wavhdr(void)
{
	uint32_t h[11] = { 0x46464952, 36 + wavn * 4, 0x45564157, 0x20746d66, 16, 0x00020001, wavrate, wavrate * 4, 0x00100004, 0x61746164, wavn * 4 };
	fseek(wav, 0, SEEK_SET); fwrite(h, 44, 1, wav); fclose(wav);
}

int main(int argc, char **argv)
{
	const char *dir = "."; const char *save = ""; uint32_t n, every = 0; int i, w = 640, h = 360, c; char p[600]; const char *e;
	static char altstack[65536]; stack_t ss = { altstack, 0, sizeof altstack }; struct sigaction sa;
	if (argc < 3) { puts("tarzan-host ROM FRAMES [options]"); return 2; }
	n = atoi(argv[2]);
	optind = 3;
	while ((c = getopt(argc, argv, "o:e:s:i:r:")) != -1) switch (c) {
		case 'o': dir = optarg; break;
		case 'e': every = atoi(optarg); break;
		case 's': save = optarg; break;
		case 'r': sscanf(optarg, "%dx%d", &w, &h); break;
		case 'i': { char *q = strtok(optarg, ","); while (q && nin < 256) { in[nin].n = 2; if (strchr(q, '+')) sscanf(q, "%u+%u:%x:%d:%d", &in[nin].f, &in[nin].n, &in[nin].b, &in[nin].x, &in[nin].y); else sscanf(q, "%u:%x:%d:%d", &in[nin].f, &in[nin].b, &in[nin].x, &in[nin].y); nin++; q = strtok(0, ","); } } break;
	}
	sigaltstack(&ss, 0); memset(&sa, 0, sizeof sa); sa.sa_handler = crash; sa.sa_flags = SA_ONSTACK;
	sigaction(SIGSEGV, &sa, 0); sigaction(SIGABRT, &sa, 0); sigaction(SIGFPE, &sa, 0); sigaction(SIGBUS, &sa, 0);
	snprintf(p, sizeof p, "%s/audio.wav", dir); if ((wav = fopen(p, "wb"))) fseek(wav, 44, SEEK_SET);
	host_gl_init(w, h);
	if ((e = tz_init(argv[1], save))) { printf("%s\n", e); return 1; }
	{
		uint64_t stuck = 0; uint32_t last = 0;
		while (frame < n) {
			uint32_t b = 0; int x = 0, y = 0;
			for (i = 0; i < nin; i++) if (frame >= in[i].f && frame < in[i].f + in[i].n) { b |= in[i].b; if (in[i].x) x = in[i].x; if (in[i].y) y = in[i].y; }
			tz_set_pad(0, b, x, y);
			int pic = tz_run(clk); tz_autosave();
			if (pic) {
				frame++;
				if (e7prof_frame) { const char *from = getenv("FROM"); e7prof_frame(); if (from && frame == (uint32_t)atoi(from)) e7prof_hot_on(); }
				if (every && frame % every == 0) { snprintf(p, sizeof p, "%s/f%05u.ppm", dir, frame); host_gl_shot(p); }
				stuck = clk;
			} else {
				if (tz_next_event() > clk) clk = tz_next_event();
				if (clk - stuck > 20ull * TZ_HZ) { tzp_log("no picture for 20 seconds"); break; }
			}
			if (frame != last && frame % 300 == 0) { last = frame; tzp_log("tris %u draws %u texloads %u dl %u, vis %u audio tasks %u", tz_stats.tris, tz_stats.draws, tz_stats.texloads, tz_stats.dlcmds, tz_stats.vis, tz_stats.audio_tasks); }
		}
	}
	tz_save_flush();
	if (wav) wavhdr();
	return 0;
}
