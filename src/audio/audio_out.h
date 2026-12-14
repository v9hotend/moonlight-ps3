// Stereo float PCM output through the PS3 audio port: a ring buffer that the stream's
// audio thread fills (48 kHz), drained in 256-sample blocks by a playback thread.
#pragma once
#include <ppu-types.h>
#include <sys/thread.h>

class AudioOut {
public:
	bool start();      // opens the port and starts the playback thread
	void stop();

	// Appends interleaved stereo samples (count = frames). Any thread.
	void write(const float *stereo, int frames);

	unsigned underruns() const { return mUnderruns; }
	unsigned dropped_frames() const { return mDroppedFrames; }
	int buffered_frames() const;

private:
	static void thread_main(void *arg);
	void run();

	enum { RING_FRAMES = 48000 / 2,     // 0.5 s
	       TARGET_FRAMES = 48 * 40,      // keep ~40 ms queued at most
	       LEAD_BLOCKS = 2 };            // write this many 256-frame blocks ahead of playback

	u32 mPort = 0;
	bool mOpen = false;
	volatile bool mRunning = false;
	sys_ppu_thread_t mThread;
	u64 *mReadIndex = NULL;
	float *mBlocks = NULL;
	u32 mNumBlocks = 0;

	float mRing[RING_FRAMES * 2];
	volatile u32 mWrite = 0, mRead = 0;  // frame positions (wrap at RING_FRAMES)
	volatile unsigned mUnderruns = 0, mDroppedFrames = 0;
};
