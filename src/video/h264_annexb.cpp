#include "h264_annexb.h"

// Returns the offset of the next start code (00 00 01) at or after pos, or len.
static size_t find_start_code(const uint8_t *b, size_t pos, size_t len)
{
	for (size_t i = pos; i + 2 < len; i++) {
		if (b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 1)
			return i;
	}
	return len;
}

void h264_split_access_units(const uint8_t *buf, size_t len, std::vector<H264AccessUnit> &out)
{
	size_t au_start = (size_t)-1;
	bool au_has_vcl = false;
	bool au_idr = false;

	size_t sc = find_start_code(buf, 0, len);
	while (sc < len) {
		// Include a leading zero byte (4-byte start code) in this NAL.
		size_t nal_begin = (sc > 0 && buf[sc - 1] == 0) ? sc - 1 : sc;
		size_t hdr = sc + 3;
		if (hdr >= len)
			break;
		int type = buf[hdr] & 0x1f;
		bool vcl = (type == 1 || type == 5);
		// first_mb_in_slice == 0 is coded as ue(v) '1', so the top bit of the next byte is set.
		bool first_slice = vcl && hdr + 1 < len && (buf[hdr + 1] & 0x80);
		bool starts_new = (au_has_vcl && (type == 6 || type == 7 || type == 8 || type == 9)) ||
		                  (au_has_vcl && first_slice);

		if (au_start == (size_t)-1) {
			au_start = nal_begin;
		} else if (starts_new) {
			out.push_back({buf + au_start, nal_begin - au_start, au_idr});
			au_start = nal_begin;
			au_has_vcl = false;
			au_idr = false;
		}
		if (vcl)
			au_has_vcl = true;
		if (type == 5)
			au_idr = true;

		sc = find_start_code(buf, hdr, len);
	}
	if (au_start != (size_t)-1 && au_has_vcl)
		out.push_back({buf + au_start, len - au_start, au_idr});
}
