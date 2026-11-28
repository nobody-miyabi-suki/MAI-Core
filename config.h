#ifndef CONFIG_H
#define CONFIG_H

// =====================
// MAI CORE CONFIG
// =====================

#define MAI_NAME    "MAI Core"
#define MAI_VERSION "2.5"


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

// The encoder is read by interrupt: one step per CLK rising edge.
// ROTARY_DEBOUNCE_US ignores contact bounce (microseconds). Lower it (e.g. 800)
// if fast turns skip steps; raise it (e.g. 4000) if one click gives 2 steps.
// Set ROTARY_REVERSED to 1 to flip the direction.
#define ROTARY_DEBOUNCE_US          2000
#define ROTARY_REVERSED             0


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
