/*
 * MusyX v1 mixer ("N64 RSP mixer V1.1"), the audio microcode of Tarzan, in C.
 *
 * Derived from musyx.c and audio.c of mupen64plus-rsp-hle, Copyright (C) 2013-2014 Bobby Smiles,
 * https://github.com/mupen64plus/mupen64plus-rsp-hle. Rewritten for the ARM11 of the Nokia E7: no
 * per-sample calls, silent outputs skipped, tables kept between frames. Same results, sample by sample.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "os.h"
#include "musyx_lut.h"

enum { N = 192, VOICES = 32, BUF = 0x200, VSIZE = 0x50 };

static s16 left[N], right[N], cc0[N], e50[N];
static s32 base[4];
static s16 last4[4];

#ifdef __arm__
static inline s32 clamp(s32 x) { __asm__("ssat %0, #16, %1" : "=r"(x) : "r"(x)); return x; }
#else
static inline s32 clamp(s32 x) { return x < -32768 ? -32768 : x > 32767 ? 32767 : x; }
#endif
static inline u32 K0(u32 a) { return 0x80000000u | (a & (TZ_RAM_SIZE - 1)); }

/* halfwords in the order the N64 sees them */
static void rd16(s16 *d, u32 a, int n)
{
	a = K0(a);
	if (a & 2 && n > 0) { *d++ = (s16)LHU(a); a += 2; n--; }
	{ const u32 *p = (const u32 *)TZ_P(a & ~3u, 4); for (; n >= 2; n -= 2, d += 2) { u32 w = *p++; d[0] = (s16)(w >> 16); d[1] = (s16)w; a += 4; } }
	if (n > 0) *d = (s16)LHU(a);
}
static void wr16(u32 a, const s16 *s, int n) { a = K0(a); while (n-- > 0) { SH(a, *s); a += 2; s++; } }
static void rd8(u8 *d, u32 a, int n) { a = K0(a); while (n-- > 0) { *d++ = (u8)LBU(a); a++; } }

static void residual(s16 *dst, const s16 *src, const s16 *book, const s16 *last, int count)
{
	const s16 *b1 = book, *b2 = book + 8; s32 l1 = last[0], l2 = last[1]; int i, j;
	for (i = 0; i < count; i++) {
		s32 acc = (s32)src[i] << 11;
		acc += b1[i] * l1 + b2[i] * l2;
		for (j = 0; j < i; j++) acc += b2[i - 1 - j] * src[j];
		dst[i] = (s16)clamp(acc >> 11);
	}
}

static void adpcm(s16 *dst, const u8 *src, const s16 *table, int count, int skip)
{
	s16 f[32]; const u8 *nib = src + 8; int gap = 0, i, k;
	if (skip >= 32) { gap = 1; nib += 16; src += 4; }
	for (i = 0; i < count; i++) {
		int c2 = nib[0], sh = c2 & 15; const s16 *book = table + (c2 & 0xf0);
		f[0] = (s16)(src[0] << 8 | src[1]); f[1] = (s16)(src[2] << 8 | src[3]);
		for (k = 1; k < 16; k++) { int b = nib[k]; f[k * 2] = (s16)((s16)((b & 0xf0) << 8) >> sh); f[k * 2 + 1] = (s16)((s16)((b & 15) << 12) >> sh); }
		dst[0] = f[0]; dst[1] = f[1];
		residual(dst + 2, f + 2, book, dst, 6);
		residual(dst + 8, f + 8, book, dst + 6, 8);
		residual(dst + 16, f + 16, book, dst + 14, 8);
		residual(dst + 24, f + 24, book, dst + 22, 8);
		if (gap) { nib += 8; src += 32; }
		gap = !gap; nib += 16; src += 4; dst += 32;
	}
}

static void cat8(u8 *d, u32 c) { int n1 = LHU(c + 8), n2 = LHU(c + 10); rd8(d, LW(c), n1); if (n2) rd8(d + n1, LW(c + 4), n2); }
static void cat16(s16 *d, u32 c) { int n1 = LHU(c + 8) >> 1, n2 = LHU(c + 10) >> 1; rd16(d, LW(c), n1); if (n2) rd16(d + n1, LW(c + 4), n2); }

static void mix(s16 *restrict d, const s16 *restrict v, s32 env, s32 step, s16 *last)
{
	int i; s32 x = 0;
	if (!env && !step) { *last = 0; return; }
	for (i = 0; i < N; i++) { x = clamp(v[i] * (env >> 16) >> 15); d[i] = (s16)clamp(d[i] + x); env += step; }
	*last = (s16)x;
}

static void voice(u32 v, u32 last)
{
	static s16 buf[BUF + 8]; static s16 out[N]; s16 l[4]; int seg, off, i;
	if (LBU(v + 0x3c) == 0) {                                 /* 16-bit samples */
		int skip = LBU(v + 0x3e); u32 n = LHU(v + 0x40) + skip;
		seg = BUF - (int)((n + 3) & ~3u); off = skip;
		cat16(buf + seg, v + 0x24);
		if (LHU(v + 0x42)) cat16(buf, v + 0x30);
	} else {
		static u8 raw[BUF * 2 * 5 / 16 + 64]; static s16 table[128]; int n0 = LBU(v + 0x3c), n1 = LBU(v + 0x3d), s0 = LBU(v + 0x3e), s1 = LBU(v + 0x3f);
		rd16(table, LW(v + 0x40), 128);
		seg = BUF - (n0 << 5); off = s0 & 31;
		cat8(raw, v + 0x24); adpcm(buf + seg, raw, table, n0, s0);
		if (n1) { cat8(raw, v + 0x30); adpcm(buf, raw, table, n1, s1); }
	}
	{
		u32 acc = LHU(v + 0x20), step = LHU(v + 0x22) << 4; int rp = LHU(v + 0x4a);
		const s16 *s = buf + seg + off + LHU(v + 0x4e), *end = buf + seg + LHU(v + 0x48), *re = buf + (rp & 0x7fff) + (rp & 0x8000 ? 0 : seg);
		for (i = 0; i < N; i++) {
			const s16 *h = LUT + ((acc & 0xfc00) >> 8); s32 a; int d;
			s += acc >> 16; acc = (acc & 0xffff) + step;
			d = (int)(s - end);
			if (d >= 0) s = re + d;
			a = clamp(s[0] * h[0] >> 15); a = clamp(a + (s[1] * h[1] >> 15)); a = clamp(a + (s[2] * h[2] >> 15)); a = clamp(a + (s[3] * h[3] >> 15));
			out[i] = (s16)a;
		}
	}
	mix(left, out, (s32)LW(v), (s32)LW(v + 0x10), &l[0]); mix(right, out, (s32)LW(v + 4), (s32)LW(v + 0x14), &l[1]);
	mix(cc0, out, (s32)LW(v + 8), (s32)LW(v + 0x18), &l[2]); mix(e50, out, (s32)LW(v + 12), (s32)LW(v + 0x1c), &l[3]);
	wr16(last, l, 4);
}

static void effects(u32 sfx, int idx)
{
	static s16 b[N + 4], dl[N]; s16 *sub = b + 4, g[8], co[4]; u32 cb, len, t; int taps, pos = idx * N, i, k; s32 hg, h[4];
	if (!sfx) return;
	sfx = K0(sfx);
	cb = LW(sfx); len = LW(sfx + 4); taps = LHU(sfx + 8); hg = (s16)LHU(sfx + 10);
	rd16(g, sfx + 0x2c, 8); rd16(co, sfx + 0x40, 4);
	memset(sub, 0, N * 2);
	for (i = 0; i < taps && i < 8; i++) {
		int d = pos - (int)LW(sfx + 0xc + i * 4), n = N;
		if (!g[i]) continue;
		if (d <= 0) d += len;
		t = (u32)(d + N);
		if (t > len) { n = (int)len - d; if (n < 0 || n > N) continue; rd16(dl + n, cb, N - n); }
		rd16(dl, cb + d * 2, n);
		for (k = 0; k < N; k++) sub[k] = (s16)clamp(sub[k] + ((dl[k] * g[i] + 0x4000) >> 15));
	}
	for (i = 0; i < N; i++) { left[i] = (s16)clamp(left[i] + sub[i]); right[i] = (s16)clamp(right[i] + sub[i]); }
	memcpy(b, last4, 8); memcpy(last4, sub + N - 4, 8);
	for (i = 0; i < 4; i++) h[i] = hg * co[i] >> 15;
	for (i = 0; i < N; i++) e50[i] = (s16)clamp(e50[i] + ((h[0] * b[i + 1] + h[1] * b[i + 2] + h[2] * b[i + 3] + h[3] * b[i + 4]) >> 15));
	wr16(cb + pos * 2, e50, N);
}

void tz_audio_task(u32 sfd, u32 count, u32 ucode_data)
{
	u32 state; int i, k;
	(void)ucode_data;
	if (!count) return;
	sfd = K0(sfd); state = K0(LW(sfd + 8));
	for (k = 0; k < 4; k++) base[k] = (s32)(LHU(state + 0x100 + k * 2) << 16 | LHU(state + 0x108 + k * 2));
	rd16(cc0, state + 0x110, N); rd16(last4, state + 0x290, 4);
	for (;;) {
		u32 mask = LW(sfd + 4), v = sfd + 0x10, out, last = state; int idx = LHU(sfd + 2); s32 c, r;
		for (i = 0; mask; i++, mask >>= 1) if (mask & 1) for (k = 0; k < 4; k++) base[k] += (s16)LHU(last + i * 8 + k * 2);
		for (k = 0; k < 4; k++) base[k] = (s32)((u32)base[k] * 0xf850u) >> 16;
		c = clamp(base[2]); r = clamp(base[3]);
		for (i = 0; i < N; i++) { e50[i] = (s16)r; left[i] = (s16)clamp(cc0[i] + c); right[i] = (s16)clamp(-cc0[i] - c); cc0[i] = 0; }
		if (LHU(v + 0x2c) == 0) out = LW(v + 0x44);
		else for (i = 0; ; i++, v += VSIZE) { voice(v, last + i * 8); if ((out = LW(v + 0x44)) != 0 || i == VOICES - 1) break; }
		effects(LW(sfd + 12), idx);
		c = clamp(base[0]); r = clamp(base[1]);
		if (out) { u32 *o = (u32 *)TZ_P(K0(out), 4); for (i = 0; i < N; i++) *o++ = (u32)clamp(left[i] + c) << 16 | (clamp(right[i] + r) & 0xffff); }
		if (--count == 0) break;
		sfd += 0x10 + VOICES * VSIZE; state = K0(LW(sfd + 8));
	}
	for (k = 0; k < 4; k++) { SH(state + 0x100 + k * 2, base[k] >> 16); SH(state + 0x108 + k * 2, base[k]); }
	wr16(state + 0x110, cc0, N); wr16(state + 0x290, last4, 4);
}
