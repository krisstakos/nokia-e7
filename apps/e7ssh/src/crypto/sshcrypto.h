#ifndef SSHCRYPTO_H
#define SSHCRYPTO_H

/* The primitives SSH needs beyond TweetNaCl (which supplies X25519,
 * Ed25519, SHA-512 and Poly1305): SHA-256, the original 64-bit-nonce
 * ChaCha20 used by chacha20-poly1305@openssh.com, and RSA PKCS#1 v1.5
 * signature verification for rsa-sha2-256/512 host keys. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t h[8];
    uint64_t len;
    unsigned char buf[64];
    unsigned int used;
} sha256_ctx;

void sha256_init(sha256_ctx *c);
void sha256_update(sha256_ctx *c, const void *data, size_t n);
void sha256_final(sha256_ctx *c, unsigned char out[32]);
void sha256(const void *data, size_t n, unsigned char out[32]);

/* ChaCha20 (DJB variant: 64-bit block counter, 64-bit nonce). out may equal in. */
void chacha20_djb(unsigned char *out, const unsigned char *in, size_t n,
                  const unsigned char key[32], const unsigned char nonce[8], uint64_t counter);

/* RSA PKCS#1 v1.5 verify. n/e/sig are big-endian byte strings (leading zeros
 * allowed). hashalg: 256 or 512. Returns 1 if valid. Moduli up to 8192 bits. */
int rsa_verify_pkcs1(const unsigned char *n, size_t nlen, const unsigned char *e, size_t elen,
                     const unsigned char *sig, size_t siglen, int hashalg,
                     const unsigned char *digest);

#ifdef __cplusplus
}
#endif

#endif
