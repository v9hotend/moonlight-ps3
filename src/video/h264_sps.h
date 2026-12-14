// Rewrite H.264 SPS headers so a decoder may output each picture as soon as it is
// decoded: sets VUI bitstream_restriction with max_num_reorder_frames = 0 and
// max_dec_frame_buffering = max_num_ref_frames. Without this the Cell decoder
// holds every picture until the next access unit arrives (one frame of latency).
// Other Moonlight clients apply the same fix for hardware decoders.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Rewrites one SPS NAL unit (starting with the NAL header byte, no start code).
// Returns the new size written to out, or 0 if the SPS could not be parsed or
// does not fit (the caller should then pass the original through).
size_t h264_rewrite_sps(const uint8_t *nal, size_t len, uint8_t *out, size_t cap);

// Copies an Annex-B access unit to out, rewriting every SPS in it.
// Returns the new size, or 0 if out is too small. *rewrote counts rewritten SPSs.
size_t h264_rewrite_au(const uint8_t *in, size_t len, uint8_t *out, size_t cap, int *rewrote);
