#include "http_client.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <net/net.h>
#include <net/poll.h>
#include <net/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>

#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/pk.h>
#include <mbedtls/error.h>

extern "C" void arc4random_buf(void *buf, size_t n);  // ports/ps3 (hardware RNG)

namespace {

int rng(void *, unsigned char *out, size_t len)
{
	arc4random_buf(out, len);
	return 0;
}

bool resolve(const std::string &host, struct in_addr *out)
{
	if (inet_pton(AF_INET, host.c_str(), out) == 1)
		return true;
	struct hostent *he = gethostbyname(host.c_str());
	if (!he || !he->h_addr_list || !he->h_addr_list[0])
		return false;
	memcpy(out, he->h_addr_list[0], sizeof *out);
	return true;
}

// Waits for events on fd; timeout_ms <= 0 waits forever. Returns false on timeout.
bool wait_for(int fd, short events, int timeout_ms)
{
	struct pollfd p;
	p.fd = fd;
	p.events = events;
	p.revents = 0;
	return poll(&p, 1, timeout_ms > 0 ? timeout_ms : -1) > 0 &&
	       (p.revents & (events | POLLHUP | POLLERR));
}

int connect_tcp(const std::string &host, int port, int timeout_ms, std::string &error)
{
	char msg[160];
	struct in_addr addr;
	if (!resolve(host, &addr)) {
		error = "cannot resolve " + host;
		return -1;
	}
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) {
		snprintf(msg, sizeof msg, "socket() failed: %d", errno);
		error = msg;
		return -1;
	}
	int on = 1, off = 0;
	setsockopt(fd, SOL_SOCKET, SO_NBIO, &on, sizeof on);
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof sin);
	sin.sin_len = sizeof sin;
	sin.sin_family = AF_INET;
	sin.sin_port = htons((unsigned short)port);
	sin.sin_addr = addr;
	int r = connect(fd, (struct sockaddr *)&sin, sizeof sin);
	if (r < 0 && errno != EINPROGRESS && errno != EWOULDBLOCK) {
		snprintf(msg, sizeof msg, "connect() failed: %d", errno);
		error = msg;
		close(fd);
		return -1;
	}
	if (r < 0) {
		int soerr = 0;
		socklen_t len = sizeof soerr;
		bool ready = wait_for(fd, POLLOUT, timeout_ms > 0 ? timeout_ms : 10000);
		if (!ready || getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &len) < 0 || soerr != 0) {
			if (soerr)
				snprintf(msg, sizeof msg, "connect to %s:%d failed (error %d%s)", host.c_str(),
				         port, soerr,
				         soerr == ECONNREFUSED ? ", connection refused: is Sunshine running?" : "");
			else
				snprintf(msg, sizeof msg, "connect to %s:%d timed out", host.c_str(), port);
			error = msg;
			close(fd);
			return -1;
		}
	}
	setsockopt(fd, SOL_SOCKET, SO_NBIO, &off, sizeof off);
	return fd;
}

// ---- transports ----

struct Conn {
	int fd = -1;
	int timeout_ms = 5000;
	bool tls = false;
	mbedtls_ssl_context ssl;
	mbedtls_ssl_config conf;
	mbedtls_x509_crt own_crt, pinned;
	mbedtls_pk_context own_key;

	Conn()
	{
		mbedtls_ssl_init(&ssl);
		mbedtls_ssl_config_init(&conf);
		mbedtls_x509_crt_init(&own_crt);
		mbedtls_x509_crt_init(&pinned);
		mbedtls_pk_init(&own_key);
	}
	~Conn()
	{
		if (tls)
			mbedtls_ssl_close_notify(&ssl);
		mbedtls_ssl_free(&ssl);
		mbedtls_ssl_config_free(&conf);
		mbedtls_x509_crt_free(&own_crt);
		mbedtls_x509_crt_free(&pinned);
		mbedtls_pk_free(&own_key);
		if (fd >= 0)
			close(fd);
	}

	bool send_all(const std::string &data)
	{
		size_t off = 0;
		while (off < data.size()) {
			int n;
			if (tls) {
				n = mbedtls_ssl_write(&ssl, (const unsigned char *)data.data() + off, data.size() - off);
				if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE)
					continue;
			} else {
				n = (int)send(fd, data.data() + off, data.size() - off, 0);
			}
			if (n <= 0)
				return false;
			off += n;
		}
		return true;
	}

	// >0 bytes read, 0 = closed, -1 = error, -2 = timeout
	int recv_some(char *buf, size_t len)
	{
		if (tls) {
			int n = mbedtls_ssl_read(&ssl, (unsigned char *)buf, len);
			if (n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || n == 0)
				return 0;
			if (n == MBEDTLS_ERR_SSL_TIMEOUT)
				return -2;
			return n < 0 ? -1 : n;
		}
		if (!wait_for(fd, POLLIN, timeout_ms))
			return -2;
		ssize_t n = recv(fd, buf, len, 0);
		return n < 0 ? -1 : (int)n;
	}
};

int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
	Conn *c = (Conn *)ctx;
	ssize_t n = send(c->fd, buf, len, 0);
	return n < 0 ? MBEDTLS_ERR_SSL_INTERNAL_ERROR : (int)n;
}

int bio_recv_timeout(void *ctx, unsigned char *buf, size_t len, uint32_t timeout)
{
	Conn *c = (Conn *)ctx;
	if (!wait_for(c->fd, POLLIN, (int)timeout))
		return MBEDTLS_ERR_SSL_TIMEOUT;
	ssize_t n = recv(c->fd, buf, len, 0);
	return n < 0 ? MBEDTLS_ERR_SSL_INTERNAL_ERROR : (int)n;
}

std::string tls_error(const char *what, int r)
{
	char buf[128];
	mbedtls_strerror(r, buf, sizeof buf);
	return std::string(what) + ": " + buf;
}

// Parses a PEM string; mbedTLS needs the terminating NUL counted in the length.
int parse_crt(mbedtls_x509_crt *crt, const std::string &pem)
{
	return mbedtls_x509_crt_parse(crt, (const unsigned char *)pem.c_str(), pem.size() + 1);
}

bool start_tls(Conn &c, const HttpRequest &req, std::string &error)
{
	int r;
	if ((r = parse_crt(&c.own_crt, req.client_cert_pem)) != 0 ||
	    (r = mbedtls_pk_parse_key(&c.own_key, (const unsigned char *)req.client_key_pem.c_str(),
	                              req.client_key_pem.size() + 1, NULL, 0, rng, NULL)) != 0) {
		error = tls_error("client certificate", r);
		return false;
	}
	if (req.pinned_cert_pem.empty() || (r = parse_crt(&c.pinned, req.pinned_cert_pem)) != 0) {
		error = "no valid pinned server certificate";
		return false;
	}
	if ((r = mbedtls_ssl_config_defaults(&c.conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
	                                     MBEDTLS_SSL_PRESET_DEFAULT)) != 0) {
		error = tls_error("TLS config", r);
		return false;
	}
	// GameStream hosts use self-signed certificates: we check by pinning instead.
	mbedtls_ssl_conf_authmode(&c.conf, MBEDTLS_SSL_VERIFY_OPTIONAL);
	mbedtls_ssl_conf_max_tls_version(&c.conf, MBEDTLS_SSL_VERSION_TLS1_2);
	mbedtls_ssl_conf_rng(&c.conf, rng, NULL);
	mbedtls_ssl_conf_read_timeout(&c.conf, c.timeout_ms > 0 ? c.timeout_ms : 0);
	if ((r = mbedtls_ssl_conf_own_cert(&c.conf, &c.own_crt, &c.own_key)) != 0 ||
	    (r = mbedtls_ssl_setup(&c.ssl, &c.conf)) != 0) {
		error = tls_error("TLS setup", r);
		return false;
	}
	mbedtls_ssl_set_bio(&c.ssl, &c, bio_send, NULL, bio_recv_timeout);
	while ((r = mbedtls_ssl_handshake(&c.ssl)) != 0) {
		if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) {
			error = tls_error("TLS handshake", r);
			return false;
		}
	}
	c.tls = true;

	const mbedtls_x509_crt *peer = mbedtls_ssl_get_peer_cert(&c.ssl);
	if (!peer || peer->raw.len != c.pinned.raw.len ||
	    memcmp(peer->raw.p, c.pinned.raw.p, peer->raw.len) != 0) {
		error = "the host's certificate does not match the pinned one";
		return false;
	}
	return true;
}

std::string lower(std::string s)
{
	for (auto &ch : s)
		ch = (char)tolower((unsigned char)ch);
	return s;
}

}  // namespace

HttpResponse http_request(const HttpRequest &req)
{
	HttpResponse resp;
	Conn c;
	c.timeout_ms = req.timeout_ms;
	c.fd = connect_tcp(req.host, req.port, req.timeout_ms, resp.error);
	if (c.fd < 0)
		return resp;
	if (req.tls && !start_tls(c, req, resp.error))
		return resp;

	std::string msg = (req.post_body.empty() ? "GET " : "POST ") + req.path_and_query +
	                  " HTTP/1.1\r\nHost: " + req.host + ":" + std::to_string(req.port) +
	                  "\r\nConnection: close\r\n";
	if (!req.post_body.empty())
		msg += "Content-Type: " + (req.content_type.empty() ? std::string("application/octet-stream")
		                                                     : req.content_type) +
		       "\r\nContent-Length: " + std::to_string(req.post_body.size()) + "\r\n";
	msg += "\r\n" + req.post_body;
	if (!c.send_all(msg)) {
		resp.error = "send failed";
		return resp;
	}

	// Read until the body is complete (Content-Length) or the host closes.
	std::string raw;
	char buf[4096];
	size_t hdr_end = std::string::npos, want = std::string::npos;
	for (;;) {
		int n = c.recv_some(buf, sizeof buf);
		if (n == -2) {
			resp.error = "timed out waiting for the response";
			return resp;
		}
		if (n <= 0)
			break;
		raw.append(buf, n);
		if (hdr_end == std::string::npos && (hdr_end = raw.find("\r\n\r\n")) != std::string::npos) {
			std::string h = lower(raw.substr(0, hdr_end));
			size_t cl = h.find("content-length:");
			if (cl != std::string::npos)
				want = hdr_end + 4 + strtoul(h.c_str() + cl + 15, NULL, 10);
		}
		if (want != std::string::npos && raw.size() >= want)
			break;
		if (raw.size() > 8 * 1024 * 1024)
			break;
	}

	if (raw.compare(0, 5, "HTTP/") != 0 || hdr_end == std::string::npos) {
		resp.error = raw.empty() ? "connection closed without a response" : "malformed HTTP response";
		return resp;
	}
	resp.status = atoi(raw.c_str() + raw.find(' ') + 1);
	resp.body = raw.substr(hdr_end + 4, want == std::string::npos ? std::string::npos : want - hdr_end - 4);
	if (lower(raw.substr(0, hdr_end)).find("transfer-encoding: chunked") != std::string::npos) {
		std::string out;
		size_t pos = 0;
		while (pos < resp.body.size()) {
			size_t eol = resp.body.find("\r\n", pos);
			if (eol == std::string::npos)
				break;
			size_t len = strtoul(resp.body.c_str() + pos, NULL, 16);
			if (len == 0)
				break;
			out += resp.body.substr(eol + 2, len);
			pos = eol + 2 + len + 2;
		}
		resp.body = out;
	}
	return resp;
}

HttpResponse http_get(const std::string &host, int port, const std::string &path_and_query,
                      int timeout_ms)
{
	HttpRequest req;
	req.host = host;
	req.port = port;
	req.path_and_query = path_and_query;
	req.timeout_ms = timeout_ms;
	return http_request(req);
}
