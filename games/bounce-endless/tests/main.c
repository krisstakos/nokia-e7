/* bounce-test DATA SAVES OUTDIR FRAMES [frame:key[:hold]]... [@frame]...  - @n saves picture n */
#include "../src/draw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <ucontext.h>
#include <time.h>
const u8 *soft_draw(int w, int h);
static unsigned long long now = 1000000; static long audio, played; static int loud;
unsigned long long host_time_us(void) { return now += 20; }
int host_audio_queued(void) { return (int)(audio - played); }
static FILE *wav;
void host_audio_write(const s16 *p, int n) { audio += n; if (wav) fwrite(p, 2, n, wav); for (int i = 0; i < n; i++) if (abs(p[i]) > loud) loud = abs(p[i]); }
void host_log(const char *s) { printf("log: %s\n", s); fflush(stdout); }
static void crash(int s, siginfo_t *i, void *u) {
    const mcontext_t *m = &((ucontext_t *)u)->uc_mcontext;
    const u32 pc = m->arm_pc - (u32)bb_code + 0x8000, lr = m->arm_lr - (u32)bb_code + 0x8000;
    printf("CRASH %d at %p pc %lx (game %x) lr %lx (game %x) nr %lx/%lx\n r:", s, i->si_addr, m->arm_pc, pc, m->arm_lr, lr, m->arm_pc - (u32)nr_code, m->arm_lr - (u32)nr_code);
    const unsigned long *r = &m->arm_r0; for (int k = 0; k < 14; k++) printf(" %lx", r[k]);
    printf("\n stack:"); const u32 *sp = (u32 *)m->arm_sp;
    for (int k = 0, n = 0; k < 400 && n < 24; k++) { const u32 a = sp[k] - (u32)bb_code + 0x8000; if (a > 0x8000 && a < 0xF0000) { printf(" %x", a); n++; } }
    printf("\n"); fflush(stdout); _exit(3);
}
int main(int c, char **v) {
    static u8 alt[65536]; stack_t ss = { .ss_sp = alt, .ss_size = sizeof alt }; sigaltstack(&ss, 0);
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = crash; sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, 0); sigaction(SIGBUS, &sa, 0); sigaction(SIGILL, &sa, 0); sigaction(SIGFPE, &sa, 0);
    char p[300]; snprintf(p, sizeof p, "%s/sound.raw", v[3]); wav = fopen(p, "wb");
    if (!bb_init(v[1], v[2])) return 1;
    const int frames = atoi(v[4]); clock_t t0 = clock(); double busy = 0;
    for (int f = 0; f < frames; f++) {
        u32 keys = 0; int shot = 0; float sx = 0, sy = 0;
        for (int i = 5; i < c; i++) {
            if (v[i][0] == '@') { if (atoi(v[i] + 1) == f) shot = 1; continue; }
            { int a, l; if (sscanf(v[i], "%d:level,%d", &a, &l) == 2) { if (a == f && bb_settings()) { R32(bb_settings() + 0x90) = l; R32(bb_settings() + 0x94) = l > 3 ? 3 : l; printf("frame %d: level set to %d\n", f, l); } continue; } }
            int at, hold = 4; char k[16]; int x, y;
            if (sscanf(v[i], "%d:tap,%d,%d", &at, &x, &y) == 3) { if (at == f) printf("tap %d,%d: %d\n", x, y, bb_menu_tap(x, y)); continue; }
            if (sscanf(v[i], "%d:stick,%f,%f:%d", &at, &sx, &sy, &hold) == 4) { if (f >= at && f < at + hold) bb_stick(sx, sy); else if (f == at + hold) bb_stick(0, 0); continue; }
            if (sscanf(v[i], "%d:%15[a-z]:%d", &at, k, &hold) < 2 || f < at || f >= at + hold) continue;
            keys |= !strcmp(k, "up") ? K_UP : !strcmp(k, "down") ? K_DOWN : !strcmp(k, "left") ? K_LEFT : !strcmp(k, "right") ? K_RIGHT :
                    !strcmp(k, "ok") ? K_SELECT : !strcmp(k, "jump") ? K_JUMP : !strcmp(k, "form") ? K_FORM : !strcmp(k, "lsk") ? K_LSK : K_RSK;
        }
        bb_keys(keys);
        now += 33333; played += 8 * 33; if (played > audio) played = audio;
        t0 = clock();
        const int on = bb_frame();
        busy += clock() - t0;
        if (shot || f % 50 == 0) printf("frame %d: tris %u verts %u batches %u sprites %u uploads %u scene %x game %d snap %d ms/frame %.2f\n", f, bb_stat.tris, bb_stat.verts, bb_stat.batches, bb_stat.sprites, bb_stat.uploads, bb_top_scene() ? R32(bb_top_scene()) - (u32)bb_code + 0x8000 : 0, bb_in_game(), cur->snapshot, busy / CLOCKS_PER_SEC * 1000 / (f + 1));
        if (shot) {
            const u8 *px = soft_draw(640, 360); snprintf(p, sizeof p, "%s/f%05d.ppm", v[3], f);
            FILE *o = fopen(p, "wb"); fprintf(o, "P6 640 360 255\n"); fwrite(px, 3, 640 * 360, o); fclose(o);
        }
        if (getenv("BB_STATE") && (f < 3 || f % 60 == 0)) { const u32 sys = R32(R32(G(0x5A668))); printf("sys %x: %x %x %x %x | app %x flow %x frame_no %u\n", sys, R8(sys+0x18), R8(sys+0x19), R8(sys+0x1a), R32(sys+0x20), bb_app(), bb_flow(), bb_frame_no);
            const u32 t = bb_top_scene(); if (t) { for (int k = 0; k < 0x90; k += 4) printf(" %x", R32(t + k)); printf("\n"); } }
        if (shot && getenv("BB_MENU")) { const u32 t = bb_top_scene(), p = t == R32(bb_flow() + 0x140) ? R32(t + 0x80) : 0;
            if (p) { printf("menu state %d page %d size %d,%d,%d,%d,%d sel %d scroll %f %f\n", R32(t + 0x8c), R32(p + 0x88), R32(p+0x20),R32(p+0x24),R32(p+0x2c),R32(p+0x30),R32(p+0x34), R32(p + 0x60), RF(p + 0x64), RF(p + 0x68));
                for (u32 o = 0x38; o <= 0x50; o += 12) for (u32 i = 0; i < R32(p + o + 4); i++) { const u32 it = R32(R32(p + o) + i * 4); printf(" %x[%u]:", o, i); for (int k = 0; k < 0x80; k += 4) printf(" %x", R32(it + k)); printf("\n"); } }
            for (int i = 0; i < cur->nb; i++) printf("  batch %d kind %d tex %p n %d first %.2f %.2f..%.2f a %d\n", i, cur->b[i].kind, (void *)cur->b[i].tex, cur->b[i].count, cur->v[cur->b[i].first].x, cur->v[cur->b[i].first].y, cur->v[cur->b[i].first+2].x, cur->v[cur->b[i].first].c[3]); }
        if (bb_settings_wanted()) printf("frame %d: gamepad settings chosen\n", f);
        if (bb_smooth_toggled()) { bb_show_smooth(!bb_smooth); printf("frame %d: smoothing %d\n", f, bb_smooth); }
        if (bb_tilt_toggled()) { static int t = 1; bb_show_tilt(t = !t); printf("frame %d: tilt %d\n", f, t); }
        if (!on) { printf("ended at %d\n", f); break; }
    }
    printf("audio %ld samples, peak %d\n", audio, loud); fclose(wav);
    return 0;
}
