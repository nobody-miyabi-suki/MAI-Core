#ifndef CONFIG_H
#define CONFIG_H

// =====================
// MAI CORE CONFIG
// =====================

#define MAI_NAME     "MAI Core"
#define MAI_VERSION  "2.6"
#define MAI_HOSTNAME "mai-core"      // reachable as http://mai-core.local


// =====================
// FEATURE SWITCHES
// =====================

// 1 = SD card WAV audio on GPIO25 (needs the amplifier + speaker). 0 = off:
// no audio code is compiled and GPIO25 is not touched.
#define MAI_ENABLE_AUDIO 0

// Live mode: the Studio can push raw RGB565 frames to the screen
// without saving them (drag / zoom / rotate preview on the real display).
#define MAI_LIVE_ENABLE 1

// OTA FIRMWARE UPDATE
// 1 = allow uploading a compiled .bin firmware from the dashboard.
// Safety check: the ESP32 image magic (0xE9) is verified before writing.
#define MAI_OTA_ENABLE 1

// Screen theme: 0 = dark purple, 1 = light pink
#define MAI_THEME 0


// =====================
// TFT CONFIG
// =====================

#define TFT_CS   13
#define TFT_DC   12
#define TFT_RST  33

#define TFT_WIDTH  128
#define TFT_HEIGHT 160


// =====================
// SD CONFIG
// =====================

#define SD_CS   14
#define SD_SCK  18
#define SD_MISO 27
#define SD_MOSI 26

// SD clock in Hz. Faster = smoother GIFs. If the card does not start, the firmware
// falls back to 10 MHz and then 4 MHz by itself. If you see "GIF FRAME READ ERROR"
// while playing, lower this (jumper wires are often unstable above 20 MHz).
#define SD_CLOCK_HZ 20000000


// =====================
// DISPLAY SPEED
// =====================

// TFT SPI clock in Hz. 0 = use the Adafruit library default. To try faster
// (27 MHz works on many ST7735 modules with short wires), set 27000000.
#define TFT_SPI_HZ 0

// Minimum milliseconds between GIF frames (40 = at most 25 frames per second).
// If the card/display cannot keep up, frames simply play back to back.
#define GIF_FRAME_DELAY 40


// =====================
// AUDIO (only used when MAI_ENABLE_AUDIO is 1)
// =====================

#define AUDIO_DAC_PIN 25          // DAC1, mono output to the amp "L" input
#define AUDIO_VOLUME_DEFAULT 40   // 0..100
#define AUDIO_FAST_DAC 1          // 1 = register write in the timer ISR (GPIO25 only)


// =====================
// ROTARY ENCODER
// =====================

#define ROTARY_CLK  32
#define ROTARY_DT   34
#define ROTARY_SW   5

// The encoder is read by interrupt: one step per CLK rising edge.
// ROTARY_DEBOUNCE_US ignores contact bounce (microseconds). Lower it (e.g. 800)
// if fast turns skip steps; raise it (e.g. 4000) if one click gives 2 steps.
// Set ROTARY_REVERSED to 1 to flip the direction.
#define ROTARY_DEBOUNCE_US          4000
#define ROTARY_REVERSED             0


// =====================
// LED (web dashboard switch). -1 = no LED.
// =====================

#define MAI_LED_PIN 2


// =====================
// MENU / MEDIA LIMITS
// =====================

// Maximum files shown per menu (images, GIFs, audio). Each uses 48 bytes of RAM.
#define MAX_MENU_ITEMS 300

// Default seconds per picture in the slideshow
#define SLIDESHOW_DEFAULT_SEC 6

// Picture shown at boot (ignored if the file does not exist)
#define BOOT_IMAGE "/media/images/miyabi.bin"


// =====================
// NTP CLOCK + WEATHER
// =====================
// Set to 1 to show real time/date on the CLOCK screen when Wi-Fi is up.
// Requires configTime + an NTP server (pool.ntp.org by default).
#define MAI_NTP_ENABLE 0

// Timezone string (POSIX TZ format). Example: "CET-1CEST,M3.5.0,M10.5.0/3"
// For UTC+3:30 (Iran) use: "IRST-3:30"
#define MAI_TIMEZONE "IRST-3:30"

// Open-Meteo weather (free, no API key). Set latitude/longitude for your city.
// Leave lat=0 to skip weather on the clock screen.
#define MAI_WEATHER_LAT 0
#define MAI_WEATHER_LON 0

// =====================
// SECRETS (Wi-Fi, hotspot, API token) live in secrets.h, which is not
// uploaded to git. See secrets.example.h.
// =====================

#if __has_include("secrets.h")
#include "secrets.h"
#endif

#ifndef WIFI_SSID
#define WIFI_SSID ""
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD ""
#endif
#ifndef AP_SSID
#define AP_SSID "MAI-Core"
#endif
#ifndef AP_PASSWORD
#define AP_PASSWORD ""            // empty or shorter than 8 characters = open hotspot
#endif
#ifndef MAI_API_TOKEN
#define MAI_API_TOKEN ""          // empty = no token needed
#endif


// =====================
// MEDIA PATHS
// =====================

#define MEDIA_FOLDER "/media"

#define IMAGE_FOLDER "/media/images"
#define GIF_FOLDER   "/media/gifs"
#define AUDIO_FOLDER "/media/audio"


#endif
