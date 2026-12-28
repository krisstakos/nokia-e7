/* e7_host.h without a phone, for prof_host.c and pix_host.c.
 *   SM64_DEMO=n    jump to attract-mode demo n (0..6) as soon as the title is up
 *   SM64_AUDIO=f   write the sound to this file
 *   SM64_SKIP=1    do not draw odd frames, as a phone that is late
 *   SM64_OVERLAY=0 hide the touch buttons; SM64_TOUCH=1 hold the stick and A */
#include <sys/stat.h>
#include <unistd.h>
static uint64_t frame;
extern uint16_t gDemoInputListID, gDemoCountdown;
static int demo = -1, touch;
static FILE *audio_file;
static char home[64];

static void host_start(void) {
    const char *s;
    if ((s = getenv("SM64_DEMO"))) demo = atoi(s);
    if ((s = getenv("SM64_AUDIO"))) audio_file = fopen(s, "wb");
    if ((s = getenv("SM64_OVERLAY"))) e7_touch_set_overlay(atoi(s));
    if ((s = getenv("SM64_TOUCH"))) touch = atoi(s);
    snprintf(home, sizeof(home), "/tmp/sm64host-%d", (int)getpid());
    mkdir(home, 0755);
}
static void host_before_frame(void) {
    if (demo >= 0 && gDemoCountdown > 0) {
        if (gDemoCountdown < 798) { gDemoInputListID = demo; gDemoCountdown = 798; }
    }
}

void e7host_get_size(uint32_t *w, uint32_t *h) { *w = 640; *h = 360; }
double e7host_time(void) { return frame / 30.0; }
uint32_t e7host_time_us(void) { return (uint32_t)(frame * 100000 / 3); }
int e7host_skip_drawing(void) { static int n = -1; if (n < 0) n = getenv("SM64_SKIP") ? 1 : 0; return n && frame % 2; }
const char *e7host_user_path(void) { return home; }
const char *e7host_data_path(void) { return home; }
void e7host_fatal(const char *msg) { fprintf(stderr, "fatal: %s\n", msg); exit(1); }

/* A device that plays exactly what it is given, in real time: keep the queue
 * near the game's target so it alternates 528/544-sample frames as on the phone. */
static int audio_queued;
int  e7host_audio_open(int rate) { (void)rate; return 1; }
int  e7host_audio_queued(void) { return audio_queued; }
void e7host_audio_write(const void *buf, int len) {
    if (audio_file) fwrite(buf, 1, len, audio_file);
    audio_queued += len - 32000 * 4 / 30;          /* one frame drains ~4267 bytes */
    if (audio_queued < 0) audio_queued = 0;
}
void e7host_audio_close(void) { if (audio_file) fclose(audio_file); audio_file = NULL; }
void e7host_quit(void) { }
void e7vibra_motor(int on) { (void)on; }
void e7vibra_config(int enabled, int strength) { (void)enabled; (void)strength; }
