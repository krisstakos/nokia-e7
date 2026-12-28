/* Checks that soh/soh/mixer.c's ARMv6 kernels give the same bits as its C.
 * mixer_test.sh builds mixer.c twice (with and without MIXER_NO_ARMV6, the
 * C-only copy's symbols renamed to ref_*) and runs this under qemu-arm. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "mixer.h"

#define DECL(p)                                                                                              \
    void p##aLoadBufferImpl(const void* s, uint16_t d, uint16_t n);                                          \
    void p##aSaveBufferImpl(uint16_t s, int16_t* d, uint16_t n);                                             \
    void p##aEnvSetup1Impl(uint8_t a, uint16_t b, uint16_t c, uint16_t d);                                   \
    void p##aEnvSetup2Impl(uint16_t a, uint16_t b);                                                          \
    void p##aEnvMixerImpl(uint16_t in, uint16_t n, bool sw, bool n3, bool n2, bool nl, bool nr, int32_t wd,   \
                          u32 unk);                                                                          \
    void p##aMixImpl(uint16_t count, int16_t gain, uint16_t in, uint16_t out);                               \
    void p##aFilterImpl(uint8_t flags, uint16_t cb, int16_t* sf);                                            \
    void p##aLoadADPCMImpl(int n, const int16_t* book);                                                      \
    void p##aSetBufferImpl(uint8_t flags, uint16_t in, uint16_t out, uint16_t nbytes);                       \
    void p##aSetLoopImpl(ADPCM_STATE* s);                                                                    \
    void p##aADPCMdecImpl(uint8_t flags, ADPCM_STATE state);
DECL(ref_)
extern int mixer_armv6_runs;

#define BUF0 0x3C0
#define BUFN 0xC00
static int16_t img[BUFN / 2], a[BUFN / 2], b[BUFN / 2];
static uint32_t seed = 12345;
static uint32_t rnd(void) {
    seed = seed * 1664525u + 1013904223u;
    return seed >> 8;
}
static int16_t rs16(void) {
    switch (rnd() % 8) {
        case 0: return 0x7fff;
        case 1: return -0x8000;
        case 2: return (int16_t)(rnd() % 7) - 3;
        default: return (int16_t)rnd();
    }
}
static void fill(void) {
    for (int i = 0; i < BUFN / 2; i++) img[i] = rs16();
    aLoadBufferImpl(img, BUF0, BUFN);
    ref_aLoadBufferImpl(img, BUF0, BUFN);
}
static int compare(const char* what, int iter) {
    aSaveBufferImpl(BUF0, a, BUFN);
    ref_aSaveBufferImpl(BUF0, b, BUFN);
    for (int i = 0; i < BUFN / 2; i++) {
        if (a[i] != b[i]) {
            printf("%s iter %d: addr 0x%x armv6 %d c %d\n", what, iter, BUF0 + 2 * i, a[i], b[i]);
            return 1;
        }
    }
    return 0;
}

int main(void) {
    int fails = 0;
    for (int it = 0; it < 20000 && fails < 5; it++) {
        /* env mixer: separate, overlapping and unaligned buffers */
        fill();
        uint8_t v1 = rnd(); uint16_t r1 = rnd(), r2 = rnd(), r3 = rnd(), v2 = rnd(), v3 = rnd();
        if (rnd() % 2) r1 = r2 = r3 = 0;
        aEnvSetup1Impl(v1, r1, r2, r3); ref_aEnvSetup1Impl(v1, r1, r2, r3);
        aEnvSetup2Impl(v2, v3); ref_aEnvSetup2Impl(v2, v3);
        uint32_t d0 = 0x40, d1 = 0x60, w0 = 0x80, w1 = 0xA0;
        if (it % 5 == 1) w0 = d1;               /* overlap */
        int32_t wd = (int32_t)(d0 << 24 | d1 << 16 | w0 << 8 | w1);
        uint16_t in = 0xC00 + ((it % 7 == 3) ? 2 : 0);   /* sometimes unaligned */
        uint16_t ns = 16 * (1 + rnd() % 11);
        bool f[5]; for (int k = 0; k < 5; k++) f[k] = rnd() & 1;
        aEnvMixerImpl(in, ns, f[0], f[1], f[2], f[3], f[4], wd, 0);
        ref_aEnvMixerImpl(in, ns, f[0], f[1], f[2], f[3], f[4], wd, 0);
        fails += compare("envmixer", it);

        /* mix */
        fill();
        int16_t gain = (rnd() % 4 == 0) ? -0x8000 : rs16();
        uint16_t count = rnd() % 40;
        uint16_t mi = 0x400 + 2 * (rnd() % 3 == 0), mo = 0x800;
        aMixImpl(count, gain, mi, mo); ref_aMixImpl(count, gain, mi, mo);
        fails += compare("mix", it);

        /* filter: set up, then run (init or continue) */
        fill();
        int16_t flt[8], st_a[16], st_b[16];
        for (int k = 0; k < 8; k++) flt[k] = rs16();
        for (int k = 0; k < 16; k++) st_a[k] = st_b[k] = rs16();
        uint16_t fc = 16 * (1 + rnd() % 20);
        aFilterImpl(2, fc, flt); ref_aFilterImpl(2, fc, flt);
        uint8_t ff = rnd() % 2;   /* A_CONTINUE or A_INIT */
        uint16_t fb = 0x600 + 2 * (it % 9 == 4);
        aFilterImpl(ff, fb, st_a); ref_aFilterImpl(ff, fb, st_b);
        fails += compare("filter", it);

        /* ADPCM: random codebook (all or some entries), 4- and 2-bit frames */
        fill();
        {
            static int16_t book[8 * 16];
            static ADPCM_STATE sa, sb, la, lb;
            for (int k = 0; k < 8 * 16; k++) book[k] = (rnd() % 3) ? (int16_t)(rnd() % 4096 - 2048) : rs16();
            int ents = 1 + rnd() % 8;
            aLoadADPCMImpl(ents * 32, book); ref_aLoadADPCMImpl(ents * 32, book);
            for (int k = 0; k < 16; k++) sa[k] = sb[k] = la[k] = lb[k] = rs16();
            /* frame headers: shift 0..12, entry < ents */
            uint8_t raw[0x200];
            for (int k = 0; k < (int)sizeof(raw); k++) raw[k] = rnd();
            uint8_t fl = (uint8_t)(rnd() % 3) | ((rnd() & 1) ? 4 : 0);
            const int fsz = (fl & 4) ? 5 : 9;    /* frame: header + 4 or 8 bytes */
            for (int k = 0; k < (int)sizeof(raw); k += fsz) raw[k] = (uint8_t)((rnd() % 13) << 4 | (rnd() % ents));
            aLoadBufferImpl(raw, 0x400, sizeof(raw)); ref_aLoadBufferImpl(raw, 0x400, sizeof(raw));
            uint16_t nb = 32 * (1 + rnd() % 8);
            aSetBufferImpl(0, 0x400, 0x800, nb); ref_aSetBufferImpl(0, 0x400, 0x800, nb);
            aSetLoopImpl(&la); ref_aSetLoopImpl(&lb);
            aADPCMdecImpl(fl, sa); ref_aADPCMdecImpl(fl, sb);
            fails += compare("adpcm", it);
            if (memcmp(sa, sb, sizeof(sa))) { printf("adpcm state iter %d\n", it); fails++; }
        }
        if (memcmp(st_a, st_b, sizeof(st_a))) { printf("filter state iter %d\n", it); fails++; }
    }
    printf("ARMv6 kernel runs: %d\n", mixer_armv6_runs);
    if (mixer_armv6_runs < 20000) { printf("FAIL: the kernels hardly ran\n"); fails++; }
    printf(fails ? "FAIL (%d)\n" : "mixer kernels: identical to the C\n", fails);
    return fails != 0;
}
