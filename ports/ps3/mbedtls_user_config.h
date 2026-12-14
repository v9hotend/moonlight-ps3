// mbedTLS adjustments for the PS3 (applied on top of the default configuration).
#pragma once

// No /dev/urandom: entropy comes from the hardware RNG (mbedtls_hardware_poll in ps3_compat.c).
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT

// We bring our own sockets and timing; these modules assume POSIX.
#undef MBEDTLS_NET_C
#undef MBEDTLS_TIMING_C

// No persistent PSA keys.
#undef MBEDTLS_PSA_ITS_FILE_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C

// Not needed by Moonlight; keeps the library smaller.
#undef MBEDTLS_SSL_PROTO_DTLS
#undef MBEDTLS_SSL_DTLS_ANTI_REPLAY
#undef MBEDTLS_SSL_DTLS_HELLO_VERIFY
#undef MBEDTLS_SSL_DTLS_CLIENT_PORT_REUSE
#undef MBEDTLS_SSL_DTLS_CONNECTION_ID
#undef MBEDTLS_SSL_COOKIE_C

// No clock_gettime-based ms timer: mbedtls_ms_time() is in ps3_compat.c (lv2 system time).
#define MBEDTLS_PLATFORM_MS_TIME_ALT
