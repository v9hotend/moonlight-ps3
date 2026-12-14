#!/usr/bin/env bash
# Make an M1 test clip: raw Annex-B H.264, encoded the way Sunshine streams it
# (no B-frames, one IDR at the start, low-latency tuning).
# Usage: tools/make_test_clip.sh [720|1080] [out.h264]
# Copy the result to the PS3 as /dev_hdd0/tmp/moonlight/test.h264 (webMAN FTP) or
# to the root of a USB stick as test.h264.
set -euo pipefail
H="${1:-720}"
OUT="${2:-test_${H}p.h264}"
if [ "$H" = 1080 ]; then SIZE=1920x1080; else SIZE=1280x720; fi
SRC=(-f lavfi -i "testsrc2=size=${SIZE}:rate=60" -t 8)

if ffmpeg -hide_banner -encoders 2>/dev/null | grep -q h264_nvenc; then
  ffmpeg -y "${SRC[@]}" -c:v h264_nvenc -preset p1 -tune ull -profile:v high -level 4.2 \
    -bf 0 -g 999999 -rc cbr -b:v 20M -pix_fmt yuv420p -bsf:v h264_mp4toannexb -f h264 "$OUT"
else
  ffmpeg -y "${SRC[@]}" -c:v libx264 -preset veryfast -tune zerolatency -profile:v high -level 4.2 \
    -bf 0 -g 999999 -b:v 20M -pix_fmt yuv420p -f h264 "$OUT"
fi
echo "wrote $OUT"
