// One GameStream video session: starts moonlight-common-c's connection on a worker
// thread and feeds the received H.264 frames into the Cell decoder. The main loop keeps
// pulling decoded pictures from the decoder and drawing them, as in the M1 test.
#pragma once
extern "C" {
#include <pthread.h>  // PSL1GHT's header has no extern "C" guard
}
#include <string>

#include "gamestream.h"

class VdecDecoder;
class GamepadBridge;
class AudioOut;
struct OpusMSDecoder;

struct StreamParams {
	std::string address, app_version, gfe_version;
	int codec_mode_support = 0;   // ServerCodecModeSupport from /serverinfo
	GsLaunch launch;              // session URL + input key from /launch or /resume
	int width = 1280, height = 720, fps = 60;
	int bitrate_kbps = 10000;
};

class StreamSession {
public:
	enum State { IDLE, CONNECTING, STREAMING, ENDED };

	// Starts connecting in the background. The decoder must already be open.
	bool start(const StreamParams &p, VdecDecoder *dec, GamepadBridge *pads);
	// Stops the stream (blocks until the library has shut down).
	void stop();

	State state() const { return (State)mState; }
	bool active() const { return mThreadRunning; }  // started and not yet stopped
	bool live() const { return mState == CONNECTING || mState == STREAMING; }
	const std::string &message() const { return mMessage; }  // last status / error
	unsigned frames() const { return mFrames; }
	unsigned dropped() const { return mDropped; }

	// --- called from moonlight-common-c threads ---
	void on_stage(int stage, bool done);
	void on_stage_failed(int stage, int err);
	void on_started();
	void on_terminated(int err);
	int on_decode_unit(void *du);
	int on_audio_init(int config, const void *opus_config);
	void on_audio_sample(char *data, int len);
	void on_audio_cleanup();

private:
	static void *thread_main(void *arg);

	StreamParams mParams;
	VdecDecoder *mDec = NULL;
	GamepadBridge *mPads = NULL;

public:
	GamepadBridge *pads() const { return mPads; }

private:
	pthread_t mThread;
	bool mThreadRunning = false;
	volatile int mState = IDLE;
	volatile bool mStopping = false;
	std::string mMessage;
	volatile unsigned mFrames = 0, mDropped = 0;
	unsigned char *mAu = NULL;  // contiguous copy of the current frame
	AudioOut *mAudio = NULL;
	OpusMSDecoder *mOpus = NULL;
	int mOpusChannels = 2, mOpusFrame = 240;
	float *mPcm = NULL;
	volatile unsigned mAudioPackets = 0;

public:
	unsigned audio_packets() const { return mAudioPackets; }

private:
	int mAuCap = 0;
};
