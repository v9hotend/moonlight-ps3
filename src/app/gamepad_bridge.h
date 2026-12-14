// Sends DualShock 3 state to the host as Xbox 360 controllers (what Sunshine emulates
// through ViGEmBus and games read via XInput), and plays rumble on the DS3.
#pragma once
#include <io/pad.h>

class GamepadBridge {
public:
	enum { kBridgePads = 4 };

	// Call when the stream starts / stops.
	void begin();
	void end();

	// Call every frame while streaming with the current pad info and data
	// (data with len == 0 means "unchanged" and is ignored).
	void update(const padInfo &info, const padData *pads);

	// From moonlight-common-c's rumble callback (any thread).
	void set_rumble(unsigned short controller, unsigned short low_freq, unsigned short high_freq);

private:
	struct Pad {
		bool connected = false;
		bool press_mode = false;
		padData last;
		int sent_buttons = -1;
		unsigned char sent_lt = 0, sent_rt = 0;
		short sent_lx = 0, sent_ly = 0, sent_rx = 0, sent_ry = 0;
		volatile unsigned short rumble_low = 0, rumble_high = 0;
		unsigned short applied_low = 0, applied_high = 0;
	};
	bool mActive = false;
	unsigned short mMask = 0;
	Pad mPads[kBridgePads];
};
