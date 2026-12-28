/* mbedTLS 3.6 overrides for E7 Torrent (Symbian^3/Anna/Belle, Open C), also
 * used by the Simulator/desktop build. Included after the default config via
 * MBEDTLS_USER_CONFIG_FILE. The defaults already give TLS 1.3 + TLS 1.2
 * clients with ECDHE (X25519, P-256/384), AES-GCM, ChaCha20-Poly1305, RSA/ECDSA
 * certificate chains and SNI. */
#ifndef MBEDTLS_E7_CONFIG_H
#define MBEDTLS_E7_CONFIG_H

/* No /dev/urandom on Symbian: entropy comes from TRandom (e7/e7_platform.cpp). */
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT

/* TLS runs on the GUI thread over QTcpSocket: no threading layer needed. */
#undef MBEDTLS_THREADING_C
#undef MBEDTLS_THREADING_PTHREAD

/* No persistent PSA keys (they would need a file-backed ITS store). */
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_PSA_ITS_FILE_C

/* Open C is neither __unix__ nor Windows: our own ms clock; sockets are Qt's. */
#define MBEDTLS_PLATFORM_MS_TIME_ALT
#undef MBEDTLS_NET_C
#undef MBEDTLS_TIMING_C

#endif
