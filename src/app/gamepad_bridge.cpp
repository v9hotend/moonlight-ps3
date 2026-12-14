#include "gamepad_bridge.h"

#include <string.h>

extern "C" {
#include <Limelight.h>
}

void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));  // main.cpp

namespace {

// 0..255 (128 = centre) -> -32768..32767, with a small dead zone.
short axis(unsigned v, bool invert)
{
	int d = (int)v - 128;
	if (d > -8 && d < 8)
		d = 0;
	if (invert)
		d = -d - 1;
	int out = d * 258;
	if (out > 32767)
		out = 32767;
	if (out < -32768)
		out = -32768;
	return (short)out;
}

int buttons(const padData &d)
{
	int b = 0;
	if (d.BTN_CROSS) b |= A_FLAG;
	if (d.BTN_CIRCLE) b |= B_FLAG;
	if (d.BTN_SQUARE) b |= X_FLAG;
	if (d.BTN_TRIANGLE) b |= Y_FLAG;
	if (d.BTN_UP) b |= UP_FLAG;
	if (d.BTN_DOWN) b |= DOWN_FLAG;
	if (d.BTN_LEFT) b |= LEFT_FLAG;
	if (d.BTN_RIGHT) b |= RIGHT_FLAG;
	if (d.BTN_L1) b |= LB_FLAG;
	if (d.BTN_R1) b |= RB_FLAG;
	if (d.BTN_L3) b |= LS_CLK_FLAG;
	if (d.BTN_R3) b |= RS_CLK_FLAG;
	if (d.BTN_START) b |= PLAY_FLAG;
	if (d.BTN_SELECT) b |= BACK_FLAG;
	return b;
}

}  // namespace

void GamepadBridge::begin()
{
	mActive = true;
	mMask = 0;
	for (int i = 0; i < kBridgePads; i++)
		mPads[i] = Pad();
}

void GamepadBridge::end()
{
	if (!mActive)
		return;
	for (int i = 0; i < kBridgePads; i++) {
		if (mPads[i].applied_low || mPads[i].applied_high) {
			padActParam act;
			memset(&act, 0, sizeof act);
			ioPadSetActDirect(i, &act);  // motors off
		}
	}
	mActive = false;
}

void GamepadBridge::update(const padInfo &info, const padData *pads)
{
	if (!mActive)
		return;
	for (int i = 0; i < kBridgePads; i++) {
		Pad &p = mPads[i];
		bool now = info.status[i] != 0;
		unsigned short bit = (unsigned short)(1 << i);

		if (now && !p.connected) {
			p = Pad();
			p.connected = true;
			memset(&p.last, 0, sizeof p.last);
			// Pressure-sensitive buttons give analog L2/R2.
			p.press_mode = ioPadSetPressMode(i, 1) == 0;
			mMask |= bit;
			LiSendControllerArrivalEvent(
			    (uint8_t)i, mMask, LI_CTYPE_XBOX,
			    A_FLAG | B_FLAG | X_FLAG | Y_FLAG | UP_FLAG | DOWN_FLAG | LEFT_FLAG | RIGHT_FLAG |
			        LB_FLAG | RB_FLAG | LS_CLK_FLAG | RS_CLK_FLAG | PLAY_FLAG | BACK_FLAG,
			    (uint16_t)(LI_CCAP_ANALOG_TRIGGERS | LI_CCAP_RUMBLE));
			log_line("pad %d connected (pressure mode %s)", i, p.press_mode ? "on" : "off");
		} else if (!now && p.connected) {
			mMask &= (unsigned short)~bit;
			LiSendMultiControllerEvent((uint8_t)i, mMask, 0, 0, 0, 0, 0, 0, 0);
			p.connected = false;
			log_line("pad %d disconnected", i);
			continue;
		}
		if (!p.connected)
			continue;

		if (pads[i].len > 0)
			p.last = pads[i];
		const padData &d = p.last;

		int b = buttons(d);
		unsigned char lt = p.press_mode && d.PRE_L2 ? (unsigned char)d.PRE_L2 : (d.BTN_L2 ? 255 : 0);
		unsigned char rt = p.press_mode && d.PRE_R2 ? (unsigned char)d.PRE_R2 : (d.BTN_R2 ? 255 : 0);
		short lx = axis(d.ANA_L_H, false), ly = axis(d.ANA_L_V, true);
		short rx = axis(d.ANA_R_H, false), ry = axis(d.ANA_R_V, true);
		if (b != p.sent_buttons || lt != p.sent_lt || rt != p.sent_rt || lx != p.sent_lx ||
		    ly != p.sent_ly || rx != p.sent_rx || ry != p.sent_ry) {
			LiSendMultiControllerEvent((uint8_t)i, mMask, b, lt, rt, lx, ly, rx, ry);
			p.sent_buttons = b;
			p.sent_lt = lt;
			p.sent_rt = rt;
			p.sent_lx = lx;
			p.sent_ly = ly;
			p.sent_rx = rx;
			p.sent_ry = ry;
		}

		// Rumble requested by the game: large motor = low frequency, small (on/off) = high.
		unsigned short lo = p.rumble_low, hi = p.rumble_high;
		if (lo != p.applied_low || hi != p.applied_high) {
			padActParam act;
			memset(&act, 0, sizeof act);
			act.small_motor = hi > 0x4000 ? 1 : 0;
			act.large_motor = (u8)(lo >> 8);
			ioPadSetActDirect(i, &act);
			p.applied_low = lo;
			p.applied_high = hi;
		}
	}
}

void GamepadBridge::set_rumble(unsigned short controller, unsigned short low_freq,
                               unsigned short high_freq)
{
	if (controller >= kBridgePads)
		return;
	mPads[controller].rumble_low = low_freq;
	mPads[controller].rumble_high = high_freq;
}
