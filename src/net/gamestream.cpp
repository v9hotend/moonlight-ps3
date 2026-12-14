#include "gamestream.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <expat.h>

extern "C" {
#include <Limelight.h>
void arc4random_buf(void *buf, size_t n);  // ports/ps3 (hardware RNG)
}

#include "http_client.h"
#include "serverinfo.h"

namespace {

std::string hex(const unsigned char *p, size_t n)
{
	static const char *d = "0123456789abcdef";
	std::string s;
	for (size_t i = 0; i < n; i++) {
		s += d[p[i] >> 4];
		s += d[p[i] & 15];
	}
	return s;
}

std::string client_query(const GsHost &host)
{
	unsigned char uuid[16];
	arc4random_buf(uuid, sizeof uuid);
	return "uniqueid=" + host.unique_id + "&uuid=" + hex(uuid, sizeof uuid);
}

HttpResponse https_get(const GsHost &host, const std::string &path_and_query, int timeout_ms)
{
	HttpRequest req;
	req.host = host.address;
	req.port = host.https_port;
	req.path_and_query = path_and_query;
	req.timeout_ms = timeout_ms;
	req.tls = true;
	req.client_cert_pem = host.identity.cert_pem;
	req.client_key_pem = host.identity.key_pem;
	req.pinned_cert_pem = host.server_cert_pem;
	return http_request(req);
}

// GET over HTTPS and parse the XML reply; checks the root status_code.
bool https_xml(const GsHost &host, const std::string &path_and_query, int timeout_ms,
               ServerInfo &out, std::string &error)
{
	if (host.server_cert_pem.empty()) {
		error = "not paired";
		return false;
	}
	HttpResponse r = https_get(host, path_and_query, timeout_ms);
	if (r.status == 0) {
		error = r.error;
		return false;
	}
	if (r.status != 200) {
		error = "HTTP " + std::to_string(r.status);
		return false;
	}
	out = parse_serverinfo(r.body);
	if (!out.ok) {
		error = out.error;
		return false;
	}
	return true;
}

// ---- /applist parsing: <root><App><AppTitle>..</AppTitle><ID>..</ID></App>... ----
struct AppListState {
	std::vector<GsApp> *apps;
	int depth = 0;
	std::string field, text, status;
	GsApp cur;
};

void XMLCALL al_start(void *ud, const XML_Char *name, const XML_Char **attrs)
{
	AppListState *st = (AppListState *)ud;
	st->depth++;
	if (st->depth == 1) {
		for (int i = 0; attrs[i]; i += 2)
			if (!strcmp(attrs[i], "status_code"))
				st->status = attrs[i + 1];
	} else if (st->depth == 2 && !strcmp(name, "App")) {
		st->cur = GsApp();
	} else if (st->depth == 3) {
		st->field = name;
		st->text.clear();
	}
}

void XMLCALL al_end(void *ud, const XML_Char *name)
{
	AppListState *st = (AppListState *)ud;
	if (st->depth == 3) {
		if (st->field == "AppTitle")
			st->cur.title = st->text;
		else if (st->field == "ID")
			st->cur.id = atoi(st->text.c_str());
	} else if (st->depth == 2 && !strcmp(name, "App")) {
		st->apps->push_back(st->cur);
	}
	st->depth--;
}

void XMLCALL al_text(void *ud, const XML_Char *s, int len)
{
	AppListState *st = (AppListState *)ud;
	if (st->depth == 3)
		st->text.append(s, len);
}

}  // namespace

bool gs_pair(GsHost &host, const std::string &pin, std::string &error)
{
	PAIRING_CONFIG cfg;
	memset(&cfg, 0, sizeof cfg);
	cfg.pin = pin.c_str();
	cfg.clientCertPem = host.identity.cert_pem.c_str();
	cfg.clientKeyPem = host.identity.key_pem.c_str();
	cfg.uniqueId = host.unique_id.c_str();
	cfg.clientDeviceName = "PS3";
	PPAIRING_CONTEXT ctx = LiAllocatePairingContext(&cfg);
	if (!ctx) {
		error = "cannot start pairing";
		return false;
	}

	std::string body, server_cert;
	bool have_body = false;
	int status;
	for (;;) {
		PHTTP_REQUEST_DATA rd = NULL;
		status = LiNextPairingStep(ctx, &rd, have_body ? (const uint8_t *)body.data() : NULL,
		                           have_body ? body.size() : 0);
		if (status != LI_PS_SEND_REQ)
			break;

		HttpRequest req;
		req.host = host.address;
		req.tls = rd->useHttps;
		req.port = rd->useHttps ? host.https_port : 47989;
		req.path_and_query = std::string(rd->path) + (rd->query ? std::string("?") + rd->query : "");
		req.timeout_ms = (int)rd->timeoutMs;  // 0 while waiting for the PIN: no timeout
		if (rd->postBody) {
			req.post_body.assign((const char *)rd->postBody, rd->postBodyLength);
			req.content_type = rd->contentType ? rd->contentType : "";
		}
		if (rd->useHttps) {
			req.client_cert_pem = host.identity.cert_pem;
			req.client_key_pem = host.identity.key_pem;
			req.pinned_cert_pem = rd->unverifiedCertPem ? rd->unverifiedCertPem : host.server_cert_pem;
		}
		if (rd->unverifiedCertPem)
			server_cert = rd->unverifiedCertPem;
		LiFreeHttpRequestData(rd);

		HttpResponse r = http_request(req);
		have_body = r.status != 0;
		body = r.body;
		if (!have_body)
			error = r.error;  // reported if pairing then fails
	}
	LiFreePairingContext(ctx);

	switch (status) {
	case LI_PS_OK:
		if (server_cert.empty()) {
			error = "paired, but the host's certificate was not seen";
			return false;
		}
		host.server_cert_pem = server_cert;
		error.clear();
		return true;
	case LI_PS_INCORRECT_PIN: error = "incorrect PIN"; break;
	case LI_PS_ALREADY_IN_PROGRESS: error = "the host is already pairing with another device"; break;
	case LI_PS_CRYPTO_ERROR: error = "crypto error during pairing"; break;
	case LI_PS_INVALID_RESP: error = "invalid response from the host"; break;
	case LI_PS_MISSING_RESP: error = "no response from the host" + (error.empty() ? "" : ": " + error); break;
	case LI_PS_SERVER_ERROR: error = "the host reported an error"; break;
	default: error = "pairing failed (" + std::to_string(status) + ")"; break;
	}
	return false;
}

bool gs_applist(const GsHost &host, std::vector<GsApp> &apps, std::string &error)
{
	apps.clear();
	if (host.server_cert_pem.empty()) {
		error = "not paired";
		return false;
	}
	HttpResponse r = https_get(host, "/applist?" + client_query(host), 10000);
	if (r.status != 200) {
		error = r.status ? "HTTP " + std::to_string(r.status) : r.error;
		return false;
	}
	AppListState st;
	st.apps = &apps;
	XML_Parser p = XML_ParserCreate("UTF-8");
	XML_SetUserData(p, &st);
	XML_SetElementHandler(p, al_start, al_end);
	XML_SetCharacterDataHandler(p, al_text);
	bool ok = XML_Parse(p, r.body.data(), (int)r.body.size(), 1) != XML_STATUS_ERROR;
	if (!ok)
		error = std::string("XML error: ") + XML_ErrorString(XML_GetErrorCode(p));
	XML_ParserFree(p);
	if (ok && st.status != "200") {
		error = "host status " + st.status;
		ok = false;
	}
	return ok;
}

bool gs_launch(const GsHost &host, int app_id, int width, int height, int fps, GsLaunch &out,
               std::string &error)
{
	arc4random_buf(out.rikey, sizeof out.rikey);
	unsigned char id[4];
	arc4random_buf(id, sizeof id);
	out.rikeyid = (int)(((unsigned)id[0] << 24 | id[1] << 16 | id[2] << 8 | id[3]) & 0x7fffffff);

	char q[512];
	snprintf(q, sizeof q,
	         // sops=1 ("optimize game settings") lets Sunshine switch the PC display to the stream size
	         "/launch?%s&appid=%d&mode=%dx%dx%d&additionalStates=1&sops=1&rikey=%s&rikeyid=%d"
	         "&localAudioPlayMode=0&surroundAudioInfo=196610&remoteControllersBitmap=1&gcmap=1%s",
	         client_query(host).c_str(), app_id, width, height, fps,
	         hex(out.rikey, sizeof out.rikey).c_str(), out.rikeyid, LiGetLaunchUrlQueryParameters());
	ServerInfo info;
	if (!https_xml(host, q, 30000, info, error))  // launching an app can take a while
		return false;
	out.session_url = info.get("sessionUrl0");
	if (info.get("gamesession") == "0") {
		error = "the host did not start the app";
		return false;
	}
	return true;
}

bool gs_resume(const GsHost &host, GsLaunch &out, std::string &error)
{
	arc4random_buf(out.rikey, sizeof out.rikey);
	unsigned char id[4];
	arc4random_buf(id, sizeof id);
	out.rikeyid = (int)(((unsigned)id[0] << 24 | id[1] << 16 | id[2] << 8 | id[3]) & 0x7fffffff);

	char q[512];
	snprintf(q, sizeof q,
	         "/resume?%s&rikey=%s&rikeyid=%d&surroundAudioInfo=196610&remoteControllersBitmap=1&gcmap=1%s",
	         client_query(host).c_str(), hex(out.rikey, sizeof out.rikey).c_str(), out.rikeyid,
	         LiGetLaunchUrlQueryParameters());
	ServerInfo info;
	if (!https_xml(host, q, 30000, info, error))
		return false;
	if (info.get("resume") == "0") {
		error = "the host could not resume the app";
		return false;
	}
	out.session_url = info.get("sessionUrl0");
	return true;
}

bool gs_cancel(const GsHost &host, std::string &error)
{
	ServerInfo info;
	if (!https_xml(host, "/cancel?" + client_query(host), 10000, info, error))
		return false;
	if (info.get("cancel") == "0") {
		error = "the host refused to quit the app";
		return false;
	}
	return true;
}
