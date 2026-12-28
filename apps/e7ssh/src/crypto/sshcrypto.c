#include "sshcrypto.h"
#include <string.h>

/* ---------------------------------------------------------------- SHA-256 */

static const uint32_t K256[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(sha256_ctx *c, const unsigned char *p)
{
    uint32_t w[64], a, b, cc, d, e, f, g, h, t1, t2;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[4*i] << 24) | ((uint32_t)p[4*i+1] << 16) | ((uint32_t)p[4*i+2] << 8) | p[4*i+3];
    for (i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i-15], 7) ^ ROR(w[i-15], 18) ^ (w[i-15] >> 3);
        uint32_t s1 = ROR(w[i-2], 17) ^ ROR(w[i-2], 19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    a = c->h[0]; b = c->h[1]; cc = c->h[2]; d = c->h[3];
    e = c->h[4]; f = c->h[5]; g = c->h[6]; h = c->h[7];
    for (i = 0; i < 64; i++) {
        t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
        t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & cc) ^ (b & cc));
        h = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

void sha256_init(sha256_ctx *c)
{
    static const uint32_t iv[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                                    0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    memcpy(c->h, iv, sizeof iv);
    c->len = 0;
    c->used = 0;
}

void sha256_update(sha256_ctx *c, const void *data, size_t n)
{
    const unsigned char *p = (const unsigned char *)data;
    c->len += n;
    while (n > 0) {
        size_t take = 64 - c->used;
        if (take > n) take = n;
        memcpy(c->buf + c->used, p, take);
        c->used += (unsigned)take; p += take; n -= take;
        if (c->used == 64) { sha256_block(c, c->buf); c->used = 0; }
    }
}

void sha256_final(sha256_ctx *c, unsigned char out[32])
{
    uint64_t bits = c->len * 8;
    unsigned char pad = 0x80, z = 0, l[8];
    int i;
    sha256_update(c, &pad, 1);
    while (c->used != 56) sha256_update(c, &z, 1);
    for (i = 0; i < 8; i++) l[i] = (unsigned char)(bits >> (56 - 8 * i));
    sha256_update(c, l, 8);
    for (i = 0; i < 8; i++) {
        out[4*i] = (unsigned char)(c->h[i] >> 24); out[4*i+1] = (unsigned char)(c->h[i] >> 16);
        out[4*i+2] = (unsigned char)(c->h[i] >> 8); out[4*i+3] = (unsigned char)c->h[i];
    }
}

void sha256(const void *data, size_t n, unsigned char out[32])
{
    sha256_ctx c;
    sha256_init(&c);
    sha256_update(&c, data, n);
    sha256_final(&c, out);
}

/* ---------------------------------------------------------------- ChaCha20 */

#define ROTL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))
#define QR(a, b, c, d) \
    a += b; d ^= a; d = ROTL(d, 16); c += d; b ^= c; b = ROTL(b, 12); \
    a += b; d ^= a; d = ROTL(d, 8);  c += d; b ^= c; b = ROTL(b, 7)

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void chacha20_djb(unsigned char *out, const unsigned char *in, size_t n,
                  const unsigned char key[32], const unsigned char nonce[8], uint64_t counter)
{
    uint32_t s[16], x[16];
    unsigned char ks[64];
    size_t i;
    int r;
    s[0] = 0x61707865; s[1] = 0x3320646e; s[2] = 0x79622d32; s[3] = 0x6b206574;
    for (r = 0; r < 8; r++) s[4 + r] = le32(key + 4 * r);
    s[14] = le32(nonce); s[15] = le32(nonce + 4);
    while (n > 0) {
        size_t take = n < 64 ? n : 64;
        s[12] = (uint32_t)counter; s[13] = (uint32_t)(counter >> 32);
        memcpy(x, s, sizeof s);
        for (r = 0; r < 10; r++) {
            QR(x[0], x[4], x[8],  x[12]); QR(x[1], x[5], x[9],  x[13]);
            QR(x[2], x[6], x[10], x[14]); QR(x[3], x[7], x[11], x[15]);
            QR(x[0], x[5], x[10], x[15]); QR(x[1], x[6], x[11], x[12]);
            QR(x[2], x[7], x[8],  x[13]); QR(x[3], x[4], x[9],  x[14]);
        }
        for (r = 0; r < 16; r++) {
            uint32_t v = x[r] + s[r];
            ks[4*r] = (unsigned char)v; ks[4*r+1] = (unsigned char)(v >> 8);
            ks[4*r+2] = (unsigned char)(v >> 16); ks[4*r+3] = (unsigned char)(v >> 24);
        }
        for (i = 0; i < take; i++) out[i] = in[i] ^ ks[i];
        out += take; in += take; n -= take;
        counter++;
    }
}

/* ---------------------------------------------------------------- RSA verify */

#define MAXL 256   /* 8192-bit moduli */

typedef struct { int k; uint32_t d[MAXL + 2]; } bn;

static int bn_from_bytes(bn *r, const unsigned char *p, size_t n, int k)
{
    size_t i;
    memset(r, 0, sizeof *r);
    while (n > 0 && *p == 0) { p++; n--; }
    if (n > (size_t)k * 4) return 0;
    for (i = 0; i < n; i++) r->d[i / 4] |= (uint32_t)p[n - 1 - i] << (8 * (i % 4));
    r->k = k;
    return 1;
}

static int bn_cmp(const uint32_t *a, const uint32_t *b, int k)
{
    int i;
    for (i = k - 1; i >= 0; i--)
        if (a[i] != b[i]) return a[i] > b[i] ? 1 : -1;
    return 0;
}

static void bn_sub(uint32_t *a, const uint32_t *b, int k)
{
    uint64_t borrow = 0;
    int i;
    for (i = 0; i < k; i++) {
        uint64_t t = (uint64_t)a[i] - b[i] - borrow;
        a[i] = (uint32_t)t;
        borrow = (t >> 63) & 1;
    }
}

/* r = a * b * R^-1 mod n (CIOS Montgomery). r may alias a or b. */
static void montmul(uint32_t *r, const uint32_t *a, const uint32_t *b, const uint32_t *n, uint32_t n0inv, int k)
{
    uint32_t t[MAXL + 2];
    int i, j;
    memset(t, 0, sizeof(uint32_t) * (k + 2));
    for (i = 0; i < k; i++) {
        uint64_t c = 0, s;
        uint32_t m;
        for (j = 0; j < k; j++) {
            s = (uint64_t)t[j] + (uint64_t)a[j] * b[i] + c;
            t[j] = (uint32_t)s; c = s >> 32;
        }
        s = (uint64_t)t[k] + c; t[k] = (uint32_t)s; t[k + 1] = (uint32_t)(s >> 32);
        m = t[0] * n0inv;
        s = (uint64_t)t[0] + (uint64_t)m * n[0]; c = s >> 32;
        for (j = 1; j < k; j++) {
            s = (uint64_t)t[j] + (uint64_t)m * n[j] + c;
            t[j - 1] = (uint32_t)s; c = s >> 32;
        }
        s = (uint64_t)t[k] + c; t[k - 1] = (uint32_t)s;
        t[k] = t[k + 1] + (uint32_t)(s >> 32);
    }
    if (t[k] || bn_cmp(t, n, k) >= 0) bn_sub(t, n, k);   /* t[k] borrow cancels */
    memcpy(r, t, sizeof(uint32_t) * k);
}

int rsa_verify_pkcs1(const unsigned char *nb, size_t nlen, const unsigned char *eb, size_t elen,
                     const unsigned char *sig, size_t siglen, int hashalg,
                     const unsigned char *digest)
{
    static const unsigned char pre256[] = { 0x30,0x31,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x01,0x05,0x00,0x04,0x20 };
    static const unsigned char pre512[] = { 0x30,0x51,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x03,0x05,0x00,0x04,0x40 };
    bn n, s, x, r2, one;
    unsigned char em[MAXL * 4];
    size_t modbytes, i, hl = hashalg == 512 ? 64 : 32;
    const unsigned char *pre = hashalg == 512 ? pre512 : pre256;
    size_t pl = sizeof pre256;
    uint32_t n0inv, inv;
    int k, bit, ebits, top;
    uint64_t ev = 0;

    while (nlen > 0 && *nb == 0) { nb++; nlen--; }
    while (elen > 0 && *eb == 0) { eb++; elen--; }
    if (nlen < 128 || nlen > MAXL * 4 || elen == 0 || elen > 8) return 0;
    if (!(nb[nlen - 1] & 1)) return 0;
    for (i = 0; i < elen; i++) ev = (ev << 8) | eb[i];
    modbytes = nlen;
    k = (int)((nlen + 3) / 4);
    if (!bn_from_bytes(&n, nb, nlen, k)) return 0;
    if (siglen > modbytes + 1 || !bn_from_bytes(&s, sig, siglen, k)) return 0;
    if (bn_cmp(s.d, n.d, k) >= 0) return 0;

    inv = n.d[0];
    for (i = 0; i < 5; i++) inv *= 2 - n.d[0] * inv;
    n0inv = (uint32_t)(0u - inv);

    /* R^2 mod n by doubling 1 a total of 64k times */
    memset(&r2, 0, sizeof r2); r2.d[0] = 1;
    for (i = 0; i < (size_t)64 * k; i++) {
        uint32_t carry = 0;
        int j;
        for (j = 0; j < k; j++) { uint32_t v = r2.d[j]; r2.d[j] = (v << 1) | carry; carry = v >> 31; }
        if (carry || bn_cmp(r2.d, n.d, k) >= 0) bn_sub(r2.d, n.d, k);
    }
    montmul(s.d, s.d, r2.d, n.d, n0inv, k);       /* s in Montgomery form */
    memcpy(x.d, s.d, sizeof(uint32_t) * k);
    for (top = 63; top >= 0 && !((ev >> top) & 1); top--) {}
    ebits = top;
    for (bit = ebits - 1; bit >= 0; bit--) {
        montmul(x.d, x.d, x.d, n.d, n0inv, k);
        if ((ev >> bit) & 1) montmul(x.d, x.d, s.d, n.d, n0inv, k);
    }
    memset(&one, 0, sizeof one); one.d[0] = 1;
    montmul(x.d, x.d, one.d, n.d, n0inv, k);

    for (i = 0; i < modbytes; i++) em[modbytes - 1 - i] = (unsigned char)(x.d[i / 4] >> (8 * (i % 4)));
    /* 00 01 FF..FF 00 DigestInfo H */
    if (modbytes < 11 + pl + hl) return 0;
    if (em[0] != 0 || em[1] != 1) return 0;
    for (i = 2; i < modbytes - pl - hl - 1; i++) if (em[i] != 0xff) return 0;
    if (em[i] != 0) return 0;
    i++;
    if (memcmp(em + i, pre, pl) != 0) return 0;
    if (memcmp(em + i + pl, digest, hl) != 0) return 0;
    return 1;
}
