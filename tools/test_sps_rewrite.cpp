// Host-side test for src/video/h264_sps.cpp: rewrites every access unit of a clip
// and writes the result, so ffmpeg can check the new SPS and that decoding is unchanged.
// Build/run: see tools/test_sps_rewrite.sh
#include <stdio.h>
#include <stdlib.h>
#include <vector>

#include "../src/video/h264_annexb.h"
#include "../src/video/h264_sps.h"

int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: %s in.h264 out.h264\n", argv[0]);
		return 2;
	}
	FILE *f = fopen(argv[1], "rb");
	if (!f)
		return 1;
	std::vector<uint8_t> in;
	uint8_t buf[65536];
	size_t n;
	while ((n = fread(buf, 1, sizeof buf, f)) > 0)
		in.insert(in.end(), buf, buf + n);
	fclose(f);

	std::vector<H264AccessUnit> aus;
	h264_split_access_units(in.data(), in.size(), aus);

	FILE *o = fopen(argv[2], "wb");
	std::vector<uint8_t> out(4 * 1024 * 1024);
	int total = 0;
	size_t in_bytes = 0, out_bytes = 0;
	for (const H264AccessUnit &au : aus) {
		int rewrote = 0;
		size_t m = h264_rewrite_au(au.data, au.size, out.data(), out.size(), &rewrote);
		if (!m) {
			fprintf(stderr, "rewrite failed\n");
			return 1;
		}
		total += rewrote;
		in_bytes += au.size;
		out_bytes += m;
		fwrite(out.data(), 1, m, o);
	}
	fclose(o);
	printf("%zu AUs, %d SPS rewritten, %zu -> %zu bytes\n", aus.size(), total, in_bytes, out_bytes);
	return total > 0 ? 0 : 1;
}
