// Hardware H.264 decoder (Cell libvdec).
//
// Follows the pattern JellyFin-PS3 runs on real hardware: the decoder callback
// only counts events, and the main thread pulls each picture with
// vdecGetPicItem/vdecGetPicture as planar YUV420 into main RAM.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <ppu-types.h>

struct VdecStats {
	u32 submitted;
	u32 decoded;          // pictures pulled with pull()
	u32 errors;
	u32 last_error;
	s32 in_flight_max;    // most AUs submitted but not yet pulled
	u32 first_out_after;  // AUs submitted before the first picture came out
	u64 lat_last_us;      // submit -> decoder PICOUT callback
	u64 lat_min_us;
	u64 lat_max_us;
	u64 lat_sum_us;       // average = lat_sum_us / lat_count
	u32 lat_count;
	u16 pic_width;
	u16 pic_height;
	u8 num_spus;
	u32 mem_size;
	u32 busy;             // vdecDecodeAu returned BUSY / AU queue full
};

class VdecDecoder {
public:
	// Returns 0 on success, or an error code (vdec/sysmodule) on failure.
	s32 open();
	void close();

	// Queues one access unit (copied, so the caller's buffer can be reused). Any SPS
	// in it is rewritten to allow immediate output (see h264_sps.h).
	// Returns 0, or VDEC_ERROR_BUSY when the queue is full.
	s32 submit(const uint8_t *data, size_t size);

	// Pictures the decoder has finished and not yet pulled.
	s32 ready() const { return mPicOut - (s32)mStats.decoded; }

	// Copies the next decoded picture into yuv (planar Y, U, V; width*height*3/2
	// bytes, at most maxBytes). Returns 1 for a picture, 0 if one was consumed but
	// dropped (error), -1 if the decoder had no picture to give (stop pulling).
	int pull(u8 *yuv, u32 maxBytes, u16 *width, u16 *height);

	// Streaming: after each frame, also queue a lone access unit delimiter. The Cell
	// decoder only emits a picture once another AU follows it; the delimiter releases it
	// at once instead of one frame later (or much later on a still desktop). Each
	// delimiter yields an empty picture that pull() discards.
	void setReleaseEveryFrame(bool on) { mReleaseEveryFrame = on; }

	// Raw counters, for the log.
	s32 picOut() const { return mPicOut; }
	s32 auDone() const { return mAuDone; }
	s32 auSent() const { return mAuSent; }
	u32 picItemFails() const { return mPicItemFails; }
	u32 spsRewrites() const { return mSpsRewrites; }
	u32 delimiterPictures() const { return mDelimiterPictures; }

	const VdecStats &stats() const { return mStats; }
	void resetLatencyStats();

	// Called from the decoder thread: only counts and timestamps.
	u32 onCallback(u32 msgtype, u32 msgdata);

private:
	enum { TS_RING = 64, MAX_AU_IN_FLIGHT = 4, AU_BUF_SIZE = 1024 * 1024 };

	u32 mHandle = 0;
	bool mOpen = false;
	u8 *mMem = NULL;
	// Each AU is copied into a 128-byte-aligned buffer before the decoder sees it
	// (as JellyFin-PS3 does); a slot is reused only after its AUDONE.
	u8 *mAuBuf[MAX_AU_IN_FLIGHT] = {};

	volatile s32 mPicOut = 0;   // PICOUT callbacks
	volatile s32 mAuDone = 0;   // AUDONE callbacks
	volatile u32 mSeqDone = 0;
	s32 mAuSent = 0;
	u32 mPicItemFails = 0;
	u32 mSpsRewrites = 0;
	u32 mDelimiterPictures = 0;
	volatile bool mReleaseEveryFrame = false;
	static const u64 kDelimiterAu = 0xffffffffULL;  // userdata of the releasing delimiter

	s32 queue(const u8 *buf, u32 size, u64 userdata);

	u64 mSubmitTime[TS_RING] = {};
	volatile u64 mPicOutTime[TS_RING] = {};
	VdecStats mStats = {};
};
