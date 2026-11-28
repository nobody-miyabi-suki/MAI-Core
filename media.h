#ifndef MEDIA_H
#define MEDIA_H

#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include "config.h"

class Media
{
public:
    Media();

    void begin();
    bool showImage(const char* path);
    bool playGIF(const char* path);
    void update();
    void stop();

    bool isPlaying() const;
    bool isGIF() const;
    bool isLegacyAnimation() const;
    const char* currentPath() const;
    void getStatus(bool& playingOut, bool& gifOut, bool& legacyOut,
                   char* pathOut, size_t pathOutSize) const;

private:
    File legacyFile;
    bool playing;
    bool legacyAnimation;
    bool gifOpened;
    bool gifEndReached;
    bool gifTurboAllocated;
    bool gifInfiniteLoop;

    uint32_t legacyFrameCount;
    uint32_t legacyFrameIndex;
    unsigned long lastFrameTime;
    unsigned long frameDelay;
    int16_t gifLoopsRemaining;
    char activePath[MEDIA_MENU_PATH_LEN];

    bool drawLegacyFrame();
    bool decodeGIFFrame();
    void closePlayback();
};

extern Media media;

#endif
