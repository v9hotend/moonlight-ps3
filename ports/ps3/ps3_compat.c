// Implementations for ps3_compat.h, plus the entropy hook mbedTLS needs.
#include "ps3_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <lv2/system.h>

void arc4random_buf(void *buf, size_t n)
{
	// sysGetRandomNumber returns at most 0x1000 bytes per call.
	uint8_t *p = (uint8_t *)buf;
	while (n > 0) {
		size_t chunk = n > 0x1000 ? 0x1000 : n;
		sysGetRandomNumber(p, chunk);
		p += chunk;
		n -= chunk;
	}
}

// mbedTLS entropy source (MBEDTLS_ENTROPY_HARDWARE_ALT).
int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen)
{
	(void)data;
	arc4random_buf(output, len);
	*olen = len;
	return 0;
}

int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints,
                struct addrinfo **res)
{
	if (hints && hints->ai_family != AF_UNSPEC && hints->ai_family != AF_INET)
		return EAI_FAMILY;

	struct in_addr addr;
	if (node == NULL) {
		addr.s_addr = (hints && (hints->ai_flags & AI_PASSIVE)) ? INADDR_ANY : INADDR_LOOPBACK;
	} else if (inet_pton(AF_INET, node, &addr) != 1) {
		if (hints && (hints->ai_flags & AI_NUMERICHOST))
			return EAI_NONAME;
		struct hostent *he = gethostbyname(node);
		if (!he || he->h_addrtype != AF_INET || !he->h_addr_list || !he->h_addr_list[0])
			return EAI_NONAME;
		memcpy(&addr, he->h_addr_list[0], sizeof addr);
	}

	int port = 0;
	if (service) {
		char *end;
		long v = strtol(service, &end, 10);
		if (*end != '\0' || v < 0 || v > 65535)
			return EAI_SERVICE;
		port = (int)v;
	}

	// One allocation: the addrinfo followed by its sockaddr_in.
	struct addrinfo *ai = (struct addrinfo *)calloc(1, sizeof *ai + sizeof(struct sockaddr_in));
	if (!ai)
		return EAI_MEMORY;
	struct sockaddr_in *sin = (struct sockaddr_in *)(ai + 1);
	sin->sin_len = sizeof *sin;
	sin->sin_family = AF_INET;
	sin->sin_port = htons((in_port_t)port);
	sin->sin_addr = addr;
	ai->ai_family = AF_INET;
	ai->ai_socktype = hints ? hints->ai_socktype : 0;
	ai->ai_protocol = hints ? hints->ai_protocol : 0;
	ai->ai_addrlen = sizeof *sin;
	ai->ai_addr = (struct sockaddr *)sin;
	*res = ai;
	return 0;
}

void freeaddrinfo(struct addrinfo *res)
{
	while (res) {
		struct addrinfo *next = res->ai_next;
		free(res);
		res = next;
	}
}

const char *gai_strerror(int err)
{
	switch (err) {
	case EAI_NONAME: return "name not found";
	case EAI_FAMILY: return "address family not supported";
	case EAI_MEMORY: return "out of memory";
	case EAI_SERVICE: return "bad service";
	default: return "resolver error";
	}
}

int getnameinfo(const struct sockaddr *sa, socklen_t salen, char *host, socklen_t hostlen,
                char *serv, socklen_t servlen, int flags)
{
	(void)flags;
	if (!sa || sa->sa_family != AF_INET || salen < sizeof(struct sockaddr_in))
		return EAI_FAMILY;
	const struct sockaddr_in *sin = (const struct sockaddr_in *)sa;
	if (host && hostlen && !inet_ntop(AF_INET, &sin->sin_addr, host, hostlen))
		return EAI_FAIL;
	if (serv && servlen)
		snprintf(serv, servlen, "%u", ntohs(sin->sin_port));
	return 0;
}

// mbedTLS millisecond clock (MBEDTLS_PLATFORM_MS_TIME_ALT); mbedtls_ms_time_t is int64_t.
#include <lv2/systime.h>
int64_t mbedtls_ms_time(void)
{
	return sysGetSystemTime() / 1000;
}

#include <malloc.h>
#include <unistd.h>

void *aligned_alloc(size_t alignment, size_t size)
{
	return memalign(alignment, size);
}

int nanosleep(const struct timespec *req, struct timespec *rem)
{
	u64 us = (u64)req->tv_sec * 1000000ULL + (u64)(req->tv_nsec + 999) / 1000;
	while (us > 0) {
		u32 chunk = us > 1000000000ULL ? 1000000000U : (u32)us;
		usleep(chunk);
		us -= chunk;
	}
	if (rem) {
		rem->tv_sec = 0;
		rem->tv_nsec = 0;
	}
	return 0;
}
