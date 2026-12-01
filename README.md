# MAI Core

<p align="center">
  <img src="docs/images/menu-tft.jpg" alt="MAI Core TFT Menu" width="500">
</p>

<p align="center">
  <b>A custom ESP32-based personal core system.</b><br>
  TFT UI • Media System • Wi-Fi • Web Dashboard • Hardware Control
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Version-v1.0-blue?style=for-the-badge">
  <img src="https://img.shields.io/badge/Platform-ESP32-orange?style=for-the-badge">
  <img src="https://img.shields.io/badge/Display-ST7735-purple?style=for-the-badge">
  <img src="https://img.shields.io/github/last-commit/nobody-miyabi-suki/MAI-Core?style=for-the-badge">
</p>

---

## About

**MAI Core** is a personal embedded-system project built around an **ESP32**.

It started as a simple TFT and media experiment and gradually evolved into a more complete system with a custom interface, Wi-Fi connectivity, SPIFFS storage, a web dashboard, hardware controls, and an expanding software architecture.

This repository contains the development of MAI Core across its major versions.

> **The first official public release is MAI Core v1.0.**

---

## Features

### Hardware

* ESP32 Dev Module
* ST7735 128×160 TFT display
* Rotary encoder
* SD storage
* GPIO-controlled hardware

### Software

* Custom ESP32 firmware
* SPIFFS-based storage
* Image playback
* GIF/media playback
* Wi-Fi Station mode
* Wi-Fi Access Point mode
* Embedded web dashboard
* System information API
* File manager
* File upload
* File deletion
* Remote LED control
* Remote restart
* Boot / initialization screen
* Custom TFT interface

---

## Hardware

### TFT Display--- Mai Ai is on testing...
its Work with local llm on Ollama 

<p align="center">
  <img src="docs/images/menu-tft.jpg" alt="MAI Core TFT Menu" width="450" height="600">
</p>

### Rotary Encoder

<p align="center">
  <img src="docs/images/Rotary.jpg" alt="MAI Core Rotary Encoder" width="450" height="600">
</p>

### SD Storage

<p align="center">
  <img src="docs/images/SD.jpg" alt="MAI Core SD Storage" width="450" height="600">
</p>

---

## V1.0

### MAI Core v1.0 — First Official Release

The first version of MAI Core established the foundation of the entire project.

### Included in v1.0

* ESP32 firmware
* ST7735 TFT initialization
* Basic boot screen
* SPIFFS media system
* Image playback
* GIF playback
* Wi-Fi connectivity
* Access Point mode
* Web dashboard
* System API
* Network API
* Media control API
* File listing API
* File upload API
* File deletion API
* LED control API
* Remote restart API

### V1.0 Architecture

```text
                    MAI CORE
                       │
                     ESP32
                       │
        ┌──────────────┼──────────────┐
        │              │              │
       TFT           SPIFFS          Wi-Fi
        │              │              │
    UI / Media     Web Files       Dashboard
        │              │              │
        └──────────────┼──────────────┘
                       │
                    HTTP API
                       │
        ┌──────────────┼──────────────┐
        │              │              │
      System         Files          Media
        │              │              │
      Network       Upload/Delete    Play
```

---

## V2.6 — Big lists, slideshow, new web dashboard

V2.6 turns the audio support of v2.5 into an optional feature (it is **off** by
default, nothing touches GPIO25 and no amplifier is needed) and adds a lot more.

### What is new

* **Audio switch.** `MAI_ENABLE_AUDIO` in `config.h` (0 = off, 1 = on). With it off, the
  audio code is not compiled and the AUDIO menu entry and API return a clear "disabled" message.
* **Many more files.** Each menu holds up to `MAX_MENU_ITEMS` (300) images, GIFs or WAVs,
  sorted alphabetically, with a counter (`48/120`), a scroll bar, and fast scrolling when you
  turn the encoder quickly.
* **Slideshow.** The SLIDES menu entry shows every image in turn (`SLIDESHOW_DEFAULT_SEC`
  seconds each). Turn the encoder for the next / previous picture, click to leave. The web
  dashboard can start image or GIF slideshows with any interval and shuffle.
* **INFO screen.** Shows the Wi-Fi address, the hotspot address, the network and signal,
  SD card usage, free memory, uptime and version, so you never have to scan for the IP.
* **Dark purple theme** on the TFT and the web dashboard. The old pink theme is still there:
  set `MAI_THEME 1` in `config.h`.
* **mDNS.** Open `http://mai-core.local` (needs mDNS support on your PC, for example
  avahi + nss-mdns on Linux). Wi-Fi also reconnects by itself after a drop.
* **Secrets moved out of the code.** Wi-Fi, hotspot and token settings live in `secrets.h`
  (ignored by git). Copy `secrets.example.h` to `secrets.h` and fill it in. Change the
  passwords that used to be in the repository.
* **No partition file needed.** `partitions.csv` was removed. If the sketch is too big for
  the default partition scheme, choose a larger app partition (for example `min_spiffs`) in the board options.

### GIF and picture speed

GIFs and pictures are now read from the SD card and drawn in 32-line blocks (a few large
transfers per frame) instead of one line at a time, and the SD card runs at `SD_CLOCK_HZ`
(20 MHz, with an automatic fallback to 10 and 4 MHz at boot). While a GIF plays, the serial
monitor prints a line every 60 frames:

```text
GIF: 18.4 fps  (SD read 21 ms + draw 29 ms per frame)
```

Use it to tune `config.h`: if the SD read time is high, raise `SD_CLOCK_HZ`; if the draw time
is high, try `TFT_SPI_HZ 27000000`. If you see `GIF FRAME READ ERROR` or a garbled picture, go
back down: jumper wires are often unstable at high clocks. `GIF_FRAME_DELAY` sets the fastest
allowed frame rate (40 ms = 25 fps).

### Web dashboard

Copy `data/index.html`, `data/style.css` and `data/script.js` to the **root of the SD card**.

* Live status: uptime, memory, Wi-Fi, SD usage.
* Now showing, stop, slideshow controls.
* File manager for images, GIFs (and audio): search, preview, show on the device, download,
  rename, delete.
* Upload by drag and drop. Pictures (png, jpg, webp, bmp) and GIFs are converted for the
  screen in the browser (GIF conversion needs Chrome or Edge); ready-made `.bin` files and `.wav` are sent as they are.
* LED switch, restart, and an optional API token.

### API

| Endpoint | Description |
| -------- | ----------- |
| `GET /api/status` | Everything at once: system, memory, Wi-Fi, SD, screen, media, slideshow, features |
| `GET /api/files?folder=images\|gifs\|audio\|root&offset=0&limit=100&q=text` | Paged file list with a total |
| `GET /api/delete?file=/media/...` | Delete a file (not while it is shown) |
| `GET /api/rename?from=/media/...&to=NewName` | Rename a file (extension is kept) |
| `GET /api/media/play?file=/media/images/x.bin` | Show an image or play a GIF on the device |
| `GET /api/media/stop` | Stop and return to the menu |
| `GET /api/media/status` | What is on the screen |
| `GET /api/slideshow/start?type=images\|gifs&interval=6&shuffle=1` | Start a slideshow |
| `GET /api/slideshow/stop` | Stop it |
| `GET /api/led?state=on\|off\|toggle` | LED on `MAI_LED_PIN` |
| `GET /api/restart` | Restart the device |
| `POST /api/upload` | Upload `.bin` (images, GIFs) or `.wav` (audio), checked and saved safely |
| `GET /api/audio/play\|stop\|volume\|status` | Audio (needs `MAI_ENABLE_AUDIO 1`) |

Every answer is JSON with `"ok": true` or `"ok": false` and an `"error"` message. Commands that
change something are queued to the main loop, so they never fight with the screen or the SD card.
If you set `MAI_API_TOKEN` in `secrets.h`, send it as the `X-Token` header (or `?token=`) for every command that changes something (upload, delete, rename, play, stop, slideshow, LED, restart). Read-only endpoints such as `/api/status` and `/api/files` stay open.

### Building with arduino-cli

The sketch folder must be named like the `.ino` file (`Mai-Core-V2.6`).

```bash
arduino-cli compile --fqbn esp32:esp32:esp32 Mai-Core-V2.6
arduino-cli upload  --fqbn esp32:esp32:esp32 -p /dev/ttyUSB0 Mai-Core-V2.6
```

Needed libraries: Adafruit GFX, Adafruit ST7735 and ST7789, ESP Async WebServer and Async TCP.

---

## V2.5 — Audio

V2.5 adds mono audio playback from the SD card through the ESP32's built-in
DAC. To free GPIO25 for the DAC, the shared SPI clock (TFT + SD) moved to GPIO18.

### Pin changes

| Signal                  | Old GPIO | New GPIO |
| ----------------------- | -------- | -------- |
| SPI SCK (TFT + SD)      | 25       | **18**   |
| SPI MISO                | 27       | 27       |
| SPI MOSI                | 26       | 26       |
| SD CS                   | 14       | 14       |
| TFT CS                  | 13       | 13       |
| Audio DAC (mono)        | —        | **25**   |

Only one physical SPI wire moves: GPIO25 → GPIO18. Pins are defined once, in `config.h`.

### Audio wiring

```text
ESP32 GPIO25 ──► ZX-104 L (input)
ESP32 GND    ──► ZX-104 G (input ground)
ESP32 5V/VIN ──► ZX-104 power +      (check your board's supply range)
ESP32 GND    ──► ZX-104 power −
ZX-104 L+ / L− ─► speaker            (never connect L− to ESP32 GND)
```

Leave the R input unused and keep the amp volume low for a small speaker.

### Audio files

Put WAV files in `/media/audio` on the SD card (PCM, 8/16-bit, mono/stereo;
8-bit mono 16 kHz is the smallest and cleanest). The menu entry **AUDIO** lists
them; turning the encoder changes the volume while a track plays, SW stops it.

### Theme and controls

V2.5 uses a light pink "sakura" theme: rounded cards, a scalloped header,
heart and sparkle details, and cute icons. The rotary encoder is read by
interrupt, so turning it stays reliable while the display redraws or the SD
card is being read. If fast turns skip steps, lower `ROTARY_DEBOUNCE_US` in
`config.h`; if one click gives two steps, raise it. Set `ROTARY_REVERSED` to 1
to flip the direction.

### Audio API

| Endpoint                          | Description                      |
| --------------------------------- | -------------------------------- |
| `/api/audio/play?file=/media/audio/x.wav` | Start a track            |
| `/api/audio/stop`                 | Stop playback                    |
| `/api/audio/volume?value=0..100`  | Set volume                       |
| `/api/audio/status`               | Playing state, volume, progress  |

`/api/files` also lists WAV files in `/media/audio` with type `audio`.

### Uploading music

`POST /api/upload` (multipart form, field `file`) stores `.wav` files in
`/media/audio` automatically. Other files still default to `/media/images`, or
you can pass a `folder` field (it must start with `/media/`; the audio folder
accepts `.wav` only). The dashboard upload button uses this, and audio files
show up in the media list with Play and Stop Audio buttons. Stop playback before
uploading a large file, since uploads and playback share the SD card.

---

## Project Evolution

MAI Core has evolved through several major versions:

```text
v1.0
 │
 ├── ESP32 + TFT
 ├── Boot System
 ├── Media Player
 ├── SPIFFS
 └── Web Dashboard
      │
      ▼
v2.0
      │
      ▼
v2.1
      │
      ▼
v2.2
 ├── Rotary UI
 ├── Menu System
 ├── Media Navigation
 └── Additional Screens
      │
      ▼
v2.3
 └── Latest Stable
      │
      ▼
v2.4
 └── Superseded by v2.5
      │
      ▼
v2.5
 ├── SPI clock moved to GPIO18
 ├── Audio module (GPIO25 DAC)
 ├── WAV playback from SD
 ├── Audio menu + screen
 └── Audio web API
      │
      ▼
v2.6
 ├── Audio is optional (off by default)
 ├── 300 files per menu, sorted
 ├── Slideshow + INFO screen
 ├── Dark purple theme
 ├── New web dashboard + API
 └── Beta / Development
```

### Version Status

| Version  | Status                 |
| -------- | ---------------------- |
| **v1.0** | Stable                 |
| **v2.0** | Stable                 |
| **v2.1** | Stable                 |
| **v2.2** | Stable                 |
| **v2.3** | **Latest Stable**      |
| **v2.4** | Superseded by v2.5     |
| **v2.5** | Superseded by v2.6     |
| **v2.6** | **Beta / Development** |

---

## Project Structure

```text
MAI-Core/
│
├── Mai-Core-V2.6.ino
├── config.h
├── secrets.example.h      (copy to secrets.h)
├── audio.cpp / audio.h
├── display.cpp / display.h
├── media.cpp / media.h
├── mai_api.cpp / mai_api.h
├── mai_network.cpp / mai_network.h
├── rotary_menu.cpp / rotary_menu.h
├── storage.cpp / storage.h
├── system.cpp / system.h
├── README.md
├── .gitignore
│
├── data/
│   ├── index.html
│   ├── style.css
│   └── script.js
│
└── docs/
    └── images/
        ├── Rotary.jpg
        ├── SD.jpg
        └── menu-tft.jpg
```

---

## Getting Started

### Requirements

* ESP32 board
* Arduino IDE
* ST7735-compatible TFT display
* Required ESP32 / Arduino libraries
* An SD card (FAT32) for media and the dashboard files

### Installation

1. Clone the repository.

```bash
git clone https://github.com/nobody-miyabi-suki/MAI-Core.git
```

2. Open the project in Arduino IDE.

3. Install the required libraries and copy `secrets.example.h` to `secrets.h`.

4. Select the correct ESP32 board.

5. Configure the hardware pins.

6. Upload the firmware.

7. Copy the contents of `data/` to the root of the SD card (the dashboard is served from there).

8. Connect the TFT and other hardware.

9. Power on MAI Core.

---

## Development

MAI Core is an actively evolving personal project.

The architecture and hardware are expected to change between major versions as new ideas and components are introduced.

The current development path is:

```text
v1.0
  ↓
v2.0
  ↓
v2.1
  ↓
v2.2
  ↓
v2.3 Stable
  ↓
v2.4
  ↓
v2.5 Beta
```

---

## Roadmap

Future development may include:

* More advanced TFT UI
* Improved menu navigation
* Expanded hardware support
* Better media management
* System monitoring
* More modular firmware
* AI integration
* Additional sensors and peripherals
* More advanced web control
* Expanded MAI Core architecture

---

## Repository

**GitHub:**
https://github.com/nobody-miyabi-suki/MAI-Core

**Latest Stable:** `v2.3`

**Current Beta:** `v2.6`

---

## License

## License

MAI-Core is licensed under the **MIT License**.

You are free to use, copy, modify, merge, publish, distribute, sublicense, and sell copies of the software, subject to the conditions of the MIT License.

See the [LICENSE](LICENSE) file for the full license text.


---

<p align="center">
  Built with ESP32, Arduino, hardware experiments, and a lot of debugging.
</p>

<p align="center">
  <b>MAI Core — from a simple ESP32 prototype to a personal core system.</b>
</p>
