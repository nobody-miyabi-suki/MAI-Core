# MAI Core v2.6 Experimental

MAI Core is an ESP32-based embedded media and hardware project built around an ST7735 128×160 TFT, a rotary encoder, and SD-card storage.

This experimental release focuses on a faster standard GIF decoder, a larger on-device media list, a working local web dashboard, and safer coordination between the HTTP server and the display loop.

## v2.6 changes

- Replaces the custom fixed-frame-only GIF player with the `AnimatedGIF` decoder pinned to a post-fix upstream commit for standard `.gif` files.
- Keeps legacy MAI RGB565 animation `.bin` files playable.
- Uses AnimatedGIF raw palette decoding with a dedicated RGB565 compositor and optional Turbo LZW decoding; Turbo is enabled only when the heap can retain a safety reserve.
- Updates only the dirty frame rectangle on the TFT; unchanged parts of the animation are not retransmitted. SD reads finish before each TFT transaction because both devices share the SPI bus.
- Accepts GIF canvases up to 128×160 pixels; larger GIFs must be resized before upload.
- Raises the rotary browser capacity from 24 to 100 entries per category.
- Supports `.gif` and legacy `.bin` files in `/media/gifs`.
- Uses a shared SD mutex for the main media operations, browser scans, API file listings, and upload chunks.
- Queues web playback, stop, delete, LED, and restart commands for execution from `loop()`.
- Implements the missing `/api/media/stop`, `/api/delete`, `/api/led`, and `/api/restart` endpoints.
- Protects the dashboard, API, and uploads with HTTP Basic Authentication using a local-only credentials header.
- Adds paginated `/api/files?offset=N&limit=N` responses.
- Adds an upload destination selector for images, GIFs, and audio.
- Fixes the menu rotation function's mismatched braces and avoids calling `media.update()` twice per loop.
- Keeps one Arduino sketch entry point in the release package.

## Hardware

| Component | Pin / configuration |
|---|---|
| TFT CS | GPIO13 |
| TFT DC | GPIO12 |
| TFT RESET | GPIO33 |
| Shared SPI SCK | GPIO18 |
| SD CS | GPIO14 |
| SD MISO | GPIO27 |
| SD MOSI | GPIO26 |
| Rotary CLK | GPIO32 |
| Rotary DT | GPIO34 |
| Rotary switch | GPIO5 |
| Status LED | GPIO2 by default; configurable in `config.h` |
| Audio DAC | GPIO25, disabled in this experimental build |

**Wi-Fi configuration:** the existing `WIFI_SSID` and `WIFI_PASSWORD` definitions in `config.h` are intentionally unchanged in this release.

## SD card layout

```text
/
├── index.html
├── script.js
├── style.css
└── media/
    ├── images/
    │   └── *.bin
    ├── gifs/
    │   ├── *.gif
    │   └── *.bin       # legacy MAI frame sequences
    └── audio/
        └── *.wav      # reserved; audio is disabled by default
```

The web dashboard files are served from the SD card root. Copy the contents of `data/` to the root of the SD card; do not put them in a `data/` subdirectory.

## Image formats

### Still images

The still-image player currently accepts raw RGB565 files:

- 128×160 RGB565: exactly 40,960 bytes.
- 160×128 RGB565 with a 4-byte little-endian width/height header: 40,964 bytes. This variant is rotated to fit the display.

The ESP32 does not decode PNG or JPEG files in this release. Convert still images on the PC to the RGB565 binary format before copying or uploading them.

### Standard GIF files

Put ordinary `.gif` files in `/media/gifs`. The GIF canvas must be no larger than 128×160 pixels. The decoder uses RGB565 output, honors frame delays, and composes transparent pixels into a persistent screen canvas. It implements disposal methods 2 (restore to background) and 3 (restore to previous) and transmits only the changed frame rectangle, reducing SPI traffic for delta-frame animations. Turbo LZW decoding is enabled when sufficient free heap is available; otherwise the decoder falls back to its normal path. The upstream library describes Turbo as up to 30× faster for some targets and GIFs; actual speed depends on the ESP32, animation, and TFT transfer cost.

The decoder is based on Larry Bank's `AnimatedGIF` library (Apache-2.0), installed through PlatformIO. The dependency is pinned to an upstream post-fix commit in `platformio.ini` rather than the affected 2.2.0 release tag.

### Legacy MAI animation files

Older `.bin` animations remain supported. They consist of consecutive full-screen frames, each 40,960 bytes (128×160 RGB565). The legacy player uses a configurable fixed 40 ms frame delay.

## Media capacity

The on-device rotary browser indexes up to 100 entries in each category (images, GIFs, and audio when enabled). It scans subdirectories and accepts names up to 63 characters and paths up to 191 characters; longer paths are skipped rather than silently truncated. The web dashboard uses 40-file pages and can browse beyond the on-device menu's 100-entry index.

## Audio status

`MAI_ENABLE_AUDIO` is set to `0` in `config.h` for the speaker-less experimental build. The existing audio source and GPIO25 design remain in the repository, but audio is not initialized and the audio API returns HTTP 503 until audio is re-enabled.

When the speaker hardware is available again, set `MAI_ENABLE_AUDIO` to `1` and rebuild. Do not change the established SPI clock assignment: GPIO18 remains the shared SPI SCK and GPIO25 remains the audio DAC output.

## Build with PlatformIO

The project includes a root-level `platformio.ini` for the `esp32dev` target. Install PlatformIO, open the repository directory, and run:

```bash
pio run
pio run -t upload
pio device monitor -b 115200
```

The first build downloads the declared libraries, including `AnimatedGIF`. The build configuration uses the Arduino framework and the ESP32Async maintained AsyncTCP / ESPAsyncWebServer packages.

If you use Arduino IDE instead, install the same libraries listed in `platformio.ini` through the Library Manager, then open `Mai-Core-V2.6.ino`.

## Dashboard login

The dashboard and every API route require HTTP Basic Authentication. The local package includes `mai_api_secrets.h` with a generated device-local password; open that file to view or change the login. The real credentials header is listed in `.gitignore` and should not be committed to a public repository. For a fresh clone, copy `mai_api_secrets.example.h` to `mai_api_secrets.h` and replace the placeholder password before building. Use the dashboard's normal browser login prompt when opening the ESP32 address.

HTTP Basic Authentication is not encrypted by plain HTTP. Use it only on a trusted private network and do not expose port 80 to the public internet.

## HTTP API

| Method | Endpoint | Function |
|---|---|---|
| GET | `/api/system` | CPU, heap, flash, uptime, version |
| GET | `/api/network` | Station SSID, IP, RSSI |
| GET | `/api/storage` | SD ready state and total/used/free bytes |
| GET | `/api/files?offset=0&limit=40` | Paginated file listing under `/media` |
| POST | `/api/media/play?file=/media/gifs/demo.gif` | Queue image/GIF playback |
| POST | `/api/media/stop` | Queue media stop |
| GET | `/api/media/status` | Current media state |
| POST | `/api/upload?folder=/media/gifs` | Upload a file to a whitelisted media folder |
| POST | `/api/delete?file=/media/gifs/demo.gif` | Queue deletion of a media file |
| POST | `/api/led` | Toggle the configured status LED |
| POST | `/api/restart` | Queue an ESP32 restart |
| GET | `/api/audio/*` | Returns 503 while `MAI_ENABLE_AUDIO` is disabled |

The upload endpoint accepts only `.bin` to `/media/images`, `.gif` or legacy `.bin` to `/media/gifs`, and `.wav` to `/media/audio`. The configured maximum upload size is 8 MiB.

## Notes / limitations

- This is experimental firmware and has not yet been validated on the physical ESP32/TFT/SD hardware in this package build environment.
- The local HTTP API uses HTTP Basic Authentication, but the connection is plain HTTP rather than TLS. Keep the device on a trusted private network; do not expose its dashboard to the public internet.
- The v2.6 source was prepared from the uploaded v2.5 archive; always keep a backup of your working branch before flashing.
- The LED endpoint defaults to GPIO2. If your specific ESP32 board has no onboard LED on GPIO2, change `STATUS_LED_PIN` in `config.h`.
- The SD mutex serializes the firmware's main read/write paths. Dashboard assets are read into a bounded response buffer (32 KiB maximum) while holding the SD mutex to avoid an uncoordinated asynchronous SD stream.
- A raw RGB565 still image is not a JPEG/PNG. Uploading a normal JPG/PNG to `/media/images` is rejected by design.
- The rotary menu stores up to 100 images and 100 GIFs per category (the SD card can hold more; the TFT menu shows the first 100 in scan order).
