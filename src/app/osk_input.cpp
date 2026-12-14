#include "osk_input.h"

#include <string.h>
#include <sys/memory.h>
#include <sysutil/osk.h>
#include <sysutil/sysutil.h>

void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));  // main.cpp

namespace {
const int kMaxLen = 63;
// The system keyboard reads and writes these while it is open.
u16 gTitle[kMaxLen + 1], gStart[kMaxLen + 1], gText[kMaxLen + 1];
oskInputFieldInfo gField;
oskParam gParam;
oskCallbackReturnParam gReturn;

void to_utf16(const char *s, u16 *out)
{
	int i = 0;
	for (; s[i] && i < kMaxLen; i++)
		out[i] = (u8)s[i];
	out[i] = 0;
}
}

bool OskInput::open(const char *title, const std::string &initial)
{
	if (mState != IDLE)
		return false;
	to_utf16(title, gTitle);
	to_utf16(initial.c_str(), gStart);
	memset(gText, 0, sizeof gText);

	gField.message = gTitle;
	gField.startText = gStart;
	gField.maxLength = kMaxLen;
	memset(&gParam, 0, sizeof gParam);
	gParam.allowedPanels = OSK_PANEL_TYPE_DEFAULT;
	gParam.firstViewPanel = OSK_PANEL_TYPE_DEFAULT;
	gParam.controlPoint = (oskPoint){0, 0};
	gParam.prohibitFlags = OSK_PROHIBIT_RETURN | OSK_PROHIBIT_SPACE;
	gReturn.res = OSK_OK;
	gReturn.len = kMaxLen;
	gReturn.str = gText;

	sys_mem_container_t c;
	s32 r = sysMemContainerCreate(&c, 4 * 1024 * 1024);
	if (r != 0) {
		log_line("osk: memory container failed 0x%08x", (u32)r);
		return false;
	}
	oskSetInitialInputDevice(OSK_DEVICE_PAD);
	oskSetKeyLayoutOption(OSK_FULLKEY_PANEL);
	oskSetLayoutMode(OSK_LAYOUTMODE_HORIZONTAL_ALIGN_CENTER | OSK_LAYOUTMODE_VERTICAL_ALIGN_CENTER);
	r = oskLoadAsync(c, &gParam, &gField);
	if (r != 0) {
		log_line("osk: load failed 0x%08x", (u32)r);
		sysMemContainerDestroy(c);
		return false;
	}
	mContainer = c;
	mHaveResult = false;
	mState = OPEN;
	log_line("osk: opened");
	return true;
}

void OskInput::on_sysutil(u64 status)
{
	if (mState == IDLE)
		return;
	switch (status) {
	case SYSUTIL_OSK_INPUT_CANCELED:
		oskAbort();
		// fall through: the keyboard still has to be unloaded
	case SYSUTIL_OSK_DONE:
		if (mState == OPEN) {
			mState = CLOSING;
			oskUnloadAsync(&gReturn);
			if (status == SYSUTIL_OSK_DONE && gReturn.res == OSK_OK) {
				std::string s;
				for (int i = 0; i < kMaxLen && gText[i]; i++)
					if (gText[i] < 0x80)
						s += (char)gText[i];
				while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
					s.pop_back();
				size_t b = s.find_first_not_of(" \t");
				mResult = b == std::string::npos ? "" : s.substr(b);
				mHaveResult = true;
			}
			log_line("osk: %s", mHaveResult ? "done" : "canceled");
		}
		break;
	case SYSUTIL_OSK_UNLOADED:
		sysMemContainerDestroy((sys_mem_container_t)mContainer);
		mState = IDLE;
		break;
	default:
		break;
	}
}

bool OskInput::take(std::string &out)
{
	if (mState != IDLE || !mHaveResult)
		return false;
	mHaveResult = false;
	out = mResult;
	return true;
}
