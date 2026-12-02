# MAI Core V2.6 — Feature Branch

This branch adds several new features to MAI Core V2.6:

- **OTA firmware updates** — upload compiled `.bin` from the dashboard via `POST /api/ota` with ESP32 magic-byte safety check
- **Live mode** — Studio pushes raw RGB565 frames to the TFT without saving (`POST /api/live`)
- **Per-file GIF speed** — sidecar `.meta` files store `frameMs=NNN` per GIF
- **Text & decorations** — border, caption, date stamp, sticker in the Studio render pipeline
- **NTP clock + weather** — real time/date on the CLOCK screen, plus Open-Meteo weather
- **File thumbnails** — 32×40 previews in the dashboard file list (`/api/thumb`)
- **Rotary encoder fix** — quadrature state machine, both directions work

## Library Versions (Arduino)

| Library | Version |
|---------|---------|
| ESP32 Arduino Core | 3.3.6 |
| ESP Async WebServer | 3.6.0 |
| AsyncTCP | 1.1.4 |
| ESPAsyncTCP | 1.2.4 |
| Adafruit GFX Library | 2.0.0 |
| Adafruit ST7735/ST7789 | 1.12.0 |

> **Important:** ESPAsyncWebServer is incompatible with ESP32 Core 4.0.0 (lwIP `tcp_alloc` assert at `server.begin()`). Use Core 3.x for the web dashboard to work.

## Build & Flash

```bash
arduino-cli compile --fqbn esp32:esp32:esp32:PartitionScheme=huge_app .
arduino-cli upload --fqbn esp32:esp32:esp32:PartitionScheme=huge_app -p /dev/ttyUSB0 .
```

Use `huge_app` partition scheme (3MB app space) — the default scheme only gives ~1.2MB and the firmware is ~1.25MB.

## Setup

1. Copy `secrets.example.h` → `secrets.h` and fill in your Wi-Fi credentials.
2. Copy `data/index.html`, `style.css`, `script.js` to the **root of the SD card**.
3. Compile and flash (see above).
4. Connect to the dashboard at `http://<device-ip>` or `http://mai-core.local`.

## Studio (`mai_studio.py`)

Run with: `python mai_studio.py --ip <device-ip>`

Features: image/GIF conversion, live mode preview, OTA firmware upload, decorations, per-file GIF speed.
