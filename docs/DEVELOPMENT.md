# Development notes

How the port is put together, how to debug it, and what was learned on real hardware.

## Architecture

```
 PC (Sunshine, H.264 encoder)                    PS3 (PSL1GHT homebrew, PPU)
 ────────────────────────────                    ─────────────────────────────────────
 HTTP/HTTPS 47989/47984  ◄── pairing, app list ── src/net: tiny HTTP client + mbedTLS, expat
 RTSP / ENet control      ◄────────────────────►  moonlight-common-c (PS3 platform patch)
 RTP video (H.264)        ─────────────────────►  libvdec (hardware decoder, SPUs)
                                                    └► YUV420P → 3 RSX textures → BT.709 shader
 RTP audio (Opus)         ─────────────────────►  libopus (PPU) → libaudio port
 virtual Xbox 360 pad     ◄─── controller packets ── ioPad (DS3, up to 4 pads), rumble back
```

| Directory | What |
|---|---|
| `src/main.cpp` | App shell: main loop, menu, on-screen text, log and watchdog |
| `src/app/` | `HostSession` (worker thread: identity, pairing, app list, launch), `StreamSession` (moonlight-common-c callbacks), `GamepadBridge`, `Settings`, `OskInput` |
| `src/net/` | HTTP(S) client with certificate pinning, `/serverinfo` parsing, client identity (RSA-2048 + self-signed X.509), GameStream calls |
| `src/video/` | `VdecDecoder` (libvdec wrapper), Annex-B splitter, SPS rewriter |
| `src/gfx/` | RSX setup, YUV frame renderer, debug font |
| `src/audio/` | Audio port output fed from a ring buffer by a playback thread |
| `ports/ps3/` | POSIX shims PSL1GHT lacks (`getaddrinfo`, IPv6 types, entropy, `nanosleep`, …), mbedTLS/expat configs, the moonlight-common-c patch, and `third_party.mk` |
| `third_party/` | Pinned submodules: moonlight-common-c, mbedtls, libexpat, opus |
| `docker/` | Toolchain image and build wrapper |
| `tools/` | Icon renderer, test-clip generator, SPS rewriter test |

### Build details

- `docker/build.sh` runs `make -f ports/ps3/third_party.mk` (builds the libraries into
  `build/tp/`) and then the app's `Makefile`.
- moonlight-common-c is not built from the submodule directly: `third_party.mk` copies it to
  `build/tp/src/`, normalizes line endings and applies `ports/ps3/patches/moonlight-common-c.patch`.
  The patch adds the PS3 socket branches (non-blocking via `SO_NBIO`, no `SIGPIPE`) and real
  mbedTLS implementations of the pairing crypto (upstream's mbedTLS path ships stubs for SHA-256,
  AES-ECB, X.509 and RSA sign/verify).
- The Docker image rebuilds PSL1GHT's PPU libraries from a pinned upstream commit. The base
  image's librsx `rsxContextCallback` lacked memory/register clobbers, so after the command buffer
  wrapped the compiler reused a stale `context->current` and the app hung after a few hundred
  frames, on hardware and in RPCS3 alike.

### Custom icon

`assets/ICON0.PNG` (320×176) is the XMB icon. To use your own in personal builds, put it at
`local/ICON0.PNG` (git-ignored). Delete `moonlight-ps3.pkg` before rebuilding so the package
is made again with the new icon.

## The PS3 video decoder

Measured on a PS3 Slim with a 720p60 test clip (x264 High, 20 Mbit/s, no B-frames):

- The decoder is stable: no errors over long runs; copying a decoded 720p frame into RSX memory
  takes about 2 ms.
- **It outputs picture N only after another access unit follows it.** An SPS with
  `max_num_reorder_frames=0` (rewritten into every SPS by `src/video/h264_sps.*` for encoders that
  don't write it) and an AUD appended to the frame do not change that.
- Submitting an AUD (`00 00 00 01 09 F0`) as a separate access unit after each frame does release
  the picture right away. The decoder answers each such AUD with an empty picture, which
  `VdecDecoder` drops. Streaming uses this ("release every frame"), so a picture is shown as soon
  as it is decoded even when the stream idles on a static screen.
- Decoding takes about 18–19 ms per 720p frame at that bitrate, so the end-to-end latency is
  roughly that plus the encoder, network and display refresh.
- The decode callback only counts events; the main loop pulls pictures (`vdecGetPicItem` /
  `vdecGetPicture`) as YUV420P into RAM, then uploads them to three 8-bit RSX textures, as in
  JellyFin-PS3. The callback descriptor is built with `__build_opd32`, and compressed frames are
  copied into 128-byte-aligned buffers.

## Debugging

- **Log:** `/dev_hdd0/tmp/moonlight/log.txt`. It is closed after every write, so it survives a
  console freeze and can be fetched over FTP. It has decoder counters once a second, stream
  events, and a **watchdog** thread that reports which step the main loop is stuck in, with the
  RSX command buffer pointers.
- **Decoder test clip:** put an Annex-B H.264 file at `/dev_hdd0/tmp/moonlight/test.h264` (or
  `/dev_hdd0/moonlight/test.h264`) and the app plays it in a loop while not streaming, with
  latency statistics. ○ toggles lockstep mode (submit the next frame only after the previous one
  came out). `tools/make_test_clip.sh` makes a Sunshine-like clip.
- **Files in `/dev_hdd0/moonlight/` for testing:**
  - `autostream`: stream the app named inside (default `Desktop`) as soon as the host is paired.
  - `no_release`: turn off the release-every-frame AUD. Needed in RPCS3, whose decoder rejects a
    lone AUD.
- **RPCS3:** boot the `.self` (not the `.elf`). Enable networking in its settings to reach
  Sunshine. RPCS3 clears `/dev_hdd0/tmp` on boot, so keep test files in `/dev_hdd0/moonlight/`.

## Ideas

- Host discovery over mDNS (Sunshine advertises `_nvstream._tcp`).
- A proper menu with box art instead of the debug text screen.
- Lower decode time: Sunshine's CAVLC option and lower bitrates should help the Cell decoder.
- Keyboard and mouse passthrough (USB keyboards on the PS3).
