# Moonlight PS3

An unofficial [Moonlight](https://moonlight-stream.org) client for the PlayStation 3. It streams
games from a PC running [Sunshine](https://github.com/LizardByte/Sunshine) and plays them on the
PS3 with a DualShock 3.

- Video is decoded by the PS3's **hardware H.264 decoder**: up to 1080p60.
- Audio is Opus, decoded on the Cell and played through the PS3's audio output.
- Up to four DualShock 3 controllers appear on the PC as Xbox 360 pads, pressure-sensitive
  triggers and rumble included.
- Pairing uses Sunshine's normal PIN flow; the host address is typed on the PS3's on-screen
  keyboard.

> **Status: early but working.** Streaming, audio, controllers, pairing and app launch have been
> tested on a PS3 Slim running HEN, streaming games from Sunshine on Windows. Expect rough edges:
> the menu is a plain text screen, and there is no host discovery yet.

This project is not affiliated with the Moonlight project, LizardByte or Sony.

## What you need

- A PS3 that can run homebrew: **HEN or CFW** on any model. On HEN, enable HEN after each boot
  before starting the app.
- A PC running **Sunshine**, set to encode **H.264** (the PS3 cannot decode HEVC or AV1).
- **Wired Ethernet** for the PS3. Its Wi-Fi (802.11g) is too slow for a clean stream.
- For controllers on Windows: [ViGEmBus](https://github.com/nefarius/ViGEmBus/releases) installed
  on the PC (Sunshine uses it to create the virtual Xbox pads).

## Install

1. Download `moonlight-ps3.pkg` from the [releases](../../releases) page (or build it, see below).
2. Copy it to the PS3: a USB stick, or `/dev_hdd0/packages/` over FTP (for example with webMAN MOD).
3. On the PS3: **Package Manager → Install Package Files** and pick `moonlight-ps3`.
4. Start **Moonlight PS3** from the Game column.

## First run

1. The on-screen keyboard asks for the **address of your PC** (its IP, e.g. `192.168.1.20`). You
   can change it later with **L1**.
2. The PS3 creates its own client certificate (a few seconds, only the first time) and contacts
   Sunshine. Press **✕** to pair: a 4-digit PIN appears.
3. Enter the PIN in Sunshine's web UI (`https://localhost:47990` on the PC → **PIN**).
4. Sunshine's apps (Desktop, Steam Big Picture, …) are listed. Pick one and press **✕**.

## Controls

| Where | Button | Action |
|---|---|---|
| Menu | ✕ | Pair / launch or resume the selected app |
| Menu | d-pad up/down | Select an app |
| Menu | △ | Quit the app running on the PC |
| Menu | □ | Refresh / retry the host |
| Menu | L1 | Change the host address |
| Menu | SELECT | Hide or show the text |
| Menu | START + SELECT | Exit to the XMB |
| Streaming | everything else | Goes to the PC as an Xbox 360 pad (the PS button stays with the PS3) |
| Streaming | L1 + R1 + START + SELECT | End the stream |
| Streaming | L1 + R1 + SELECT | Show or hide stream statistics |

## Settings

The app keeps its files in `/dev_hdd0/moonlight/`. `settings.txt` is created on first run and can
be edited over FTP:

```
host = 192.168.1.20   # the PC running Sunshine (also set from the app with L1)
resolution = 1080     # 1080 or 720
fps = 60              # 60 or 30
bitrate = 15000       # kbit/s
```

Sunshine switches the PC's display to the stream's resolution while streaming. If 1080p
stutters, try `resolution = 720` or a lower bitrate.

The same folder holds the pairing identity (`client.crt`, `client.key`, `uniqueid.txt`) and the
pinned host certificate (`server.crt`). Delete them to pair again from scratch. A diagnostic log
is written to `/dev_hdd0/tmp/moonlight/log.txt`.

## Building

Everything builds in Docker, on Windows (Git Bash), Linux or macOS:

```sh
git clone --recursive https://github.com/v9hotend/moonlight-ps3.git
cd moonlight-ps3
docker/build.sh pkg      # → moonlight-ps3.pkg (and moonlight-ps3.self)
```

The first run builds the toolchain image from `docker/Dockerfile` (the
[hldtux/ps3dev](https://hub.docker.com/r/hldtux/ps3dev) PSL1GHT toolchain plus a few fixes) and the
third-party libraries; later builds take seconds. `docker/build.sh clean` removes build output.

The `.self` also runs in [RPCS3](https://rpcs3.net), which is handy for testing the app logic. RPCS3
decodes video in software, so it says nothing about the PS3 decoder's timing.

See [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) for how the port works, debugging aids, and what
was learned about the PS3's video decoder.

## Credits and licenses

Moonlight PS3 is licensed under the **GNU GPL v3** (see [LICENSE](LICENSE)), as required by
moonlight-common-c. It builds on:

- [moonlight-common-c](https://github.com/moonlight-stream/moonlight-common-c) (GPLv3): the
  GameStream protocol, with enet and nanors. A small PS3 patch is in `ports/ps3/patches/`.
- [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) (Apache 2.0), [Expat](https://github.com/libexpat/libexpat)
  (MIT), [Opus](https://opus-codec.org) (BSD).
- [PSL1GHT](https://github.com/ps3dev/PSL1GHT) and the ps3dev toolchain (MIT); the debug font
  renderer comes from the PSL1GHT samples.
- The Moonlight logo (`assets/moonlight.svg`) from
  [moonlight-qt](https://github.com/moonlight-stream/moonlight-qt) (GPLv3).
- [Movian](https://github.com/andoma/movian) and [JellyFin-PS3](https://github.com/MontyMcK/JellyFin-PS3),
  whose PS3 video decoder code was the reference for this one.
