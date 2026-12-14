#!/usr/bin/env bash
# Checks the SPS rewriter in the build container: rewrites each test clip, prints the
# new VUI bitstream_restriction (ffmpeg trace_headers), and compares decoded frames.
# Usage (from Git Bash): tools/test_sps_rewrite.sh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd -W 2>/dev/null || pwd)"
MSYS_NO_PATHCONV=1 docker run --rm -v "$ROOT:/src" -w /src moonlight-ps3-build:latest bash -c '
set -e
apt-get update -qq >/dev/null && apt-get install -y -qq --no-install-recommends g++ ffmpeg >/dev/null 2>&1
g++ -O1 -Wall -o /tmp/t tools/test_sps_rewrite.cpp src/video/h264_sps.cpp src/video/h264_annexb.cpp
for c in clips/*.h264; do
  echo "== $c"
  /tmp/t "$c" /tmp/out.h264
  for s in "$c" /tmp/out.h264; do echo "  [$s]"; ffmpeg -v info -i "$s" -c copy -bsf:v trace_headers -frames:v 1 -f null - 2>&1 \
    | grep -E "max_num_reorder_frames|max_dec_frame_buffering|bitstream_restriction_flag|max_num_ref_frames" | sed "s/^.*\] */    /"; done
  a=$(ffmpeg -v error -i "$c" -f md5 -); b=$(ffmpeg -v error -i /tmp/out.h264 -f md5 -)
  [ "$a" = "$b" ] && echo "decoded frames identical ($a)" || { echo "DECODE MISMATCH $a vs $b"; exit 1; }
done'
