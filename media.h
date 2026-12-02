#ifndef MEDIA_H
#define MEDIA_H

#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include <freertos/semphr.h>

class Media
{
public:

    Media();

    void begin();

    bool showImage(const char* path);

    bool playGIF(const char* path);

    void update();

    void stop();

    bool isPlaying();

    // what is on the screen now ("" when nothing / stopped)
    const char* currentPath();
    bool currentIsGif();

    // -------------------------------------------------
    // LIVE MODE (draw a raw RGB565 frame without saving)
    // -------------------------------------------------
    bool showLiveFrame(const uint8_t* data, size_t len);

private:

    File mediaFile;

    bool playing;
    bool isGif;

    uint32_t fileSize;
    uint32_t frameSize;
    uint32_t frameCount;
    uint32_t currentFrame;

    unsigned long lastFrameTime;
    unsigned long frameDelay;
    // per-file GIF speed override (ms per frame, 0 = use GIF_FRAME_DELAY)
    uint32_t gifFrameMs;

    // speed statistics (printed to the serial monitor every 60 frames)
    uint32_t      statFrames;
    uint32_t      statReadUs;
    uint32_t      statDrawUs;
    unsigned long statStartMs;

    // -------------------------------------------------
    // IMAGE
    // -------------------------------------------------

    bool showImageImpl(const char* path);
    bool playGIFImpl(const char* path);

    char currentFile[96];
    bool currentGif;

    bool showNormalImage(File &file);

    bool showRotatedImage(File &file);

    // -------------------------------------------------
    // GIF
    // -------------------------------------------------

    bool loadNextFrame();

    void drawFrame(File &file);

    // -------------------------------------------------
    // HELPERS
    // -------------------------------------------------

    uint16_t read16(File &file);

    bool validImageSize(uint32_t size);

    void closeFile();
};

extern Media media;
extern SemaphoreHandle_t mediaMutex;

#endif
