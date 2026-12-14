// Moonlight PS3 — M0/M1 test app.
// M0: on-screen text, the console's IP address and live controller state.
// M1: if a test clip is found, decode it on the Cell hardware decoder (libvdec), show it,
//     and report the per-frame decode latency (the go/no-go number for the port).
// Exit with START+SELECT or from the XMB.

#include <stdio.h>
#include <stdarg.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <vector>
#include <string>
#include <ppu-types.h>

#include <sys/process.h>
#include <sys/stat.h>
#include <sys/thread.h>
#include <io/pad.h>
#include <rsx/rsx.h>
#include <sysutil/sysutil.h>
#include <sysmodule/sysmodule.h>
#include <net/net.h>
#include <net/netctl.h>
#include <lv2/systime.h>

#include "gfx/rsxutil.h"
#include "gfx/frame_renderer.h"
#include "video/h264_annexb.h"
#include "video/vdec_decoder.h"
#include "app/host_session.h"
#include "app/gamepad_bridge.h"
#include "app/settings.h"
#include "app/osk_input.h"

extern "C" {
#include <Limelight.h>
void arc4random_buf(void *buf, size_t n);  // ports/ps3/ps3_compat.c (hardware RNG)
}

SYS_PROCESS_PARAM(1001, 0x100000);

#ifndef NOTEXT_DEFAULT
#define NOTEXT_DEFAULT 0
#endif

// Annex-B H.264 test clips, tried in order.
static const char *kClipPaths[] = {
	"/dev_hdd0/tmp/moonlight/test.h264",
	"/dev_hdd0/moonlight/test.h264",  // RPCS3 empties /dev_hdd0/tmp on boot
	"/dev_usb000/test.h264",
	"/dev_usb001/test.h264",
};

static volatile int running = 1;

extern "C" {
static OskInput g_osk;

static void sysutil_cb(u64 status, u64 param, void *usrdata)
{
	if (status == SYSUTIL_EXIT_GAME)
		running = 0;
	g_osk.on_sysutil(status);
}

static void program_exit_cb()
{
	gcmSetWaitFlip(context);
	rsxFinish(context, 1);
}
}

static void get_ip(char *out, size_t len)
{
	union net_ctl_info info;
	if (netCtlGetInfo(NET_CTL_INFO_IP_ADDRESS, &info) == 0)
		snprintf(out, len, "%s", info.ip_address);
	else
		snprintf(out, len, "(no network)");
}

static void clear_screen()
{
	rsxSetColorMask(context, GCM_COLOR_MASK_B | GCM_COLOR_MASK_G |
	                         GCM_COLOR_MASK_R | GCM_COLOR_MASK_A);
	rsxSetColorMaskMrt(context, 0);
	rsxSetClearColor(context, 0xff101418);
	rsxSetClearDepthStencil(context, 0xffffff00);
	rsxClearSurface(context, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B |
	                         GCM_CLEAR_A | GCM_CLEAR_S | GCM_CLEAR_Z);
}

// Reads a whole file into memory. Returns NULL if it can't be opened.
static u8 *load_file(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	u8 *buf = n > 0 ? (u8 *)memalign(128, n) : NULL;
	if (buf && fread(buf, 1, n, f) != (size_t)n) {
		free(buf);
		buf = NULL;
	}
	fclose(f);
	*size = buf ? (size_t)n : 0;
	return buf;
}

// Log file, readable over FTP. Opened and closed for every write so the text
// reaches the disk even if the console freezes right after.
static const char *kLogPath = "/dev_hdd0/tmp/moonlight/log.txt";

void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));  // also used by src/app
void log_line(const char *fmt, ...)
{
	FILE *f = fopen(kLogPath, "a");
	if (!f)
		return;
	fprintf(f, "%8.3f ", (double)sysGetSystemTime() / 1e6);
	va_list ap;
	va_start(ap, fmt);
	vfprintf(f, fmt, ap);
	va_end(ap);
	fputc('\n', f);
	fclose(f);
}

// Watchdog: the main loop records which step it is in. If the frame counter stops
// moving, a separate thread logs that step and the decoder's counters, so a hang
// can be located from the log alone.
static volatile const char *g_stage = "init";
extern volatile u32 g_dbgfont_waiting, g_dbgfont_wait_value;  // rsxdebugfontrenderer.cpp
static volatile u32 g_frame = 0;
static VdecDecoder *g_dec = NULL;

static void watchdog_thread(void *arg)
{
	u32 last_frame = 0;
	u64 last_change = sysGetSystemTime();
	u64 last_report = 0;
	while (running) {
		usleep(250000);
		u64 now = sysGetSystemTime();
		u32 f = g_frame;
		if (f != last_frame) {
			if (last_report)
				log_line("watchdog: main loop moving again at frame %u", f);
			last_frame = f;
			last_change = now;
			last_report = 0;
			continue;
		}
		if (now - last_change > 1500000 && now - last_report > 2000000) {
			if (g_dec)
				log_line("watchdog: main loop stuck at frame %u in '%s' for %lu ms; "
				         "decoder picout=%d audone=%d sent=%d ready=%d",
				         f, (const char *)g_stage, (now - last_change) / 1000,
				         g_dec->picOut(), g_dec->auDone(), g_dec->auSent(), g_dec->ready());
			else
				log_line("watchdog: main loop stuck at frame %u in '%s'", f, (const char *)g_stage);
			gcmControlRegister *ctrl = gcmGetControlRegister();
			log_line("watchdog: cmdbuf begin=%p current=%p end=%p (used %ld of %ld bytes); "
			         "rsx put=0x%x get=0x%x ref=0x%x; dbgfont waiting=%u for label %u (label254=%u)",
			         context->begin, context->current, context->end,
			         (long)((char *)context->current - (char *)context->begin),
			         (long)((char *)context->end - (char *)context->begin),
			         ctrl->put, ctrl->get, ctrl->ref, g_dbgfont_waiting, g_dbgfont_wait_value,
			         *(vu32 *)gcmGetLabelAddress(254));
			last_report = now;
		}
	}
	sysThreadExit(0);
}

// Logs (once per step name) if the command pointer ran past the segment end.
static void check_cmdbuf(const char *step)
{
	static const char *reported[16];
	static int nreported;
	if (context->current <= context->end)
		return;
	for (int i = 0; i < nreported; i++)
		if (reported[i] == step)
			return;
	if (nreported < 16)
		reported[nreported++] = step;
	log_line("CMDBUF OVERRUN after '%s': current=%p end=%p (%ld bytes past)", step,
	         context->current, context->end,
	         (long)((char *)context->current - (char *)context->end));
}

// ---- M2: talk to the GameStream host (Sunshine) ----
static const char *kConfigDir = "/dev_hdd0/moonlight";

// Reads the first line of a small text file into out (trimmed). Returns false if absent.
static bool read_line_file(const char *path, std::string &out)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return false;
	char buf[128] = {0};
	bool ok = fgets(buf, sizeof buf, f) != NULL;
	fclose(f);
	out = buf;
	while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' '))
		out.pop_back();
	return ok && !out.empty();
}

// A stable 16-hex-digit client id, created on first run.
static std::string load_unique_id()
{
	std::string path = std::string(kConfigDir) + "/uniqueid.txt", id;
	if (read_line_file(path.c_str(), id) && id.size() == 16)
		return id;
	unsigned char rnd[8];
	arc4random_buf(rnd, sizeof rnd);
	char hex[17];
	for (int i = 0; i < 8; i++)
		snprintf(hex + 2 * i, 3, "%02X", rnd[i]);
	id = hex;
	FILE *f = fopen(path.c_str(), "w");
	if (f) {
		fprintf(f, "%s\n", id.c_str());
		fclose(f);
	}
	return id;
}

static HostSession g_host;

static void draw_pad_state(int pad, const padData &d, int y)
{
	DebugFont::setColor(0.5f, 0.9f, 1.0f, 1.0f);
	DebugFont::setPosition(60, y);
	DebugFont::printf("Pad %d  LS %3u,%3u  RS %3u,%3u  L2 %3u R2 %3u",
	                  pad, d.ANA_L_H, d.ANA_L_V, d.ANA_R_H, d.ANA_R_V, d.PRE_L2, d.PRE_R2);
	DebugFont::setPosition(60, y + 16);
	DebugFont::printf("       %s%s%s%s %s%s%s%s %s%s%s%s %s%s%s%s",
	                  d.BTN_CROSS ? "X " : "  ", d.BTN_CIRCLE ? "O " : "  ",
	                  d.BTN_SQUARE ? "[] " : "   ", d.BTN_TRIANGLE ? "/\\ " : "   ",
	                  d.BTN_UP ? "U" : "-", d.BTN_DOWN ? "D" : "-",
	                  d.BTN_LEFT ? "L" : "-", d.BTN_RIGHT ? "R" : "-",
	                  d.BTN_L1 ? "L1 " : "   ", d.BTN_R1 ? "R1 " : "   ",
	                  d.BTN_L3 ? "L3 " : "   ", d.BTN_R3 ? "R3 " : "   ",
	                  d.BTN_START ? "ST " : "   ", d.BTN_SELECT ? "SE " : "   ",
	                  d.BTN_L2 ? "L2 " : "   ", d.BTN_R2 ? "R2" : "  ");
}

int main(int argc, const char *argv[])
{
	void *host_addr = memalign(HOST_ADDR_ALIGNMENT, HOSTBUFFER_SIZE);
	init_screen(host_addr, HOSTBUFFER_SIZE);

	sysModuleLoad(SYSMODULE_NET);
	sysModuleLoad(SYSMODULE_NETCTL);
	netInitialize();
	netCtlInit();

	ioPadInit(7);
	DebugFont::init();
	DebugFont::setScreenRes(display_width, display_height);

	atexit(program_exit_cb);
	sysUtilRegisterCallback(0, sysutil_cb, NULL);

	// Largest picture: 1920x1088 (1080p is coded as 1088 lines, then cropped).
	const u32 kMaxW = 1920, kMaxH = 1088;
	const u32 kYuvBytes = kMaxW * kMaxH * 3 / 2;
	FrameRenderer frame_renderer;
	frame_renderer.init(context, kMaxW, kMaxH);
	u8 *yuv = (u8 *)memalign(128, kYuvBytes);
	u16 pic_w = 0, pic_h = 0;
	u64 upload_us = 0;

	// ---- M1: find and load a test clip ----
	const char *clip_path = NULL;
	size_t clip_size = 0;
	u8 *clip = NULL;
	for (size_t i = 0; i < sizeof kClipPaths / sizeof kClipPaths[0] && !clip; i++) {
		clip = load_file(kClipPaths[i], &clip_size);
		if (clip)
			clip_path = kClipPaths[i];
	}

	std::vector<H264AccessUnit> aus;
	VdecDecoder dec;
	if (clip)
		h264_split_access_units(clip, clip_size, aus);
	// The decoder serves both the test clip and the stream.
	s32 dec_err = dec.open();
	bool decoding = dec_err == 0;
	bool clip_demo = decoding && !aus.empty();  // play the test clip while not streaming
	StreamSession stream;
	bool exit_combo_prev = false, stats_combo_prev = false;
	GamepadBridge gamepads;
	bool stream_was_live = false;

	mkdir("/dev_hdd0/tmp/moonlight", 0777);
	remove(kLogPath);
	log_line("start: display %ux%u", display_width, display_height);
	log_line("clip: %s, %u bytes, %u AUs", clip_path ? clip_path : "(none)",
	         (u32)clip_size, (u32)aus.size());
	log_line("decoder open: 0x%08x, %u KB decoder RAM", (u32)dec_err, dec.stats().mem_size / 1024);

	// Standard-definition screens (CRT): draw a short summary at double size.
	const bool sd = true;  // always: the console may feed a CRT even at 1080 lines
	u32 last_errors = 0, last_fails = 0;
	if (decoding)
		g_dec = &dec;
	// Start the host query in the background.
	mkdir(kConfigDir, 0777);
	Settings settings;
	settings.load(kConfigDir);
	std::string legacy_host;  // older builds kept the address in host.txt
	if (settings.host.empty() &&
	    read_line_file((std::string(kConfigDir) + "/host.txt").c_str(), legacy_host))
		settings.save_host(kConfigDir, legacy_host);
	const std::string unique_id = load_unique_id();
	bool have_host = !settings.host.empty();
	log_line("host: %s", have_host ? settings.host.c_str() : "(not set)");
	if (have_host)
		g_host.start(settings.host, kConfigDir, unique_id, settings);
	else
		g_osk.open("Address of the PC running Sunshine", "");
	std::string pending_host;  // typed in the keyboard, applied once the host worker is idle
	int app_cursor = 0;
	// Debug/testing: if this file exists, stream the named app (default Desktop) once paired.
	std::string autostream;
	bool autostream_on = read_line_file((std::string(kConfigDir) + "/autostream").c_str(), autostream);
	if (!autostream_on) {
		FILE *f = fopen((std::string(kConfigDir) + "/autostream").c_str(), "r");
		autostream_on = f != NULL;
		if (f)
			fclose(f);
	}
	if (autostream_on && autostream.empty())
		autostream = "Desktop";
	if (autostream_on)
		log_line("autostream: will stream '%s' once paired", autostream.c_str());

	sys_ppu_thread_t wd_thread;
	sysThreadCreate(&wd_thread, watchdog_thread, NULL, 900, 0x10000, THREAD_JOINABLE,
	                (char *)"watchdog");
	bool logged_first = false;

	size_t next_au = 0;
	bool lockstep = false;     // O toggles: submit only after the previous frame came out
	u64 lockstep_wait_since = 0;
	u32 lockstep_stalls = 0;   // times the decoder held a frame back for > 100 ms
	bool show_stats = getenv("NOTEXT") == NULL && NOTEXT_DEFAULT == 0;


	char ip[32];
	u32 frame = 0;
	padData prev_pad;
	memset(&prev_pad, 0, sizeof prev_pad);

	setRenderTarget(curr_fb);

	while (running) {
		g_frame = frame;
		check_cmdbuf((const char *)g_stage);
		g_stage = "sysutil";
		sysUtilCheckCallback();
		if ((frame % 60) == 0)
			get_ip(ip, sizeof ip);

		// ---- input (first connected pad drives the controls) ----
		check_cmdbuf((const char *)g_stage);
		g_stage = "pad";
		padInfo pinfo;
		ioPadGetInfo(&pinfo);
		padData pads[7];
		int first_pad = -1;
		for (int i = 0; i < 7; i++) {
			memset(&pads[i], 0, sizeof pads[i]);
			if (!pinfo.status[i])
				continue;
			ioPadGetData(i, &pads[i]);
			if (first_pad < 0)
				first_pad = i;
		}
		// Exit combos. In the menu, START+SELECT exits. While streaming the game gets every
		// button, so ending the stream takes L1+R1+START+SELECT, and L1+R1+SELECT toggles
		// the stats overlay.
		bool exit_combo = false, stats_combo = false;
		for (int i = 0; i < 7; i++) {
			if (!pinfo.status[i])
				continue;
			const padData &q = (i == first_pad && pads[i].len == 0) ? prev_pad : pads[i];
			bool l1r1 = q.BTN_L1 && q.BTN_R1;
			if (stream.active()) {
				exit_combo |= l1r1 && q.BTN_START && q.BTN_SELECT;
				stats_combo |= l1r1 && q.BTN_SELECT && !q.BTN_START;
			} else {
				exit_combo |= q.BTN_START && q.BTN_SELECT;
			}
		}
		bool stop_stream = false;
		if (exit_combo && !exit_combo_prev) {
			if (stream.active())
				stop_stream = true;
			else
				running = 0;
		}
		if (stats_combo && !stats_combo_prev)
			show_stats = !show_stats;
		exit_combo_prev = exit_combo;
		stats_combo_prev = stats_combo;
		if (stream.active())
			gamepads.update(pinfo, pads);
		if (first_pad >= 0 && stream.active()) {
			if (pads[first_pad].len > 0)
				prev_pad = pads[first_pad];
		} else if (first_pad >= 0) {
			const padData &d = pads[first_pad];
			// ioPadGetData returns len == 0 when nothing changed; keep the last state.
			if (d.len > 0) {
				// Host controls: X pair/launch, triangle quit app, d-pad pick, square refresh.
				HostSession::View hv = g_host.view();
				int napps = (int)hv.apps.size();
				bool osk_open = g_osk.active();
				if (d.BTN_DOWN && !prev_pad.BTN_DOWN && napps)
					app_cursor = (app_cursor + 1) % napps;
				if (d.BTN_UP && !prev_pad.BTN_UP && napps)
					app_cursor = (app_cursor + napps - 1) % napps;
				bool want_osk = (d.BTN_L1 && !prev_pad.BTN_L1) ||
				                (!have_host && d.BTN_CROSS && !prev_pad.BTN_CROSS);
				if (want_osk && !osk_open && hv.phase != HostSession::PAIRING)
					g_osk.open("Address of the PC running Sunshine", settings.host);
				else if (osk_open || !have_host)
					;  // the keyboard has the pad, or there is no host to talk to yet
				else if (d.BTN_CROSS && !prev_pad.BTN_CROSS) {
					if (hv.phase == HostSession::UNPAIRED)
						g_host.request_pair();
					else if (hv.phase == HostSession::PAIRED && napps)
						g_host.request_launch(hv.apps[app_cursor % napps].id);
				}
				if (have_host && !osk_open && d.BTN_TRIANGLE && !prev_pad.BTN_TRIANGLE &&
				    hv.phase == HostSession::PAIRED)
					g_host.request_quit();
				if (have_host && !osk_open && d.BTN_SQUARE && !prev_pad.BTN_SQUARE)
					g_host.request_refresh();
				// Decoder test: O toggles lockstep; SELECT hides the text.
				if (decoding && d.BTN_CIRCLE && !prev_pad.BTN_CIRCLE) {
					lockstep = !lockstep;
					dec.resetLatencyStats();
					lockstep_stalls = 0;
				}
				if (d.BTN_SELECT && !prev_pad.BTN_SELECT && !d.BTN_START)
					show_stats = !show_stats;
				prev_pad = d;
			}
		}

		// ---- feed the decoder: one access unit per displayed frame ----
		check_cmdbuf((const char *)g_stage);
		g_stage = "submit";
		if (clip_demo && !stream.active()) {
			const VdecStats &s = dec.stats();
			bool can_submit = true;
			if (lockstep && s.decoded < s.submitted) {
				u64 now = sysGetSystemTime();
				if (lockstep_wait_since == 0)
					lockstep_wait_since = now;
				if (now - lockstep_wait_since < 100000)
					can_submit = false;  // wait for the frame to come out
				else
					lockstep_stalls++;   // decoder is holding it: feed it more
			}
			if (can_submit) {
				const H264AccessUnit &au = aus[next_au];
				if (dec.submit(au.data, au.size) == 0) {
					next_au = (next_au + 1) % aus.size();
					lockstep_wait_since = 0;
				}
			}
		}

		// ---- pull finished pictures; show the newest ----
		check_cmdbuf((const char *)g_stage);
		g_stage = "pull";
		if (decoding) {
			bool got = false;
			for (int n = 0; n < 8 && dec.ready() > 0; n++) {
				int r = dec.pull(yuv, kYuvBytes, &pic_w, &pic_h);
				if (r < 0)
					break;  // decoder had nothing to give: try again next frame
				if (r > 0)
					got = true;
			}
			if (got) {
				check_cmdbuf((const char *)g_stage);
				g_stage = "upload";
				u64 t0 = sysGetSystemTime();
				frame_renderer.upload(yuv, pic_w, pic_h);
				upload_us = sysGetSystemTime() - t0;
			}
		}

		// ---- host address typed in the on-screen keyboard ----
		{
			std::string typed;
			if (g_osk.take(typed) && !typed.empty())
				pending_host = typed;
			if (!pending_host.empty() && !stream.active() && (!have_host || !g_host.view().busy)) {
				g_stage = "set host";
				settings.save_host(kConfigDir, pending_host);
				if (have_host)
					g_host.stop();
				g_host.start(settings.host, kConfigDir, unique_id, settings);
				have_host = true;
				app_cursor = 0;
				pending_host.clear();
			}
		}

		// ---- stream lifecycle ----
		check_cmdbuf((const char *)g_stage);
		g_stage = "stream";
		{
			HostSession::View hv = g_host.view();
			if (autostream_on && hv.phase == HostSession::PAIRED && !hv.busy && !stream.active()) {
				for (const GsApp &app : hv.apps)
					if (app.title == autostream) {
						log_line("autostream: requesting %s (%d)", app.title.c_str(), app.id);
						g_host.request_launch(app.id);
						autostream_on = false;
					}
			}
			if (hv.stream_ready && decoding && !stream.active()) {
				g_host.stream_taken();
				lockstep = false;
				stream.start(hv.stream, &dec, &gamepads);
				show_stats = false;  // the game gets the whole screen
			}
			bool live = stream.state() == StreamSession::STREAMING;
			if (live && !stream_was_live)
				gamepads.begin();
			stream_was_live = live;
			if (stream.active() && (stop_stream || stream.state() == StreamSession::ENDED)) {
				g_stage = "stream stop";
				gamepads.end();
				stream_was_live = false;
				stream.stop();
				show_stats = true;
				g_host.request_refresh();
			}
		}

		// ---- log: events as they happen, counters once a second ----
		check_cmdbuf((const char *)g_stage);
		g_stage = "log";
		if (decoding) {
			const VdecStats &s = dec.stats();
			if (!logged_first && s.decoded > 0) {
				log_line("first picture: %ux%u after %u AUs, latency %lu us",
				         s.pic_width, s.pic_height, s.first_out_after, s.lat_last_us);
				logged_first = true;
			}
			if (s.errors != last_errors) {
				log_line("decoder errors now %u (last 0x%08x)", s.errors, s.last_error);
				last_errors = s.errors;
			}
			if (dec.picItemFails() != last_fails) {
				log_line("vdecGetPicItem failed (%u times)", dec.picItemFails());
				last_fails = dec.picItemFails();
			}
			if ((frame % 60) == 0) {
				u64 avg = s.lat_count ? s.lat_sum_us / s.lat_count : 0;
				log_line("f=%u %s sub=%u dec=%u picout=%d audone=%d sent=%d ready=%d "
				         "lat avg=%lu max=%lu last=%lu inflight_max=%d busy=%u "
				         "upload=%lu stalls=%u err=%u",
				         frame, lockstep ? "lock" : "60fps", s.submitted, s.decoded,
				         dec.picOut(), dec.auDone(), dec.auSent(), dec.ready(),
				         avg, s.lat_max_us, s.lat_last_us, s.in_flight_max, s.busy,
				         upload_us, lockstep_stalls, s.errors);
			}
		} else if (frame == 0) {
			log_line("not decoding");
		}

		// ---- draw ----
		check_cmdbuf((const char *)g_stage);
		g_stage = "clear";
		clear_screen();

		check_cmdbuf((const char *)g_stage);
		g_stage = "draw video";
		if (frame_renderer.hasFrame())
			frame_renderer.draw(display_width, display_height, pic_h == 1088 ? 1080 : pic_h);

		check_cmdbuf((const char *)g_stage);
		g_stage = "draw text";
		if (show_stats && sd) {
			// Double-size text: halve the font's virtual screen.
			// About 240 virtual lines: 2x at 480, 3x at 720, 4.5x at 1080.
			const u32 vh = 240, vw = display_width * vh / display_height;
			DebugFont::setScreenRes(vw, vh);
			DebugFont::setColor(1.0f, 1.0f, 1.0f, 1.0f);
			DebugFont::setPosition(20, 14);
			DebugFont::printf("MOONLIGHT PS3");
			const bool show_decoder = clip_demo || stream.state() != StreamSession::IDLE;
			if (decoding && show_decoder) {
				const VdecStats &s = dec.stats();
				u64 avg = s.lat_count ? s.lat_sum_us / s.lat_count : 0;
				DebugFont::setColor(0.6f, 1.0f, 0.6f, 1.0f);
				DebugFont::setPosition(20, 28);
				DebugFont::printf("%s DEC %u", lockstep ? "LOCK" : "60FPS", s.decoded);
				DebugFont::setPosition(20, 40);
				DebugFont::printf("LAT %llu MAX %llu", avg / 100, s.lat_max_us / 100);
				DebugFont::setPosition(20, 52);
				DebugFont::printf("INF %d ST %u ER %u", s.in_flight_max, lockstep_stalls, s.errors);
			} else if (!decoding) {
				DebugFont::setColor(1.0f, 0.4f, 0.4f, 1.0f);
				DebugFont::setPosition(20, 28);
				DebugFont::printf("VIDEO DECODER FAILED %08x", (u32)dec_err);
			}
			{
				HostSession::View hv = g_host.view();
				static const char *kPhase[] = {"...", "UNPAIRED", "PAIRING", "PAIRED", "OFFLINE"};
				if (stream.state() != StreamSession::IDLE) {
					DebugFont::setPosition(20, 160);
					DebugFont::setColor(stream.live() ? 0.5f : 1.0f, stream.live() ? 1.0f : 0.6f, 0.5f, 1.0f);
					DebugFont::printf("STREAM %.30s", stream.message().c_str());
					DebugFont::setPosition(20, 172);
					DebugFont::printf("FRAMES %u DROP %u", stream.frames(), stream.dropped());
				}
				DebugFont::setPosition(20, 70);
				DebugFont::setColor(0.5f, 0.9f, 1.0f, 1.0f);
				if (!have_host) {
					DebugFont::printf("NO HOST SET");
					DebugFont::setColor(0.8f, 0.8f, 0.8f, 1.0f);
					DebugFont::setPosition(20, 84);
					DebugFont::printf("X: ENTER THE PC'S ADDRESS");
				} else {
					DebugFont::printf("HOST %.20s %s%s",
					                  hv.host_name.empty() ? settings.host.c_str() : hv.host_name.c_str(),
					                  kPhase[hv.phase], hv.busy ? " *" : "");
				}
				if (!have_host) {
				} else if (hv.phase == HostSession::OFFLINE || hv.phase == HostSession::STARTING) {
					DebugFont::setColor(0.8f, 0.8f, 0.8f, 1.0f);
					DebugFont::setPosition(20, 84);
					DebugFont::printf("%.44s", hv.status.c_str());
					if (hv.phase == HostSession::OFFLINE) {
						DebugFont::setPosition(20, 96);
						DebugFont::printf("[]: RETRY  L1: CHANGE ADDRESS");
					}
				} else if (!hv.pin.empty()) {
					DebugFont::setColor(1.0f, 1.0f, 0.3f, 1.0f);
					DebugFont::setPosition(20, 84);
					DebugFont::printf("PIN %s", hv.pin.c_str());
					DebugFont::setPosition(20, 96);
					DebugFont::printf("ENTER IN SUNSHINE");
				} else if (hv.phase == HostSession::UNPAIRED && !hv.busy) {
					DebugFont::setColor(0.8f, 0.8f, 0.8f, 1.0f);
					DebugFont::setPosition(20, 84);
					DebugFont::printf("X: PAIR");
				}
				int napps = (int)hv.apps.size();
				for (int i = 0; i < napps && i < 8; i++) {
					bool sel = i == app_cursor % napps;
					bool run = hv.apps[i].id == hv.running_app;
					DebugFont::setColor(sel ? 1.0f : 0.7f, sel ? 1.0f : 0.7f, sel ? 0.3f : 0.7f, 1.0f);
					DebugFont::setPosition(20, 84 + 12 * i);
					DebugFont::printf("%s%.24s%s", sel ? "> " : "  ", hv.apps[i].title.c_str(),
					                  run ? " (RUNNING)" : "");
				}
				if (hv.phase == HostSession::PAIRED) {
					DebugFont::setColor(0.6f, 0.6f, 0.6f, 1.0f);
					DebugFont::setPosition(20, 84 + 12 * (napps < 8 ? napps : 8) + 4);
					DebugFont::printf("X LAUNCH  /\\ QUIT APP  [] REFRESH");
				}
				if (!stream.active()) {
					DebugFont::setColor(0.6f, 0.6f, 0.6f, 1.0f);
					DebugFont::setPosition(20, 216);
					DebugFont::printf("L1 HOST  START+SELECT EXIT");
				}
			}
			DebugFont::setScreenRes(display_width, display_height);
		} else if (show_stats) {
			DebugFont::setColor(1.0f, 1.0f, 1.0f, 1.0f);
			DebugFont::setPosition(60, 50);
			DebugFont::printf("Moonlight PS3 - M1 vdec test");
			DebugFont::setPosition(60, 70);
			DebugFont::printf("Display %ux%u   IP %s   frame %u",
			                  display_width, display_height, ip, frame);

			int y = 100;
			if (!clip) {
				DebugFont::setColor(1.0f, 0.8f, 0.4f, 1.0f);
				DebugFont::setPosition(60, y);
				DebugFont::printf("No test clip. Put an Annex-B H.264 file at");
				DebugFont::setPosition(60, y + 16);
				DebugFont::printf("  %s  (or test.h264 on a USB stick)", kClipPaths[0]);
				y += 50;
			} else if (!decoding) {
				DebugFont::setColor(1.0f, 0.4f, 0.4f, 1.0f);
				DebugFont::setPosition(60, y);
				DebugFont::printf("Clip %s: %u bytes, %u AUs. Decoder open failed: 0x%08x",
				                  clip_path, (u32)clip_size, (u32)aus.size(), (u32)dec_err);
				y += 30;
			} else {
				const VdecStats &s = dec.stats();
				u64 avg = s.lat_count ? s.lat_sum_us / s.lat_count : 0;
				DebugFont::setColor(0.6f, 1.0f, 0.6f, 1.0f);
				DebugFont::setPosition(60, y);
				DebugFont::printf("%s  %u AUs  %ux%u  %u SPUs  %u KB decoder RAM",
				                  clip_path, (u32)aus.size(), s.pic_width, s.pic_height,
				                  s.num_spus, s.mem_size / 1024);
				DebugFont::setPosition(60, y + 16);
				DebugFont::printf("Mode %s   submitted %u  decoded %u  in flight %d (max %d)",
				                  lockstep ? "LOCKSTEP" : "60fps   ", s.submitted, s.decoded,
				                  (s32)(s.submitted - s.decoded), s.in_flight_max);
				DebugFont::setPosition(60, y + 32);
				DebugFont::printf("Latency us  last %llu  avg %llu  min %llu  max %llu",
				                  s.lat_last_us, avg,
				                  s.lat_min_us == ~0ULL ? 0ULL : s.lat_min_us, s.lat_max_us);
				DebugFont::setPosition(60, y + 48);
				DebugFont::printf("First picture after %u AUs   stalls %u   errors %u (last 0x%x)",
				                  s.first_out_after, lockstep_stalls, s.errors, s.last_error);
				DebugFont::setPosition(60, y + 64);
				DebugFont::printf("Upload to RSX %llu us   queue full %u",
				                  upload_us, s.busy);
				DebugFont::setColor(0.6f, 0.6f, 0.6f, 1.0f);
				DebugFont::setPosition(60, y + 80);
				DebugFont::printf("X reset stats   O toggle lockstep   /\\ hide text");
				y += 110;
			}

			DebugFont::setColor(0.6f, 0.6f, 0.6f, 1.0f);
			DebugFont::setPosition(60, y);
			DebugFont::printf("START+SELECT to exit");
			y += 30;

			for (int i = 0; i < 7; i++) {
				if (!pinfo.status[i])
					continue;
				draw_pad_state(i, i == first_pad ? prev_pad : pads[i], y);
				y += 40;
			}
		}

		check_cmdbuf((const char *)g_stage);
		g_stage = "flip";
		flip();
		frame++;
	}
	check_cmdbuf((const char *)g_stage);
	g_stage = "exit";
	log_line("exit at frame %u", frame);
	u64 wd_ret;
	sysThreadJoin(wd_thread, &wd_ret);
	stream.stop();
	g_host.stop();

	if (decoding)
		dec.close();
	free(clip);
	free(yuv);
	DebugFont::shutdown();
	netCtlTerm();
	netDeinitialize();
	program_exit_cb();
	return 0;
}
