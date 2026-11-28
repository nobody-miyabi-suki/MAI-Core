#ifndef CONFIG_H
#define CONFIG_H

// =====================
// MAI CORE CONFIG
// =====================

#define MAI_NAME    "MAI Core"
#define MAI_VERSION "2.6-experimental"

// Temporary hardware profile: keep audio code available, but do not start it
// until the speaker/amplifier is available again.
#define MAI_ENABLE_AUDIO 0

// Menu capacity is per category (images, GIFs, and audio).
#define MEDIA_MENU_MAX_ITEMS 100
#define MEDIA_MENU_NAME_LEN 64
#define MEDIA_MENU_PATH_LEN 192

// AnimatedGIF Turbo mode trades additional heap for faster LZW decoding.
// It is enabled only when the runtime free-heap check passes.
#define MAI_ENABLE_GIF_TURBO 1
#define MAI_GIF_TURBO_MIN_FREE_HEAP (64UL * 1024UL)

// Dashboard GPIO. Change only if your board uses a different onboard LED pin.
#define STATUS_LED_PIN 2
#define STATUS_LED_ACTIVE_HIGH 1

// Maximum size accepted by the web uploader.
#define MAI_MAX_UPLOAD_BYTES (8UL * 1024UL * 1024UL)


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


// =====================
// AUDIO (mono, ESP32 DAC1)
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


// =====================
// FILE SYSTEM
// =====================


// =====================
// WIFI
// =====================

#define WIFI_SSID     "Nobody-M-suki"
#define WIFI_PASSWORD "m-daisuki"


// =====================
// MEDIA PATHS
// =====================

#define MEDIA_FOLDER "/media"

#define IMAGE_FOLDER "/media/images"
#define GIF_FOLDER   "/media/gifs"
#define AUDIO_FOLDER "/media/audio"


#endif
