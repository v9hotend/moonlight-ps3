// Talks to one GameStream host on a worker thread so the UI never blocks:
// identity setup, pairing state, pairing, app list, launch and quit.
#pragma once
extern "C" {
#include <pthread.h>  // PSL1GHT's header has no extern "C" guard
}
#include <string>
#include <vector>

#include "gamestream.h"
#include "stream_session.h"
#include "settings.h"

class HostSession {
public:
	enum Phase {
		STARTING,   // loading/creating the client certificate, querying the host
		UNPAIRED,   // reachable, not paired
		PAIRING,    // waiting for the PIN to be entered in Sunshine
		PAIRED,     // app list available
		OFFLINE,    // host unreachable or an error at startup
	};

	struct View {   // a consistent copy for drawing
		Phase phase = STARTING;
		bool busy = false;
		std::string host_name, status, pin, session_url;
		std::vector<GsApp> apps;
		int running_app = 0;  // host's currentgame
		bool stream_ready = false;  // a launch/resume succeeded: the main loop should start streaming
		StreamParams stream;
	};

	void start(const std::string &address, const std::string &config_dir, const std::string &unique_id,
	           const Settings &settings);
	void stop();

	// Requests run one at a time on the worker; ignored while busy.
	void request_pair();
	void request_launch(int app_id);
	void request_quit();
	void request_refresh();
	// The main loop calls this once it has taken view().stream.
	void stream_taken();

	View view();

private:
	enum Cmd { CMD_NONE, CMD_PAIR, CMD_LAUNCH, CMD_QUIT, CMD_REFRESH, CMD_EXIT };

	static void *thread_main(void *arg);
	void run();
	void startup();
	void refresh();
	void set_status(const std::string &s);
	void post(Cmd c, int arg = 0);

	pthread_t mThread;
	bool mStarted = false;
	pthread_mutex_t mMutex = PTHREAD_MUTEX_INITIALIZER;
	View mView;           // guarded by mMutex
	volatile int mCmd = CMD_NONE;
	volatile int mCmdArg = 0;

	GsHost mHost;         // worker thread only
	std::string mAppVersion, mGfeVersion;
	int mCodecModes = 0;
	std::string mConfigDir;
	Settings mSettings;
};
