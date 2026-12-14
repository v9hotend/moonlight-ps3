#include "h264_sps.h"

#include <string.h>

namespace {

// ---- RBSP bit reader / writer (operate on unescaped data) ----

struct BitReader {
	const uint8_t *p;
	size_t bits;
	size_t pos = 0;
	bool err = false;

	BitReader(const uint8_t *data, size_t len) : p(data), bits(len * 8) {}

	uint32_t u(int n)
	{
		uint32_t v = 0;
		for (int i = 0; i < n; i++) {
			if (pos >= bits) {
				err = true;
				return 0;
			}
			v = (v << 1) | ((p[pos >> 3] >> (7 - (pos & 7))) & 1);
			pos++;
		}
		return v;
	}

	uint32_t ue()
	{
		int zeros = 0;
		while (u(1) == 0) {
			if (err || ++zeros > 31) {
				err = true;
				return 0;
			}
		}
		return zeros ? ((1u << zeros) - 1 + u(zeros)) : 0;
	}

	int32_t se()
	{
		uint32_t k = ue();
		return (k & 1) ? (int32_t)((k + 1) / 2) : -(int32_t)(k / 2);
	}
};

struct BitWriter {
	uint8_t *p;
	size_t cap_bits;
	size_t pos = 0;
	bool err = false;

	BitWriter(uint8_t *data, size_t cap) : p(data), cap_bits(cap * 8) { memset(data, 0, cap); }

	void u(int n, uint32_t v)
	{
		for (int i = n - 1; i >= 0; i--) {
			if (pos >= cap_bits) {
				err = true;
				return;
			}
			if ((v >> i) & 1)
				p[pos >> 3] |= (uint8_t)(0x80 >> (pos & 7));
			pos++;
		}
	}

	void ue(uint32_t v)
	{
		uint64_t x = (uint64_t)v + 1;
		int len = 0;
		while ((x >> len) > 1)
			len++;
		u(len, 0);
		u(len + 1, (uint32_t)x);
	}

	void se(int32_t v) { ue(v > 0 ? (uint32_t)(2 * v - 1) : (uint32_t)(-2 * (int64_t)v)); }

	size_t bytes() const { return (pos + 7) / 8; }
};

// Copies syntax elements from r to w unchanged.
struct Copier {
	BitReader &r;
	BitWriter &w;
	uint32_t u(int n) { uint32_t v = r.u(n); w.u(n, v); return v; }
	uint32_t ue() { uint32_t v = r.ue(); w.ue(v); return v; }
	int32_t se() { int32_t v = r.se(); w.se(v); return v; }
};

void copy_scaling_list(Copier &c, int size)
{
	int last = 8, next = 8;
	for (int j = 0; j < size; j++) {
		if (next != 0) {
			int32_t delta = c.se();
			next = (last + delta + 256) % 256;
		}
		last = next == 0 ? last : next;
	}
}

void copy_hrd(Copier &c)
{
	uint32_t cpb_cnt = c.ue() + 1;
	c.u(4);  // bit_rate_scale
	c.u(4);  // cpb_size_scale
	for (uint32_t i = 0; i < cpb_cnt && i < 32; i++) {
		c.ue();  // bit_rate_value_minus1
		c.ue();  // cpb_size_value_minus1
		c.u(1);  // cbr_flag
	}
	c.u(5);  // initial_cpb_removal_delay_length_minus1
	c.u(5);  // cpb_removal_delay_length_minus1
	c.u(5);  // dpb_output_delay_length_minus1
	c.u(5);  // time_offset_length
}

void write_bitstream_restriction(BitWriter &w, uint32_t max_dec_frame_buffering)
{
	w.u(1, 1);   // bitstream_restriction_flag
	w.u(1, 1);   // motion_vectors_over_pic_boundaries_flag
	w.ue(0);     // max_bytes_per_pic_denom (no limit)
	w.ue(0);     // max_bits_per_mb_denom (no limit)
	w.ue(16);    // log2_max_mv_length_horizontal
	w.ue(16);    // log2_max_mv_length_vertical
	w.ue(0);     // max_num_reorder_frames: output immediately
	w.ue(max_dec_frame_buffering);
}

// Removes emulation-prevention bytes (00 00 03 -> 00 00).
size_t unescape(const uint8_t *in, size_t len, uint8_t *out)
{
	size_t o = 0;
	int zeros = 0;
	for (size_t i = 0; i < len; i++) {
		if (zeros >= 2 && in[i] == 3) {
			zeros = 0;
			continue;
		}
		out[o++] = in[i];
		zeros = in[i] == 0 ? zeros + 1 : 0;
	}
	return o;
}

// Inserts emulation-prevention bytes. Returns 0 if out (cap) is too small.
size_t escape(const uint8_t *in, size_t len, uint8_t *out, size_t cap)
{
	size_t o = 0;
	int zeros = 0;
	for (size_t i = 0; i < len; i++) {
		if (zeros >= 2 && in[i] <= 3) {
			if (o >= cap)
				return 0;
			out[o++] = 3;
			zeros = 0;
		}
		if (o >= cap)
			return 0;
		out[o++] = in[i];
		zeros = in[i] == 0 ? zeros + 1 : 0;
	}
	return o;
}

}  // namespace

size_t h264_rewrite_sps(const uint8_t *nal, size_t len, uint8_t *out, size_t cap)
{
	enum { MAX_SPS = 512 };
	if (len < 4 || len > MAX_SPS || (nal[0] & 0x1f) != 7)
		return 0;

	uint8_t rbsp[MAX_SPS];
	size_t rlen = unescape(nal + 1, len - 1, rbsp);

	uint8_t nrbsp[MAX_SPS + 32];
	BitReader r(rbsp, rlen);
	BitWriter w(nrbsp, sizeof nrbsp);
	Copier c{r, w};

	uint32_t profile = c.u(8);
	c.u(8);   // constraint flags + reserved
	c.u(8);   // level_idc
	c.ue();   // seq_parameter_set_id
	if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44 ||
	    profile == 83 || profile == 86 || profile == 118 || profile == 128 || profile == 138 ||
	    profile == 139 || profile == 134 || profile == 135) {
		uint32_t chroma = c.ue();
		if (chroma == 3)
			c.u(1);  // separate_colour_plane_flag
		c.ue();      // bit_depth_luma_minus8
		c.ue();      // bit_depth_chroma_minus8
		c.u(1);      // qpprime_y_zero_transform_bypass_flag
		if (c.u(1)) {  // seq_scaling_matrix_present_flag
			int n = chroma != 3 ? 8 : 12;
			for (int i = 0; i < n; i++)
				if (c.u(1))
					copy_scaling_list(c, i < 6 ? 16 : 64);
		}
	}
	c.ue();  // log2_max_frame_num_minus4
	uint32_t poc_type = c.ue();
	if (poc_type == 0) {
		c.ue();  // log2_max_pic_order_cnt_lsb_minus4
	} else if (poc_type == 1) {
		c.u(1);  // delta_pic_order_always_zero_flag
		c.se();  // offset_for_non_ref_pic
		c.se();  // offset_for_top_to_bottom_field
		uint32_t n = c.ue();
		for (uint32_t i = 0; i < n && i < 256; i++)
			c.se();
	}
	uint32_t max_num_ref_frames = c.ue();
	c.u(1);  // gaps_in_frame_num_value_allowed_flag
	c.ue();  // pic_width_in_mbs_minus1
	c.ue();  // pic_height_in_map_units_minus1
	if (!c.u(1))  // frame_mbs_only_flag
		c.u(1);   // mb_adaptive_frame_field_flag
	c.u(1);  // direct_8x8_inference_flag
	if (c.u(1)) {  // frame_cropping_flag
		c.ue();
		c.ue();
		c.ue();
		c.ue();
	}

	uint32_t dpb = max_num_ref_frames ? max_num_ref_frames : 1;
	uint32_t vui = r.u(1);
	w.u(1, 1);  // vui_parameters_present_flag
	if (!vui) {
		// Minimal VUI: nothing but the bitstream restriction.
		w.u(1, 0);  // aspect_ratio_info_present_flag
		w.u(1, 0);  // overscan_info_present_flag
		w.u(1, 0);  // video_signal_type_present_flag
		w.u(1, 0);  // chroma_loc_info_present_flag
		w.u(1, 0);  // timing_info_present_flag
		w.u(1, 0);  // nal_hrd_parameters_present_flag
		w.u(1, 0);  // vcl_hrd_parameters_present_flag
		w.u(1, 0);  // pic_struct_present_flag
		write_bitstream_restriction(w, dpb);
	} else {
		if (c.u(1)) {  // aspect_ratio_info_present_flag
			if (c.u(8) == 255) {
				c.u(16);
				c.u(16);
			}
		}
		if (c.u(1))  // overscan_info_present_flag
			c.u(1);
		if (c.u(1)) {  // video_signal_type_present_flag
			c.u(3);
			c.u(1);
			if (c.u(1)) {  // colour_description_present_flag
				c.u(8);
				c.u(8);
				c.u(8);
			}
		}
		if (c.u(1)) {  // chroma_loc_info_present_flag
			c.ue();
			c.ue();
		}
		if (c.u(1)) {  // timing_info_present_flag
			c.u(32);
			c.u(32);
			c.u(1);
		}
		uint32_t nal_hrd = c.u(1);
		if (nal_hrd)
			copy_hrd(c);
		uint32_t vcl_hrd = c.u(1);
		if (vcl_hrd)
			copy_hrd(c);
		if (nal_hrd || vcl_hrd)
			c.u(1);  // low_delay_hrd_flag
		c.u(1);      // pic_struct_present_flag
		if (r.u(1)) {  // old bitstream_restriction: read and drop
			r.u(1);
			r.ue();
			r.ue();
			r.ue();
			r.ue();
			r.ue();
			uint32_t old_dpb = r.ue();
			if (old_dpb > dpb)
				dpb = old_dpb;
		}
		write_bitstream_restriction(w, dpb);
	}
	w.u(1, 1);  // rbsp_stop_one_bit
	while (w.pos & 7)
		w.u(1, 0);

	if (r.err || w.err || cap < 2)
		return 0;

	out[0] = nal[0];
	size_t n = escape(nrbsp, w.bytes(), out + 1, cap - 1);
	return n ? n + 1 : 0;
}

size_t h264_rewrite_au(const uint8_t *in, size_t len, uint8_t *out, size_t cap, int *rewrote)
{
	size_t o = 0;
	int count = 0;

	// Find the start codes; each NAL runs to the next start code (or the end).
	size_t i = 0;
	while (i + 3 <= len && !(in[i] == 0 && in[i + 1] == 0 && in[i + 2] == 1))
		i++;
	while (i + 3 <= len) {
		size_t nal = i + 3;
		size_t next = nal;
		while (next + 3 <= len && !(in[next] == 0 && in[next + 1] == 0 && in[next + 2] == 1))
			next++;
		if (next + 3 > len)
			next = len;
		size_t end = next;
		// A NAL never ends in 0x00 (it ends with the RBSP stop bit), so trailing zeros
		// are the next 4-byte start code's leading zero or trailing_zero_8bits.
		while (end > nal && in[end - 1] == 0)
			end--;

		if (o + 4 > cap)
			return 0;
		out[o++] = 0;
		out[o++] = 0;
		out[o++] = 0;
		out[o++] = 1;

		size_t n = 0;
		if (end > nal && (in[nal] & 0x1f) == 7)
			n = h264_rewrite_sps(in + nal, end - nal, out + o, cap - o);
		if (n) {
			count++;
		} else {
			n = end - nal;
			if (o + n > cap)
				return 0;
			memcpy(out + o, in + nal, n);
		}
		o += n;
		i = next;
	}
	if (rewrote)
		*rewrote = count;
	return o;
}
