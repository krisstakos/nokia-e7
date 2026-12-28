/* mbedTLS overrides for the Nokia E7 (Symbian^3/Belle, Open C).
 * Included after the default config via MBEDTLS_USER_CONFIG_FILE. */
#ifndef MBEDTLS_E7_CONFIG_H
#define MBEDTLS_E7_CONFIG_H

/* No /dev/urandom on Symbian: entropy comes from TRandom (e7/e7_entropy.cpp). */
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT

/* moonlight-common-c calls PSA from its control, input and audio threads. */
#define MBEDTLS_THREADING_C
#define MBEDTLS_THREADING_PTHREAD

/* No persistent PSA keys (they would need a file-backed ITS store). */
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_PSA_ITS_FILE_C

/* Open C is neither __unix__ nor Windows: our own ms clock and sockets. */
#define MBEDTLS_PLATFORM_MS_TIME_ALT
#undef MBEDTLS_NET_C

/* Unused, and pulls in POSIX timers. */
#undef MBEDTLS_TIMING_C

#endif
