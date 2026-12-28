/* mbedTLS overrides for the radio on the Nokia E7 (Symbian^3/Belle, Open C).
 * Same as apps/moonlight/e7/mbedtls_e7_config.h; included after the default
 * config via MBEDTLS_USER_CONFIG_FILE. */
#ifndef MBEDTLS_RADIO_CONFIG_H
#define MBEDTLS_RADIO_CONFIG_H

/* No /dev/urandom on Symbian: entropy comes from TRandom (tls/tls_platform.cpp). */
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT

/* An old connection can still be closing on its thread while a new one starts. */
#define MBEDTLS_THREADING_C
#define MBEDTLS_THREADING_PTHREAD

/* No persistent PSA keys (they would need a file-backed ITS store). */
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_PSA_ITS_FILE_C

/* Open C is neither __unix__ nor Windows: our own ms clock and sockets. */
#define MBEDTLS_PLATFORM_MS_TIME_ALT
#undef MBEDTLS_NET_C
#undef MBEDTLS_TIMING_C

#endif
