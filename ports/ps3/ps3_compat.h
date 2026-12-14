// POSIX bits that PSL1GHT lacks, for building third-party network code
// (moonlight-common-c, enet) for the PS3. Force-included into those builds.
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <errno.h>
#include <sys/types.h>
#include <net/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <net/netdb.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---- IPv6 types. The PS3 stack is IPv4-only: these exist so code that handles
// both families compiles; getaddrinfo() below only ever returns AF_INET. ----
struct in6_addr {
	union {
		uint8_t s6_addr[16];
		uint32_t s6_addr32[4];
	};
};

struct sockaddr_in6 {
	uint8_t sin6_len;
	sa_family_t sin6_family;
	in_port_t sin6_port;
	uint32_t sin6_flowinfo;
	struct in6_addr sin6_addr;
	uint32_t sin6_scope_id;
};

struct sockaddr_storage {
	uint8_t ss_len;
	sa_family_t ss_family;
	char __ss_pad1[6];
	int64_t __ss_align;
	char __ss_pad2[112];
};

#define INET_ADDRSTRLEN 16
#define INET6_ADDRSTRLEN 46
#ifndef IPPROTO_IPV6
#define IPPROTO_IPV6 41
#endif
#ifndef IPV6_V6ONLY
#define IPV6_V6ONLY 27
#endif
#define IN6ADDR_ANY_INIT {{{0}}}
static const struct in6_addr in6addr_any = IN6ADDR_ANY_INIT;
#define IN6_IS_ADDR_V4MAPPED(a)                                                     \
	((a)->s6_addr32[0] == 0 && (a)->s6_addr32[1] == 0 && (a)->s6_addr32[2] == 0x0000ffff)

// ---- getaddrinfo() over gethostbyname() (IPv4 only) ----
#define AI_PASSIVE 0x0001
#define AI_CANONNAME 0x0002
#define AI_NUMERICHOST 0x0004
#define AI_V4MAPPED 0x0008
#define AI_ADDRCONFIG 0x0020
#define AI_NUMERICSERV 0x0400
#define NI_MAXHOST 1025
#define NI_MAXSERV 32
#ifndef NI_NUMERICHOST
#define NI_NUMERICHOST 0x0001
#define NI_NUMERICSERV 0x0002
#define NI_NAMEREQD 0x0004
#endif
#define EAI_AGAIN -3
#define EAI_FAIL -4
#define EAI_FAMILY -6
#define EAI_MEMORY -10
#define EAI_NONAME -2
#define EAI_SERVICE -8

int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints,
                struct addrinfo **res);
void freeaddrinfo(struct addrinfo *res);
const char *gai_strerror(int err);
int getnameinfo(const struct sockaddr *sa, socklen_t salen, char *host, socklen_t hostlen,
                char *serv, socklen_t servlen, int flags);

// ---- misc ----
// Fills buf with random bytes from the PS3's hardware RNG (used by expat and mbedTLS).
void arc4random_buf(void *buf, size_t n);

#ifndef TCP_NODELAY
#define TCP_NODELAY 0x01
#endif

#ifdef __cplusplus
}
#endif

// Non-blocking sockets on the PS3 are a socket option.
#ifndef SO_NONBLOCK
#define SO_NONBLOCK SO_NBIO
#endif

// ---- libc gaps in PSL1GHT's newlib ----
#include <time.h>
#ifdef __cplusplus
extern "C" {
#endif
void *aligned_alloc(size_t alignment, size_t size);
int nanosleep(const struct timespec *req, struct timespec *rem);
#ifdef __cplusplus
}
#endif
