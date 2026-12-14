// Split an H.264 Annex-B elementary stream into access units (one coded frame each).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <vector>

struct H264AccessUnit {
	const uint8_t *data;
	size_t size;
	bool idr;
};

// Scans buf and appends one entry per access unit to out. The entries point into buf.
void h264_split_access_units(const uint8_t *buf, size_t len, std::vector<H264AccessUnit> &out);
