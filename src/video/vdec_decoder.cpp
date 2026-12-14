#include "vdec_decoder.h"

#include <string.h>
#include <malloc.h>
#include <unistd.h>
#include <ppu-asm.h>
#include <ppu_intrinsics.h>
#include <codec/vdec.h>
#include <sysmodule/sysmodule.h>
#include <lv2/systime.h>

#include "h264_sps.h"

// PSL1GHT's vdecH264Info declares pic_order_count as s8[2]; the firmware writes
// s16[2] (Sony's CellVdecAvcInfo), so every field after pic_struct is shifted.
// Only width/height are used here, and those come first in both layouts.
struct VdecAvcInfo {
	u16 width;
	u16 height;
};

static VdecDecoder *s_instance;
static opd32 s_cb_opd32;

extern "C" {
static u32 vdec_callback(u32 handle, u32 msgtype, u32 msgdata, u32 arg)
{
	return s_instance ? s_instance->onCallback(msgtype, msgdata) : 0;
}
}

s32 VdecDecoder::open()
{
	memset(&mStats, 0, sizeof mStats);
	mStats.lat_min_us = ~0ULL;
	mPicOut = mAuDone = 0;
	mAuSent = 0;
	mPicItemFails = 0;

	sysModuleLoad(SYSMODULE_VDEC);
	s32 r = sysModuleLoad(SYSMODULE_VDEC_H264);
	if (r)
		return r;

	vdecType type;
	type.codec_type = VDEC_CODEC_TYPE_H264;
	type.profile_level = 42;  // highest level the Cell decoder supports (1080p)

	vdecAttr attr;
	memset(&attr, 0, sizeof attr);
	r = vdecQueryAttr(&type, &attr);
	if (r)
		return r;
	mStats.mem_size = attr.mem_size;

	const u32 MB = 1024 * 1024;
	u32 alloc = (attr.mem_size + MB - 1) & ~(MB - 1);
	mMem = (u8 *)memalign(MB, alloc);
	if (!mMem)
		return -2;
	for (int i = 0; i < MAX_AU_IN_FLIGHT; i++) {
		mAuBuf[i] = (u8 *)memalign(128, AU_BUF_SIZE);
		if (!mAuBuf[i])
			return -3;
	}

	vdecConfig cfg;
	cfg.mem_addr = (u32)(uintptr_t)mMem;
	cfg.mem_size = alloc;
	cfg.ppu_thread_prio = 500;
	cfg.ppu_thread_stack_size = 0x40000;
	cfg.spu_thread_prio = 250;
	cfg.num_spus = 3;
	mStats.num_spus = 3;

	// Build a real 32-bit function descriptor for the decoder to call.
	s_instance = this;
	vdecClosure cb;
	cb.fn = __build_opd32((opd64 *)(uintptr_t)(vdecCallback)vdec_callback, &s_cb_opd32);
	cb.arg = 0;

	r = vdecOpen(&type, &cfg, &cb, &mHandle);
	if (r) {
		free(mMem);
		mMem = NULL;
		s_instance = NULL;
		return r;
	}

	mOpen = true;
	return vdecStartSequence(mHandle);
}

void VdecDecoder::close()
{
	if (!mOpen)
		return;
	mSeqDone = 0;
	if (vdecEndSequence(mHandle) == 0) {
		for (int i = 0; i < 200 && !mSeqDone; i++)
			usleep(5000);
	}
	vdecClose(mHandle);
	s_instance = NULL;
	free(mMem);
	mMem = NULL;
	for (int i = 0; i < MAX_AU_IN_FLIGHT; i++) {
		free(mAuBuf[i]);
		mAuBuf[i] = NULL;
	}
	mOpen = false;
	sysModuleUnload(SYSMODULE_VDEC_H264);
	sysModuleUnload(SYSMODULE_VDEC);
}

// Hands one prepared buffer to the decoder.
s32 VdecDecoder::queue(const u8 *buf, u32 size, u64 userdata)
{
	u64 pts = 1000000ULL + userdata * 16667ULL;
	pts = (pts / 1000) * 1000;  // microseconds, rounded to ms (as Movian and JellyFin-PS3 do)

	vdecAU au;
	memset(&au, 0, sizeof au);
	au.packet_addr = (u32)(uintptr_t)buf;
	au.packet_size = size;
	au.pts.low = (u32)pts;
	au.pts.hi = (u32)(pts >> 32);
	au.dts = au.pts;
	au.userdata = userdata;
	s32 r = vdecDecodeAu(mHandle, VDEC_DECODER_MODE_NORMAL, &au);
	if (r == 0)
		mAuSent++;
	else if (r == (s32)VDEC_ERROR_BUSY)
		mStats.busy++;
	return r;
}

s32 VdecDecoder::submit(const uint8_t *data, size_t size)
{
	bool release = mReleaseEveryFrame;
	if (mAuSent - mAuDone + (release ? 2 : 1) > MAX_AU_IN_FLIGHT) {
		mStats.busy++;
		return VDEC_ERROR_BUSY;
	}
	if (size + 64 > AU_BUF_SIZE) {
		mStats.errors++;
		return VDEC_ERROR_AU;
	}

	u8 *buf = mAuBuf[mAuSent % MAX_AU_IN_FLIGHT];
	size_t len = 0;
	// Only AUs that carry an SPS need the rewrite; it comes in the first few NALs.
	bool has_sps = false;
	for (size_t i = 0; i + 4 < size && i < 256 && !has_sps; i++)
		has_sps = data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1 && (data[i + 3] & 0x1f) == 7;
	if (has_sps) {
		int n = 0;
		len = h264_rewrite_au(data, size, buf, AU_BUF_SIZE, &n);
		mSpsRewrites += n;
	}
	if (len == 0) {
		memcpy(buf, data, size);
		len = size;
	}

	u32 idx = mStats.submitted;
	mSubmitTime[idx % TS_RING] = sysGetSystemTime();
	__lwsync();
	s32 r = queue(buf, (u32)len, idx);
	if (r)
		return r;

	if (release) {
		static const u8 kAud[] = {0, 0, 0, 1, 0x09, 0xf0};
		u8 *abuf = mAuBuf[mAuSent % MAX_AU_IN_FLIGHT];
		memcpy(abuf, kAud, sizeof kAud);
		queue(abuf, sizeof kAud, kDelimiterAu);
	}

	mStats.submitted++;
	s32 in_flight = (s32)(mStats.submitted - mStats.decoded);
	if (in_flight > mStats.in_flight_max)
		mStats.in_flight_max = in_flight;
	return 0;
}

int VdecDecoder::pull(u8 *yuv, u32 maxBytes, u16 *width, u16 *height)
{
	if (ready() <= 0)
		return -1;

	u32 item = 0;
	if (vdecGetPicItem(mHandle, &item) != 0 || item == 0) {
		mPicItemFails++;
		return -1;
	}
	const vdecPicture *pi = (const vdecPicture *)(uintptr_t)item;

	// Read everything we need before vdecGetPicture consumes the picture.
	u32 idx = (u32)pi->userdata[0];
	u16 w = 0, h = 0;
	if (pi->codec_specific_addr) {
		const VdecAvcInfo *info = (const VdecAvcInfo *)(uintptr_t)pi->codec_specific_addr;
		w = info->width;
		h = info->height;
	}
	if (idx == (u32)kDelimiterAu) {
		// The empty picture produced by a releasing delimiter: drop it quietly.
		vdecPictureFormat drop;
		drop.format_type = VDEC_PICFMT_YUV420P;
		drop.color_matrix = VDEC_COLOR_MATRIX_BT709;
		drop.alpha = 0xff;
		vdecGetPicture(mHandle, &drop, NULL);
		mStats.decoded++;
		mDelimiterPictures++;
		return 0;
	}
	bool bad = pi->status != VDEC_PICTURE_NORMAL || pi->attr != 0 || w == 0 || h == 0 ||
	           (u32)w * h * 3 / 2 > maxBytes;
	u64 out_time = mPicOutTime[mStats.decoded % TS_RING];

	vdecPictureFormat fmt;
	fmt.format_type = VDEC_PICFMT_YUV420P;
	fmt.color_matrix = VDEC_COLOR_MATRIX_BT709;
	fmt.alpha = 0xff;
	s32 r = vdecGetPicture(mHandle, &fmt, bad ? NULL : yuv);
	mStats.decoded++;
	if (bad || r != 0) {
		mStats.errors++;
		if (r)
			mStats.last_error = (u32)r;
		return 0;
	}

	u64 lat = out_time - mSubmitTime[idx % TS_RING];
	if (mStats.first_out_after == 0)
		mStats.first_out_after = mStats.submitted;
	mStats.pic_width = w;
	mStats.pic_height = h;
	mStats.lat_last_us = lat;
	mStats.lat_sum_us += lat;
	mStats.lat_count++;
	if (lat < mStats.lat_min_us)
		mStats.lat_min_us = lat;
	if (lat > mStats.lat_max_us)
		mStats.lat_max_us = lat;

	*width = w;
	*height = h;
	return 1;
}

void VdecDecoder::resetLatencyStats()
{
	// Totals keep counting (they track what is queued in the decoder); only the
	// latency window restarts.
	mStats.lat_min_us = ~0ULL;
	mStats.lat_max_us = 0;
	mStats.lat_sum_us = 0;
	mStats.lat_count = 0;
	mStats.in_flight_max = 0;
	mStats.busy = 0;
}

u32 VdecDecoder::onCallback(u32 msgtype, u32 msgdata)
{
	switch (msgtype) {
	case VDEC_CALLBACK_PICOUT:
		mPicOutTime[(u32)mPicOut % TS_RING] = sysGetSystemTime();
		__lwsync();
		mPicOut = mPicOut + 1;
		break;
	case VDEC_CALLBACK_AUDONE:
		mAuDone = mAuDone + 1;
		break;
	case VDEC_CALLBACK_SEQDONE:
		mSeqDone = 1;
		break;
	case VDEC_CALLBACK_ERROR:
		mStats.errors++;
		mStats.last_error = msgdata;
		break;
	default:
		break;
	}
	return 0;
}
