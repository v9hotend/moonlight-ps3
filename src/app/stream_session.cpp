#include "stream_session.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern "C" {
#include <Limelight.h>
}

#include "vdec_decoder.h"
#include "gamepad_bridge.h"
#include "audio_out.h"
#include <opus_multistream.h>
#include <codec/vdec.h>

void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));  // main.cpp

// moonlight-common-c has plain C callbacks; there is only ever one session.
static StreamSession *s_session;

extern "C" {
static void lc_log(const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	size_t n = strlen(buf);
	while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
		buf[--n] = 0;
	log_line("lc: %s", buf);
}
static void cl_stage_starting(int stage) { s_session->on_stage(stage, false); }
static void cl_stage_complete(int stage) { s_session->on_stage(stage, true); }
static void cl_stage_failed(int stage, int err) { s_session->on_stage_failed(stage, err); }
static void cl_started(void) { s_session->on_started(); }
static void cl_terminated(int err) { s_session->on_terminated(err); }
static void cl_status(int status)
{
	log_line("stream: connection %s", status == CONN_STATUS_POOR ? "POOR" : "okay");
}
static int dr_setup(int fmt, int w, int h, int fps, void *ctx, int flags)
{
	log_line("stream: video setup format 0x%x %dx%d@%d", fmt, w, h, fps);
	return fmt & VIDEO_FORMAT_MASK_H264 ? 0 : -1;
}
static int dr_submit(PDECODE_UNIT du) { return s_session->on_decode_unit(du); }
static int ar_init(int config, const POPUS_MULTISTREAM_CONFIGURATION oc, void *ctx, int flags)
{
	return s_session->on_audio_init(config, oc);
}
static void ar_cleanup(void) { s_session->on_audio_cleanup(); }
static void ar_sample(char *data, int len) { s_session->on_audio_sample(data, len); }
static void cl_rumble(unsigned short controller, unsigned short low, unsigned short high)
{
	if (s_session->pads())
		s_session->pads()->set_rumble(controller, low, high);
}
}

bool StreamSession::start(const StreamParams &p, VdecDecoder *dec, GamepadBridge *pads)
{
	if (mThreadRunning)
		return false;
	mParams = p;
	mDec = dec;
	mPads = pads;
	// RPCS3's emulated decoder rejects a lone delimiter AU: the emulator's config folder
	// carries a "no_release" file to turn the release trick off there.
	FILE *nr = fopen("/dev_hdd0/moonlight/no_release", "r");
	if (nr)
		fclose(nr);
	mDec->setReleaseEveryFrame(nr == NULL);
	log_line("stream: release-every-frame %s", nr ? "off (no_release)" : "on");
	mFrames = mDropped = 0;
	mStopping = false;
	mState = CONNECTING;
	mMessage = "connecting";
	s_session = this;
	LiSetLoggingCallback(lc_log);
	mThreadRunning = pthread_create(&mThread, NULL, thread_main, this) == 0;
	if (!mThreadRunning) {
		mState = ENDED;
		mMessage = "cannot start the stream thread";
	}
	return mThreadRunning;
}

void *StreamSession::thread_main(void *arg)
{
	StreamSession *self = (StreamSession *)arg;
	const StreamParams &p = self->mParams;

	SERVER_INFORMATION si;
	LiInitializeServerInformation(&si);
	si.address = p.address.c_str();
	si.serverInfoAppVersion = p.app_version.c_str();
	si.serverInfoGfeVersion = p.gfe_version.empty() ? NULL : p.gfe_version.c_str();
	si.rtspSessionUrl = p.launch.session_url.empty() ? NULL : p.launch.session_url.c_str();
	si.serverCodecModeSupport = p.codec_mode_support;

	STREAM_CONFIGURATION sc;
	LiInitializeStreamConfiguration(&sc);
	sc.width = p.width;
	sc.height = p.height;
	sc.fps = p.fps;
	sc.bitrate = p.bitrate_kbps;
	sc.packetSize = 1024;
	sc.streamingRemotely = STREAM_CFG_AUTO;
	sc.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
	sc.supportedVideoFormats = VIDEO_FORMAT_H264;
	sc.clientRefreshRateX100 = p.fps * 100;
	sc.colorSpace = COLORSPACE_REC_709;  // matches the BT.709 shader
	sc.colorRange = COLOR_RANGE_LIMITED;
	sc.encryptionFlags = ENCFLG_NONE;     // spare the PPU: no AES on the video stream (LAN)
	memcpy(sc.remoteInputAesKey, p.launch.rikey, 16);
	memset(sc.remoteInputAesIv, 0, 16);
	uint32_t keyid = (uint32_t)p.launch.rikeyid;  // big-endian on the PS3, as the host expects
	memcpy(sc.remoteInputAesIv, &keyid, sizeof keyid);

	CONNECTION_LISTENER_CALLBACKS cl;
	LiInitializeConnectionCallbacks(&cl);
	cl.stageStarting = cl_stage_starting;
	cl.stageComplete = cl_stage_complete;
	cl.stageFailed = cl_stage_failed;
	cl.connectionStarted = cl_started;
	cl.connectionTerminated = cl_terminated;
	cl.connectionStatusUpdate = cl_status;
	cl.rumble = cl_rumble;

	DECODER_RENDERER_CALLBACKS dr;
	LiInitializeVideoCallbacks(&dr);
	dr.setup = dr_setup;
	dr.submitDecodeUnit = dr_submit;
	dr.capabilities = 0;  // frames arrive on the library's decoder thread; it may block briefly

	AUDIO_RENDERER_CALLBACKS ar;
	LiInitializeAudioCallbacks(&ar);
	ar.init = ar_init;
	ar.cleanup = ar_cleanup;
	ar.decodeAndPlaySample = ar_sample;
	// Opus runs on the PPU: never ask for the heavier "high quality" audio preset.
	ar.capabilities = CAPABILITY_SLOW_OPUS_DECODER | CAPABILITY_SUPPORTS_ARBITRARY_AUDIO_DURATION;

	log_line("stream: starting %dx%d@%d %d kbps, session %s", p.width, p.height, p.fps,
	         p.bitrate_kbps, si.rtspSessionUrl ? si.rtspSessionUrl : "(none)");
	int r = LiStartConnection(&si, &sc, &cl, &dr, &ar, NULL, 0, NULL, 0);
	if (r != 0) {
		log_line("stream: LiStartConnection failed: %d", r);
		if (self->mState != ENDED)
			self->mMessage = "connection failed (" + std::to_string(r) + ")";
		self->mState = ENDED;
	}
	return NULL;
}

void StreamSession::stop()
{
	if (!mThreadRunning)
		return;
	mStopping = true;
	if (mState == CONNECTING)
		LiInterruptConnection();  // abort a connection that is still being set up
	pthread_join(mThread, NULL);  // LiStartConnection returns once connected or failed
	LiStopConnection();
	mThreadRunning = false;
	mState = ENDED;
	mDec->setReleaseEveryFrame(false);
	if (mMessage == "streaming")
		mMessage = "stopped";
	log_line("stream: stopped after %u frames (%u dropped)", mFrames, mDropped);
}

void StreamSession::on_stage(int stage, bool done)
{
	log_line("stream: %s %s", LiGetStageName(stage), done ? "done" : "...");
	if (!done)
		mMessage = std::string(LiGetStageName(stage)) + " ...";
}

void StreamSession::on_stage_failed(int stage, int err)
{
	log_line("stream: %s FAILED (%d)", LiGetStageName(stage), err);
	mMessage = std::string(LiGetStageName(stage)) + " failed (" + std::to_string(err) + ")";
	mState = ENDED;
}

void StreamSession::on_started()
{
	log_line("stream: connection started");
	mMessage = "streaming";
	mState = STREAMING;
}

void StreamSession::on_terminated(int err)
{
	log_line("stream: terminated (%d)", err);
	mMessage = err == ML_ERROR_GRACEFUL_TERMINATION ? "the host ended the stream"
	                                                : "stream lost (" + std::to_string(err) + ")";
	mState = ENDED;
}

int StreamSession::on_audio_init(int config, const void *p)
{
	const OPUS_MULTISTREAM_CONFIGURATION *oc = (const OPUS_MULTISTREAM_CONFIGURATION *)p;
	int err = 0;
	mOpus = opus_multistream_decoder_create(oc->sampleRate, oc->channelCount, oc->streams,
	                                        oc->coupledStreams, oc->mapping, &err);
	if (!mOpus) {
		log_line("audio: Opus decoder failed (%d)", err);
		return -1;
	}
	mOpusChannels = oc->channelCount;
	mOpusFrame = oc->samplesPerFrame;
	mPcm = (float *)malloc(sizeof(float) * 5760 * mOpusChannels);  // max Opus frame: 120 ms
	log_line("audio: Opus %d Hz, %d channels, %d samples/frame", oc->sampleRate, oc->channelCount,
	         oc->samplesPerFrame);
	if (!mAudio)
		mAudio = new AudioOut();
	if (!mAudio->start())
		log_line("audio: no output (continuing without sound)");
	return 0;
}

void StreamSession::on_audio_sample(char *data, int len)
{
	if (!mOpus || !mPcm)
		return;
	// data == NULL means a lost packet: Opus conceals it.
	int frames = opus_multistream_decode_float(mOpus, (const unsigned char *)data, data ? len : 0,
	                                           mPcm, 5760, 0);
	if (frames <= 0)
		return;
	mAudioPackets++;
	if (mOpusChannels == 2) {
		mAudio->write(mPcm, frames);
	} else {
		// Fold anything else down to the first two channels.
		for (int i = 0; i < frames; i++) {
			mPcm[i * 2] = mPcm[i * mOpusChannels];
			mPcm[i * 2 + 1] = mPcm[i * mOpusChannels + 1];
		}
		mAudio->write(mPcm, frames);
	}
}

void StreamSession::on_audio_cleanup()
{
	if (mAudio)
		mAudio->stop();
	if (mOpus)
		opus_multistream_decoder_destroy(mOpus);
	mOpus = NULL;
	free(mPcm);
	mPcm = NULL;
}

int StreamSession::on_decode_unit(void *p)
{
	PDECODE_UNIT du = (PDECODE_UNIT)p;
	if (mStopping)
		return DR_OK;

	if (du->fullLength > mAuCap) {
		free(mAu);
		mAuCap = du->fullLength + 64 * 1024;
		mAu = (unsigned char *)malloc(mAuCap);
	}
	int off = 0;
	for (PLENTRY e = du->bufferList; e; e = e->next) {
		memcpy(mAu + off, e->data, e->length);
		off += e->length;
	}

	// The decoder queue holds a few frames; wait briefly if it is full, else drop and
	// ask the host for a new keyframe.
	for (int tries = 0; tries < 40; tries++) {
		s32 r = mDec->submit(mAu, off);
		if (r == 0) {
			mFrames++;
			if (du->frameType == FRAME_TYPE_IDR)
				log_line("stream: IDR frame %d (%d bytes)", du->frameNumber, off);
			return DR_OK;
		}
		if (r != (s32)VDEC_ERROR_BUSY)
			break;
		usleep(1000);
	}
	mDropped++;
	return DR_NEED_IDR;
}
