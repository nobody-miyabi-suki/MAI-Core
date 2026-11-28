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
 ├── Audio web API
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
| **v2.5** | **Beta / Development** |

---

## Project Structure

```text
MAI-Core/
│
├── Mai-Core-V2.5.ino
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
* SPIFFS support

### Installation

1. Clone the repository.

```bash
git clone https://github.com/nobody-miyabi-suki/MAI-Core.git
```

2. Open the project in Arduino IDE.

3. Install the required libraries.

4. Select the correct ESP32 board.

5. Configure the hardware pins.

6. Upload the firmware.

7. Upload the contents of `data/` to SPIFFS.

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

**Current Beta:** `v2.5`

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
