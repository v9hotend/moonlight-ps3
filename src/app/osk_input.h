// The PS3 system on-screen keyboard, for typing short ASCII text such as the host address.
// open() starts it; the main loop keeps drawing and calling sysUtilCheckCallback(), which
// delivers events to on_sysutil(). take() returns the text once the user confirms.
#pragma once
#include <ppu-types.h>
#include <string>

class OskInput {
public:
	// Shows the keyboard with a title and initial text. False if it could not be opened.
	bool open(const char *title, const std::string &initial);
	// True from open() until the keyboard has fully closed.
	bool active() const { return mState != IDLE; }
	// Forward every sysutil event here (from the sysutil callback).
	void on_sysutil(u64 status);
	// Once after the keyboard closed with confirmed input: the text, trimmed.
	bool take(std::string &out);

private:
	enum State { IDLE, OPEN, CLOSING };
	State mState = IDLE;
	u32 mContainer = 0;
	bool mHaveResult = false;
	std::string mResult;
};
