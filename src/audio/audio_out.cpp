#include "audio_out.h"

#include <string.h>
#include <unistd.h>
#include <ppu_intrinsics.h>
#include <audio/audio.h>
#include <sysmodule/sysmodule.h>

void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));  // main.cpp

bool AudioOut::start()
{
	if (mOpen)
		return true;
	sysModuleLoad(SYSMODULE_AUDIO);
	s32 r = audioInit();
	if (r != 0)
		log_line("audio: audioInit 0x%x (continuing)", r);

	audioPortParam params;
	memset(&params, 0, sizeof params);
	params.numChannels = AUDIO_PORT_2CH;
	params.numBlocks = AUDIO_BLOCK_8;
	params.attrib = 0;
	params.level = 1.0f;
	if ((r = audioPortOpen(&params, &mPort)) != 0) {
		log_line("audio: audioPortOpen failed 0x%x", r);
		return false;
	}
	audioPortConfig cfg;
	if ((r = audioGetPortConfig(mPort, &cfg)) != 0) {
		log_line("audio: audioGetPortConfig failed 0x%x", r);
		audioPortClose(mPort);
		return false;
	}
	mReadIndex = (u64 *)(u64)cfg.readIndex;
	mBlocks = (float *)(u64)cfg.audioDataStart;
	mNumBlocks = (u32)cfg.numBlocks;
	memset(mBlocks, 0, mNumBlocks * 2 * AUDIO_BLOCK_SAMPLES * sizeof(float));
	mWrite = mRead = 0;
	mUnderruns = mDroppedFrames = 0;

	if ((r = audioPortStart(mPort)) != 0) {
		log_line("audio: audioPortStart failed 0x%x", r);
		audioPortClose(mPort);
		return false;
	}
	mOpen = true;
	mRunning = true;
	// Above the main loop's priority (1001) so playback never starves behind drawing.
	sysThreadCreate(&mThread, thread_main, this, 900, 0x4000, THREAD_JOINABLE, (char *)"audio");
	log_line("audio: port %u open, %u blocks", mPort, mNumBlocks);
	return true;
}

void AudioOut::stop()
{
	if (!mOpen)
		return;
	mRunning = false;
	u64 ret;
	sysThreadJoin(mThread, &ret);
	audioPortStop(mPort);
	audioPortClose(mPort);
	audioQuit();
	mOpen = false;
	log_line("audio: stopped (%u underruns, %u frames dropped to keep latency)", mUnderruns,
	         mDroppedFrames);
}

int AudioOut::buffered_frames() const
{
	return (int)((mWrite + RING_FRAMES - mRead) % RING_FRAMES);
}

void AudioOut::write(const float *stereo, int frames)
{
	// Only the playback thread moves mRead; if the ring is full, drop the new audio.
	if (buffered_frames() + frames >= RING_FRAMES - 1) {
		mDroppedFrames += frames;
		return;
	}
	u32 w = mWrite;
	for (int i = 0; i < frames; i++) {
		mRing[w * 2] = stereo[i * 2];
		mRing[w * 2 + 1] = stereo[i * 2 + 1];
		w = (w + 1) % RING_FRAMES;
	}
	__lwsync();
	mWrite = w;
}

void AudioOut::thread_main(void *arg)
{
	((AudioOut *)arg)->run();
	sysThreadExit(0);
}

void AudioOut::run()
{
	u64 last = ~0ULL;
	while (mRunning) {
		u64 cur = *mReadIndex;
		if (cur == last) {
			usleep(1000);
			continue;
		}
		last = cur;
		// Fill the block LEAD_BLOCKS ahead of the one being played.
		float *dst = mBlocks + ((cur + LEAD_BLOCKS) % mNumBlocks) * 2 * AUDIO_BLOCK_SAMPLES;
		int avail = buffered_frames();
		u32 r = mRead;
		// Keep latency bounded: if well over the target is queued, skip the oldest audio.
		if (avail > TARGET_FRAMES + 48 * 20) {
			int drop = avail - TARGET_FRAMES;
			r = (r + drop) % RING_FRAMES;
			avail -= drop;
			mDroppedFrames += drop;
		}
		int n = avail < AUDIO_BLOCK_SAMPLES ? avail : AUDIO_BLOCK_SAMPLES;
		for (int i = 0; i < n; i++) {
			dst[i * 2] = mRing[r * 2];
			dst[i * 2 + 1] = mRing[r * 2 + 1];
			r = (r + 1) % RING_FRAMES;
		}
		if (n < AUDIO_BLOCK_SAMPLES) {
			memset(dst + n * 2, 0, (AUDIO_BLOCK_SAMPLES - n) * 2 * sizeof(float));
			if (mWrite != mRead || n == 0)
				mUnderruns++;
		}
		__lwsync();
		mRead = r;
	}
}
