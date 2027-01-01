/* The game's test whether a box is in view, with room for the 16:9 picture: the original drops what
 * leaves a 4:3 screen. No divisions either; it is called for every object and piece of the level. */
#include "os.h"
#include "gfx.h"
#include "tarzan.h"
#include <string.h>
#define VIEW 0x800E20F8u        /* lastViewMatrix: pointer, centre x, centre y, projection; the offset lies before it */
u32 hle_isBoundingBoxVisible(u32 box)
{
	u32 m, far; int i, n, and4 = 15, near_ = 0, far_ = 0; float M[3][3], T[3], cx, cy, pr, W, x0, x1;
	if (!box) return 1;
	far = LW(LW((LW(0x800A6B8Cu) == 1 ? 0x80060310u : 0x80060100u) + 28) + 12);
	m = LW(VIEW); cx = (float)(s32)LW(VIEW + 4); cy = (float)(s32)LW(VIEW + 8); pr = (float)(s32)LW(VIEW + 12);
	W = (float)(s16)LHU(0x8005B4C0u);
	x0 = tz_gfx_opt.wide ? -W * (1.0f / 6.0f) - 4.0f : 0.0f; x1 = W - x0;
	for (i = 0; i < 3; i++) {
		M[i][0] = (float)(s16)LHU(m + i * 6) * (1.0f / 4096.0f); M[i][1] = (float)(s16)LHU(m + i * 6 + 2) * (1.0f / 4096.0f); M[i][2] = (float)(s16)LHU(m + i * 6 + 4) * (1.0f / 4096.0f);
		T[i] = (float)(s32)LW(VIEW - 12 + i * 4);
	}
	n = LHU(box + 10) != LHU(box + 4) ? 8 : 4;
	for (i = 0; i < n; i++) {
		float x = (float)(s16)LHU(box + (i & 1 ? 6 : 0)), y = (float)(s16)LHU(box + (i & 2 ? 8 : 2)), z = (float)(s16)LHU(box + (i & 4 ? 10 : 4));
		float vz = M[2][0] * x + M[2][1] * y + M[2][2] * z + T[2], d = vz < 50.0f ? 50.0f : vz;
		float sx = (M[0][0] * x + M[0][1] * y + M[0][2] * z + T[0]) * pr + cx * d, sy = (M[1][0] * x + M[1][1] * y + M[1][2] * z + T[1]) * pr + cy * d;
		int c = (sx > x1 * d) | (sx < x0 * d) << 1 | (sy > W * d) << 2 | (sy < 0.0f) << 3;
		if (!c) return 1;
		and4 &= c;
		if (vz < 50.0f) near_++; else if (vz > (float)far) far_++;
	}
	return !(and4 || near_ == n || far_ == n);
}

/* "PRESS A TO ..." and "B = ...": with the key or gamepad button that does it. The new text lies in the
 * exception vectors, which nothing uses here. */
u32 tz_text(u32 str)
{
	static const struct { const char *n; int bit; } b[] = { { "A", TZ_A }, { "B", TZ_B }, { "START", TZ_START } };
	char t[96], o[128]; const char *name = 0; int n, i, at, len = 0;
	if (str < 0x80000400u || str >= 0x80400000u) return str;
	for (n = 0; n < 95 && (t[n] = (char)LBU(str + n)) != 0; n++) ;
	if (n == 95 || n < 5) return str;
	t[n] = 0;
	at = !strncmp(t, "PRESS ", 6) ? 6 : t[1] == ' ' && t[2] == '=' ? 0 : -1;
	if (at < 0) return str;
	for (i = 0; i < 3; i++) { len = (int)strlen(b[i].n); if (!strncmp(t + at, b[i].n, len) && t[at + len] == ' ') { name = tzp_button_name(b[i].bit); break; } }
	if (!name || strlen(name) > 20) return str;
	memcpy(o, t, at); strcpy(o + at, name); strcat(o, t + at + len);
	for (i = 0; ; i++) { SB(0x80000100u + i, o[i]); if (!o[i]) break; }
	return 0x80000100u;
}
