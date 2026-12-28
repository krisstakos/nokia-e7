"""
hand.py -- the "hand" pass of optimize.py: hot functions written by hand in C++, replacing
their translation. It runs last, on the output of the other passes.

Each replacement keeps the translation's observable behaviour: the same memory writes (game
memory and globals), the same registers at the exit (CPU::), the same float arithmetic
(doubles, as the translation does the x87 code, rounded to float where the x87 code stores).
Only the function's own stack frame (below the caller's esp, dead after the return) isn't written.

E7_CHECK_HAND=1 (env, at optimize time) keeps the translation as Game::<name>_ref and makes the
replacement run both on the same input and compare everything they write (host test build:
e7/host, a race with the check on prints any difference).
"""
import os

# _sub_480330: transform + project a run of vertices (the race: ~1500 a frame). In:
#   eax = 3x3 matrix (int32, 16.16), edx = translation (3 x int32), ebx = count,
#   ecx = source (3 x int16 per vertex, << 8), [esp+4] = destination (0x30 bytes per vertex).
# Per vertex (rec = destination): X, Y, Z = M * v >> 16 + T at rec+0/4/8, int16 0 at rec+0xC;
# 1/Z from a seed table (dword_4F19E4, the seed also left in dword_4F1E14) and two Newton steps
# with flt_4D52AC (2.0); screen x/y = focal * 1/Z * X/Y + centre at rec+0x10/0x14, focal z * 1/Z at
# rec+0x1C; clip code (float bits compared as ints, against dword_4F1E04..18) at rec+0x24 byte,
# its bit 0x10 at rec+0xE (int16). The x86 called _sub_49EAC8 for the matrix product.
PROJ = r"""
Fn(void) Game::_sub_480330%(suffix)s()
{
	//e7: written by hand (e7/opt/hand.py), the translation spilled every step to the emulated stack
	const int32_t entry = CPU::esp;
	const int32_t M = CPU::eax, T = CPU::edx;
	const int32_t m0 = to32i(M), m1 = to32i(M + 4), m2 = to32i(M + 8);
	const int32_t m3 = to32i(M + 0xC), m4 = to32i(M + 0x10), m5 = to32i(M + 0x14);
	const int32_t m6 = to32i(M + 0x18), m7 = to32i(M + 0x1C), m8 = to32i(M + 0x20);
	const uint32_t t0 = to32i(T), t1 = to32i(T + 4), t2 = to32i(T + 8);
	const double K = to32f(flt_4D52AC);
	const double fx = to32f(dword_4D5294), fy = to32f(flt_4D5298), fz = to32f(flt_4D52B0);
	const double cx = to32f(flt_4D529C), cy = to32f(flt_4D52A0);
	const int32_t zmax = to32i(dword_4F1E04), xmin = to32i(dword_4F1E08), ymax = to32i(dword_4F1E0C);
	const int32_t ymin = to32i(dword_4F1E10), xmax = to32i(dword_4F1E18);
	int32_t rec = to32i(entry + 4);
	int32_t eax = rec + 0x10, ebx = CPU::ebx, ecx = CPU::ecx;
	int32_t src = CPU::ecx;
	uint32_t n = (uint32_t)CPU::ebx;
	while (n--)
	{
		const int64_t v0 = to16i(src), v1 = to16i(src + 2), v2 = to16i(src + 4);
		// Hoist the input scale out of the three dot products. The sums fit in
		// 64 bits before either shift, and the low 32 bits are identical.
		const int32_t X = (int32_t)((uint32_t)((uint64_t)(v0 * m0 + v1 * m3 + v2 * m6) >> 8) + t0);
		const int32_t Y = (int32_t)((uint32_t)((uint64_t)(v0 * m1 + v1 * m4 + v2 * m7) >> 8) + t1);
		const int32_t Z = (int32_t)((uint32_t)((uint64_t)(v0 * m2 + v1 * m5 + v2 * m8) >> 8) + t2);
		to32i(rec) = X;
		to32i(rec + 4) = Y;
		to32i(rec + 8) = Z;
		to16i(rec + 0xC) = 0;

		const float zf = (float)(double)(Z ? Z : 1);
		uint32_t zbits;
		__builtin_memcpy(&zbits, &zf, 4);
		const uint32_t seed = (uint32_t)to32i(dword_4F19E4 + ((zbits >> 15) & 0xFF) * 4) - (zbits & 0xFF800000u);
		to32i(dword_4F1E14) = seed;
		float g;
		__builtin_memcpy(&g, &seed, 4);
		double r = (double)zf * g;
		r = K - r;
		r *= g;
		double r2 = r * zf;
		r2 = K - r2;
		r *= r2;
		const float inv = (float)r;

		const float sz = (float)(fz * inv);
		const float sy = (float)(fy * inv * (double)Y + cy);
		const float sx = (float)(fx * inv * (double)X + cx);
		to32f(rec + 0x1C) = sz;
		to32f(rec + 0x14) = sy;
		to32f(rec + 0x10) = sx;

		int32_t bz, by, bx, last;
		uint8_t clip;
		__builtin_memcpy(&bz, &sz, 4);
		if (bz < 0 || bz >= zmax)
		{
			clip = 0x10;
			last = bz;
		}
		else
		{
			__builtin_memcpy(&by, &sy, 4);
			__builtin_memcpy(&bx, &sx, 4);
			clip = 0;
			if (by < 0 || by < ymin)
				clip |= 8;
			else if (by > ymax)
				clip |= 4;
			if (bx < 0 || bx < xmin)
				clip |= 1;
			else if (bx > xmax)
				clip |= 2;
			last = bx;
		}
		to8i(rec + 0x24) = clip;
		to16i(rec + 0xE) = clip & 0x10;
		eax = (int32_t)(((uint32_t)last & 0xFFFF0000u) | (clip & 0x10));
		rec += 0x30;
		src += 6;
		ecx = rec + 0x10;
		ebx = src;
	}
	CPU::eax = eax; CPU::ebx = ebx; CPU::ecx = ecx; CPU::edx = -1;
	CPU::esp = entry + 4;
}
"""

# _sub_497B24: convert four software vertices and submit a textured quad.
# Keep the Glide vertex layout, triangle order and x87 store rounding.
QUAD = r"""
Fn(void) Game::_sub_497B24()
{
	const int32_t entry = CPU::esp;
	const double bias = to32f(flt_4DD034);
	const double depthScale = to32f(flt_4DD030);
	const double textureScale = to32f(flt_4DD02C);
	const int32_t a = entry - 0x40;
	const int32_t b = entry - 0x7C;
	const int32_t c = entry - 0xF4;
	const int32_t d = entry - 0xB8;
	const int32_t vertices[] = { a, b, c, d };
	int32_t src = 0;
	int32_t blue = 0;
	for (int i = 0; i < 4; ++i)
	{
		src = to32i(entry + 4 + i * 4);
		const int32_t dst = vertices[i];
		const double q = (double)to32f(src + 0xC) * textureScale;
		to32f(dst) = (double)to32f(src) + bias;
		to32f(dst + 4) = (double)to32f(src + 4) + bias;
		to32i(dst + 0x20) = to32i(src + 0xC);
		to32i(dst + 0x1C) = to32i(dword_56E9E0 + (uint8_t)to8i(src + 0x13) * 4);
		to32i(dst + 0xC) = to32i(dword_56E9E0 + (uint8_t)to8i(src + 0x12) * 4);
		to32f(dst + 0x24) = (double)to32f(src + 0x18) * q;
		to32i(dst + 0x10) = to32i(dword_56E9E0 + (uint8_t)to8i(src + 0x11) * 4);
		blue = to32i(dword_56E9E0 + (uint8_t)to8i(src + 0x10) * 4);
		to32i(dst + 0x14) = blue;
		to32f(dst + 0x28) = q * to32f(src + 0x1C);
		to32f(dst + 0x18) = (double)to32f(src + 8) * depthScale;
	}
	grDrawTriangle(a, b, c);
	CPU::eax = grDrawTriangle(a, c, d);
	CPU::ecx = blue;
	CPU::edx = src;
	CPU::esp = entry + 0x10;
}
"""

# the check: run the translation, keep what it wrote, put memory and registers back, run the
# replacement, compare
CHECK = r"""
Fn(void) Game::_sub_480330()
{
	static unsigned long e7_calls, e7_bad;
	const int32_t entry = CPU::esp, n = CPU::ebx;
	const int32_t dst = to32i(entry + 4);
	const size_t len = n > 0 && n < 100000 ? (size_t)n * 0x30 : 0;
	uint8_t *before = (uint8_t *)malloc(len + 1), *ref = (uint8_t *)malloc(len + 1);
	memcpy(before, (void *)(intptr_t)dst, len);
	const int32_t g0 = to32i(dword_4F1E14);
	const int32_t r_in[8] = { CPU::eax, CPU::ebx, CPU::ecx, CPU::edx, CPU::esp, CPU::ebp, CPU::esi, CPU::edi };
	_sub_480330_ref();
	const int32_t r_ref[8] = { CPU::eax, CPU::ebx, CPU::ecx, CPU::edx, CPU::esp, CPU::ebp, CPU::esi, CPU::edi };
	const int32_t g_ref = to32i(dword_4F1E14);
	memcpy(ref, (void *)(intptr_t)dst, len);
	memcpy((void *)(intptr_t)dst, before, len);
	to32i(dword_4F1E14) = g0;
	CPU::eax = r_in[0]; CPU::ebx = r_in[1]; CPU::ecx = r_in[2]; CPU::edx = r_in[3];
	CPU::esp = r_in[4]; CPU::ebp = r_in[5]; CPU::esi = r_in[6]; CPU::edi = r_in[7];
	_sub_480330_hand();
	const int32_t r_new[8] = { CPU::eax, CPU::ebx, CPU::ecx, CPU::edx, CPU::esp, CPU::ebp, CPU::esi, CPU::edi };
	e7_calls++;
	const bool bad = memcmp(ref, (void *)(intptr_t)dst, len) || memcmp(r_ref, r_new, sizeof r_ref) || g_ref != to32i(dword_4F1E14);
	if (bad && e7_bad++ < 20)
	{
		fprintf(stderr, "e7 check _sub_480330: call %lu n=%d differs; regs ref/new:", e7_calls, n);
		for (int i = 0; i < 8; i++) fprintf(stderr, " %x/%x", r_ref[i], r_new[i]);
		for (size_t i = 0; i < len; i++)
			if (ref[i] != ((uint8_t *)(intptr_t)dst)[i]) { fprintf(stderr, " first byte diff at +%#zx: %02x/%02x", i, ref[i], ((uint8_t *)(intptr_t)dst)[i]); break; }
		fprintf(stderr, " seed %x/%x\n", g_ref, to32i(dword_4F1E14));
	}
	if ((e7_calls & 0xFFFF) == 0)
		fprintf(stderr, "e7 check _sub_480330: %lu calls, %lu differ\n", e7_calls, e7_bad);
	free(before);
	free(ref);
}
"""


def replace_function(src, name, new, fail, keep_as=None):
    head = "Fn(void) Game::%s()\n{\n" % name
    a = src.find(head)
    if a < 0:
        fail("hand: %s not found" % name)
    b = src.index("\n}\n", a) + 3
    old = src[a:b]
    out = src[:a]
    if keep_as:
        out += old.replace("Game::%s()" % name, "Game::%s()" % keep_as, 1)
    return out + new.lstrip("\n") + src[b:]


def declare(src, name, extra, fail):
    d = "\tFn(void) %s();\n" % name
    if src.count(d) != 1:
        fail("hand: declaration of %s" % name)
    return src.replace(d, d + "".join("\tFn(void) %s();\n" % e for e in extra), 1)


def pass_hand(src, fail):
    if os.environ.get("E7_CHECK_HAND"):
        src = "#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n" + src
        src = declare(src, "_sub_480330", ["_sub_480330_ref", "_sub_480330_hand"], fail)
        src = replace_function(src, "_sub_480330", PROJ % {"suffix": "_hand"} + CHECK, fail,
                               keep_as="_sub_480330_ref")
    else:
        src = replace_function(src, "_sub_480330", PROJ % {"suffix": ""}, fail)
    return replace_function(src, "_sub_497B24", QUAD, fail)
