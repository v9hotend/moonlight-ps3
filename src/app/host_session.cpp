#include "host_session.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

extern "C" {
#include <Limelight.h>
}

#include "serverinfo.h"

void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));  // main.cpp

void HostSession::start(const std::string &address, const std::string &config_dir,
                        const std::string &unique_id, const Settings &settings)
{
	mSettings = settings;
	mView = View();  // a new host starts from scratch
	mCmd = CMD_NONE;
	mHost = GsHost();
	mHost.address = address;
	mHost.unique_id = unique_id;
	mConfigDir = config_dir;
	mStarted = pthread_create(&mThread, NULL, thread_main, this) == 0;
	if (!mStarted)
		log_line("host: cannot start the worker thread");
}

void HostSession::stop()
{
	if (!mStarted)
		return;
	mCmd = CMD_EXIT;  // a pairing wait may still block until the host answers
	pthread_join(mThread, NULL);
	mStarted = false;
}

void HostSession::post(Cmd c, int arg)
{
	pthread_mutex_lock(&mMutex);
	bool busy = mView.busy;
	pthread_mutex_unlock(&mMutex);
	if (busy || mCmd != CMD_NONE)
		return;
	mCmdArg = arg;
	__sync_synchronize();
	mCmd = c;
}

void HostSession::request_pair() { post(CMD_PAIR); }
void HostSession::request_launch(int app_id) { post(CMD_LAUNCH, app_id); }
void HostSession::request_quit() { post(CMD_QUIT); }
void HostSession::request_refresh() { post(CMD_REFRESH); }

void HostSession::stream_taken()
{
	pthread_mutex_lock(&mMutex);
	mView.stream_ready = false;
	pthread_mutex_unlock(&mMutex);
}

HostSession::View HostSession::view()
{
	pthread_mutex_lock(&mMutex);
	View v = mView;
	pthread_mutex_unlock(&mMutex);
	return v;
}

void HostSession::set_status(const std::string &s)
{
	pthread_mutex_lock(&mMutex);
	mView.status = s;
	pthread_mutex_unlock(&mMutex);
	log_line("host: %s", s.c_str());
}

void *HostSession::thread_main(void *arg)
{
	((HostSession *)arg)->run();
	return NULL;
}

void HostSession::run()
{
	startup();
	while (mCmd != CMD_EXIT) {
		int cmd = mCmd;
		if (cmd == CMD_NONE) {
			usleep(20000);
			continue;
		}
		int arg = mCmdArg;
		pthread_mutex_lock(&mMutex);
		mView.busy = true;
		pthread_mutex_unlock(&mMutex);
		mCmd = CMD_NONE;
		std::string err;

		if (cmd == CMD_PAIR) {
			char *pin = LiGeneratePairingPin();
			std::string p = pin ? pin : "";
			if (pin)
				LiFreePairingPin(pin);
			pthread_mutex_lock(&mMutex);
			mView.phase = PAIRING;
			mView.pin = p;
			pthread_mutex_unlock(&mMutex);
			set_status("PIN " + p + ": enter it in Sunshine (web UI, PIN page)");
			if (gs_pair(mHost, p, err)) {
				write_file(mConfigDir + "/server.crt", mHost.server_cert_pem);
				set_status("paired");
				refresh();
			} else {
				pthread_mutex_lock(&mMutex);
				mView.phase = UNPAIRED;
				pthread_mutex_unlock(&mMutex);
				set_status("pairing failed: " + err);
			}
			pthread_mutex_lock(&mMutex);
			mView.pin.clear();
			pthread_mutex_unlock(&mMutex);
		} else if (cmd == CMD_LAUNCH) {
			int running = view().running_app;
			GsLaunch l;
			bool ok = false;
			if (running != 0 && running != arg) {
				// Sunshine runs one app at a time.
				set_status("another app is running: press triangle to quit it first");
			} else if (running == arg) {
				set_status("resuming app " + std::to_string(arg) + " ...");
				ok = gs_resume(mHost, l, err);
				if (!ok)
					set_status("resume failed: " + err);
			} else {
				set_status("launching app " + std::to_string(arg) + " ...");
				ok = gs_launch(mHost, arg, mSettings.width, mSettings.height, mSettings.fps, l, err);
				if (!ok)
					set_status("launch failed: " + err);
			}
			if (ok) {
				StreamParams sp;
				sp.address = mHost.address;
				sp.app_version = mAppVersion;
				sp.gfe_version = mGfeVersion;
				sp.codec_mode_support = mCodecModes;
				sp.launch = l;
				sp.width = mSettings.width;
				sp.height = mSettings.height;
				sp.fps = mSettings.fps;
				sp.bitrate_kbps = mSettings.bitrate_kbps;
				pthread_mutex_lock(&mMutex);
				mView.session_url = l.session_url;
				mView.running_app = arg;
				mView.stream = sp;
				mView.stream_ready = true;
				pthread_mutex_unlock(&mMutex);
				set_status("starting the stream (" + l.session_url + ")");
			}
		} else if (cmd == CMD_QUIT) {
			set_status("quitting the running app ...");
			if (gs_cancel(mHost, err)) {
				pthread_mutex_lock(&mMutex);
				mView.session_url.clear();
				mView.running_app = 0;
				pthread_mutex_unlock(&mMutex);
				set_status("app quit");
			} else {
				set_status("quit failed: " + err);
			}
		} else if (cmd == CMD_REFRESH) {
			refresh();
		}

		pthread_mutex_lock(&mMutex);
		mView.busy = false;
		pthread_mutex_unlock(&mMutex);
	}
}

void HostSession::startup()
{
	pthread_mutex_lock(&mMutex);
	mView.busy = true;
	pthread_mutex_unlock(&mMutex);

	std::string err;
	bool have_cert = read_file(mConfigDir + "/client.crt", mHost.identity.cert_pem);
	if (!have_cert)
		set_status("creating the client certificate (first run, a few seconds) ...");
	if (!load_or_create_identity(mConfigDir, mHost.identity, err)) {
		pthread_mutex_lock(&mMutex);
		mView.phase = OFFLINE;
		mView.busy = false;
		pthread_mutex_unlock(&mMutex);
		set_status("client certificate: " + err);
		return;
	}
	read_file(mConfigDir + "/server.crt", mHost.server_cert_pem);
	refresh();

	pthread_mutex_lock(&mMutex);
	mView.busy = false;
	pthread_mutex_unlock(&mMutex);
}

// Queries /serverinfo (HTTP for discovery; HTTPS confirms pairing) and the app list.
void HostSession::refresh()
{
	ServerInfo info = fetch_serverinfo(mHost.address, mHost.unique_id);
	if (!info.ok) {
		pthread_mutex_lock(&mMutex);
		mView.phase = OFFLINE;
		pthread_mutex_unlock(&mMutex);
		set_status("host unreachable: " + info.error);
		return;
	}
	mAppVersion = info.get("appversion");
	mGfeVersion = info.get("GfeVersion");
	mCodecModes = atoi(info.get("ServerCodecModeSupport").c_str());
	int https = atoi(info.get("HttpsPort").c_str());
	if (https > 0)
		mHost.https_port = https;
	pthread_mutex_lock(&mMutex);
	mView.host_name = info.get("hostname");
	mView.running_app = atoi(info.get("currentgame").c_str());
	pthread_mutex_unlock(&mMutex);

	std::vector<GsApp> apps;
	std::string err;
	bool paired = !mHost.server_cert_pem.empty() && gs_applist(mHost, apps, err);
	pthread_mutex_lock(&mMutex);
	mView.phase = paired ? PAIRED : UNPAIRED;
	mView.apps = apps;
	pthread_mutex_unlock(&mMutex);
	if (paired) {
		set_status(std::to_string(apps.size()) + " apps on " + info.get("hostname"));
		for (const GsApp &a : apps)
			log_line("host: app %d %s", a.id, a.title.c_str());
	} else {
		if (!mHost.server_cert_pem.empty())
			log_line("host: saved pairing no longer valid (%s)", err.c_str());
		mHost.server_cert_pem.clear();
		set_status("not paired: press X to pair");
	}
}
