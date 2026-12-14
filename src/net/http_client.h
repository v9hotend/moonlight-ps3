// Minimal blocking HTTP/1.1 client for the GameStream host: plain HTTP, or HTTPS
// with a client certificate (mutual TLS) and a pinned server certificate.
#pragma once
#include <string>

struct HttpRequest {
	std::string host;
	int port = 47989;
	std::string path_and_query;   // e.g. "/serverinfo?uniqueid=..."
	int timeout_ms = 5000;        // connect and per-read timeout; 0 = wait forever

	// HTTPS (mutual TLS). The server must present exactly pinned_cert_pem.
	bool tls = false;
	std::string client_cert_pem, client_key_pem, pinned_cert_pem;

	// POST if post_body is set, otherwise GET.
	std::string post_body, content_type;
};

struct HttpResponse {
	int status = 0;     // HTTP status code; 0 if the request failed
	std::string body;
	std::string error;  // set when status == 0
};

HttpResponse http_request(const HttpRequest &req);

// Convenience: plain HTTP GET.
HttpResponse http_get(const std::string &host, int port, const std::string &path_and_query,
                      int timeout_ms);
