#ifndef AUDIO_H
#define AUDIO_H

#include <Arduino.h>
#include "config.h"

#if MAI_ENABLE_AUDIO

// MAI Core audio: streams 8/16-bit PCM WAV files from the SD card to the
// ESP32 DAC1 (GPIO25). A hardware timer sends one sample per tick, and
// update() keeps a ring buffer filled from the card.
//
// Threading: play(), stop() and update() must be called from loop() context.
// From other tasks (web API) use requestPlay() / requestStop().

class Audio
{
public:
    Audio();

    void begin();
    void update();                          // call from loop()

    bool play(const char* path);            // loop() context only
    void stop();                            // loop() context only

    void requestPlay(const char* path);     // safe from any task
    void requestStop();                     // safe from any task

    bool isPlaying();

    void setVolume(uint8_t percent);        // 0..100
    uint8_t volume();

    uint8_t progress();                     // 0..100
    uint32_t underruns();
    uint32_t sampleRate();

    const char* currentPath();
    const char* currentName();              // file name without folder
};

extern Audio audio;

#endif  // MAI_ENABLE_AUDIO

#endif
