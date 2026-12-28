#include "aes128.h"
#include <string.h>

typedef unsigned char u8;

static u8 s_sbox[256], s_inv[256];
static bool s_init = false;

static inline u8 rotl8(u8 x, int n) { return (u8)((x << n) | (x >> (8 - n))); }

// Builds the S-box from the GF(2^8) inverse instead of a typed-in table.
static void initTables()
{
    u8 p = 1, q = 1;
    do {
        p = (u8)(p ^ (u8)(p << 1) ^ ((p & 0x80) ? 0x1B : 0));
        q ^= (u8)(q << 1);
        q ^= (u8)(q << 2);
        q ^= (u8)(q << 4);
        if (q & 0x80) q ^= 0x09;
        u8 x = (u8)(q ^ rotl8(q, 1) ^ rotl8(q, 2) ^ rotl8(q, 3) ^ rotl8(q, 4));
        s_sbox[p] = (u8)(x ^ 0x63);
    } while (p != 1);
    s_sbox[0] = 0x63;
    for (int i = 0; i < 256; ++i) s_inv[s_sbox[i]] = (u8)i;
    s_init = true;
}

static inline u8 xt(u8 x) { return (u8)((x << 1) ^ ((x & 0x80) ? 0x1B : 0)); }
static u8 gmul(u8 a, u8 b)
{
    u8 r = 0;
    while (b) { if (b & 1) r ^= a; a = xt(a); b >>= 1; }
    return r;
}

static void expandKey(const u8 *key, u8 *rk /* 176 */)
{
    memcpy(rk, key, 16);
    u8 rcon = 1;
    for (int i = 16; i < 176; i += 4) {
        u8 t[4] = { rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1] };
        if (i % 16 == 0) {
            u8 tmp = t[0];
            t[0] = (u8)(s_sbox[t[1]] ^ rcon); t[1] = s_sbox[t[2]]; t[2] = s_sbox[t[3]]; t[3] = s_sbox[tmp];
            rcon = xt(rcon);
        }
        for (int j = 0; j < 4; ++j) rk[i + j] = (u8)(rk[i - 16 + j] ^ t[j]);
    }
}

// state[r + 4c] = byte r of column c (input order).
static void decryptBlock(const u8 *rk, u8 *s)
{
    for (int i = 0; i < 16; ++i) s[i] ^= rk[160 + i];
    for (int round = 9; round >= 0; --round) {
        u8 t[16];
        for (int r = 0; r < 4; ++r)                     // InvShiftRows + InvSubBytes
            for (int c = 0; c < 4; ++c)
                t[r + 4 * ((c + r) & 3)] = s_inv[s[r + 4 * c]];
        for (int i = 0; i < 16; ++i) s[i] = (u8)(t[i] ^ rk[round * 16 + i]);
        if (round == 0) break;
        for (int c = 0; c < 4; ++c) {                   // InvMixColumns
            u8 *a = s + 4 * c;
            u8 a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3];
            a[0] = (u8)(gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9));
            a[1] = (u8)(gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13));
            a[2] = (u8)(gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11));
            a[3] = (u8)(gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14));
        }
    }
}

QByteArray aes128CbcDecrypt(const QByteArray &data, const QByteArray &key16, const QByteArray &iv16)
{
    if (!s_init) initTables();
    if (key16.size() != 16 || iv16.size() != 16 || data.isEmpty() || data.size() % 16) return QByteArray();
    u8 rk[176];
    expandKey((const u8 *)key16.constData(), rk);
    QByteArray out(data.size(), 0);
    u8 prev[16];
    memcpy(prev, iv16.constData(), 16);
    const u8 *in = (const u8 *)data.constData();
    u8 *o = (u8 *)out.data();
    for (int off = 0; off < data.size(); off += 16) {
        u8 blk[16];
        memcpy(blk, in + off, 16);
        decryptBlock(rk, blk);
        for (int i = 0; i < 16; ++i) o[off + i] = (u8)(blk[i] ^ prev[i]);
        memcpy(prev, in + off, 16);
    }
    int pad = (u8)out.at(out.size() - 1);
    if (pad < 1 || pad > 16) return QByteArray();
    out.chop(pad);
    return out;
}
