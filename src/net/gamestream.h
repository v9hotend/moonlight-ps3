// GameStream host operations over HTTP/HTTPS: pairing, app list, launch, quit.
#pragma once
#include <string>
#include <vector>

#include "identity.h"

struct GsHost {
	std::string address;           // IPv4 or host name
	int https_port = 47984;
	std::string unique_id;         // 16 hex digits
	ClientIdentity identity;
	std::string server_cert_pem;   // pinned after pairing; empty if unpaired
};

struct GsApp {
	int id = 0;
	std::string title;
};

struct GsLaunch {
	std::string session_url;       // rtsp:// URL for the stream (M4)
	unsigned char rikey[16];       // input encryption key sent with /launch
	int rikeyid = 0;
};

// Runs pairing with the given PIN (the user types it into Sunshine's web UI). Blocks
// until done; the step that waits for the PIN has no timeout. On success the host's
// certificate is stored in host.server_cert_pem.
bool gs_pair(GsHost &host, const std::string &pin, std::string &error);

bool gs_applist(const GsHost &host, std::vector<GsApp> &apps, std::string &error);

bool gs_launch(const GsHost &host, int app_id, int width, int height, int fps, GsLaunch &out,
               std::string &error);

// Reconnects to the app already running on the host (new input key, new session URL).
bool gs_resume(const GsHost &host, GsLaunch &out, std::string &error);

// Quits the running app on the host.
bool gs_cancel(const GsHost &host, std::string &error);
