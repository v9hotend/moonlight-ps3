// expat configuration for the PS3 (big-endian PowerPC, newlib).
#pragma once
#define BYTEORDER 4321
#define WORDS_BIGENDIAN 1
#define HAVE_ARC4RANDOM_BUF 1  // provided by ports/ps3/ps3_compat.c (hardware RNG)
#define HAVE_FCNTL_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_MEMORY_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRINGS_H 1
#define HAVE_STRING_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_UNISTD_H 1
#define STDC_HEADERS 1
#define XML_NS 1
#define XML_GE 0             // no general entities: the host's XML never needs them
#define XML_CONTEXT_BYTES 1024
#define PACKAGE_NAME "expat"
#define PACKAGE_VERSION "2.11.0"
void arc4random_buf(void *buf, unsigned long n);
