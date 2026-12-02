#include "media.h"

#include <Arduino.h>
#include <SD.h>
#include <SPI.h>

#include "config.h"
#include "display.h"

// =====================================================
// CONSTANTS
// =====================================================

#define IMAGE_W 128
#define IMAGE_H 160

#define IMAGE_SIZE 40960

// 4 byte header + 160x128 RGB565
#define ROTATED_IMAGE_SIZE 40964

#define ROTATED_W 160
#define ROTATED_H 128

// RGB565
#define BYTES_PER_PIXEL 2

// GIF frame size
#define GIF_FRAME_SIZE 40960

// Minimum milliseconds between GIF frames (can be set in config.h)
#ifndef GIF_FRAME_DELAY
#define GIF_FRAME_DELAY 40
#endif

// Frames and pictures are read and drawn in blocks of this many lines
// (32 lines = 8 KB). One block = one SD read and one display window,
// instead of one of each per line.
#define CHUNK_LINES 32

static uint16_t chunkBuf[128 * CHUNK_LINES];

// Buffer must NOT be huge.
// This keeps RAM usage low.
#define LINE_BUFFER_PIXELS 128

// =====================================================
// GLOBAL
// =====================================================

Media media;
SemaphoreHandle_t mediaMutex;

// =====================================================
// CONSTRUCTOR
// =====================================================

Media::Media()
{
    playing = false;
    isGif = false;
    currentFile[0] = '\0';
    currentGif = false;

    fileSize = 0;
    frameSize = 0;
    frameCount = 0;
    currentFrame = 0;

    lastFrameTime = 0;
    frameDelay = GIF_FRAME_DELAY;
    gifFrameMs = 0;

    statFrames = 0;
    statReadUs = 0;
    statDrawUs = 0;
    statStartMs = 0;
}

// =====================================================
// BEGIN
// =====================================================

void Media::begin()
{
    Serial.println();
    Serial.println("====================");
    Serial.println("MEDIA INIT");
    Serial.println("====================");

    playing = false;

    mediaMutex = xSemaphoreCreateMutex();

    Serial.println("Media Ready");
}

// =====================================================
// CLOSE FILE
// =====================================================

void Media::closeFile()
{
    if (mediaFile)
    {
        mediaFile.close();
    }

    playing = false;
    isGif = false;

    fileSize = 0;
    frameSize = 0;
    frameCount = 0;
    currentFrame = 0;

    statFrames = 0;
    statReadUs = 0;
    statDrawUs = 0;
    statStartMs = millis();
}

// =====================================================
// STOP
// =====================================================

void Media::stop()
{
    if (playing)
    {
        Serial.println("Stopping media...");
    }

    closeFile();
    currentFile[0] = '\0';

    display.fill(ST77XX_BLACK);
}

// =====================================================
// IS PLAYING
// =====================================================

bool Media::isPlaying()
{
    return playing;
}

const char* Media::currentPath()
{
    return currentFile;
}

bool Media::currentIsGif()
{
    return currentGif;
}

// public wrappers: same behavior as before, plus remembering the current file

bool Media::showImage(const char* path)
{
    closeFile();                    // a GIF that is still playing must not draw over the picture
    bool ok = showImageImpl(path);
    if (ok && path) {
        strncpy(currentFile, path, sizeof(currentFile) - 1);
        currentFile[sizeof(currentFile) - 1] = '\0';
        currentGif = false;
    } else {
        currentFile[0] = '\0';
    }
    return ok;
}

bool Media::playGIF(const char* path)
{
    bool ok = playGIFImpl(path);
    if (ok && path) {
        strncpy(currentFile, path, sizeof(currentFile) - 1);
        currentFile[sizeof(currentFile) - 1] = '\0';
        currentGif = true;
    } else {
        currentFile[0] = '\0';
    }
    return ok;
}

// =====================================================
// READ 16 BIT
// =====================================================

uint16_t Media::read16(File &file)
{
    uint8_t low = file.read();
    uint8_t high = file.read();

    return ((uint16_t)high << 8) | low;
}

// =====================================================
// SHOW IMAGE
//
// RULE:
//
// 40960 = normal 128x160
//
// 40964 =
// [2 bytes width]
// [2 bytes height]
// [160x128 RGB565]
//
// => rotate to 128x160
// =====================================================

bool Media::showImageImpl(const char* path)
{
    Serial.println();
    Serial.println("====================");
    Serial.println("MEDIA IMAGE");
    Serial.println("====================");

    Serial.print("PATH: ");
    Serial.println(path);

    xSemaphoreTake(mediaMutex, portMAX_DELAY);
    File file = SD.open(path, FILE_READ);
    xSemaphoreGive(mediaMutex);

    if (!file)
    {
        Serial.println("IMAGE OPEN FAILED");
        return false;
    }

    size_t fileSize = file.size();

    Serial.print("FILE SIZE: ");
    Serial.println(fileSize);

    // =================================================
    // NORMAL IMAGE
    // 128 x 160 RGB565
    // 40960 bytes
    // =================================================

    if (fileSize == 40960)
    {
        Serial.println("FORMAT: 128x160");

        display.setRotation(0);
        display.fill(ST77XX_BLACK);

        static uint16_t line[128];

        for (int y = 0; y < 160; y++)
        {
            size_t readBytes =
                file.read(
                    (uint8_t*)line,
                    128 * 2
                );

            if (readBytes != 256)
            {
                Serial.println("IMAGE READ ERROR");
                file.close();
                return false;
            }

            display.pushImage(
                0,
                y,
                128,
                1,
                line
            );
        }

        file.close();

        Serial.println("IMAGE DISPLAYED");
        return true;
    }

    // =================================================
    // ROTATED IMAGE
    // 160 x 128 RGB565
    // 40964 bytes = 4-byte header + 40960
    // =================================================

    if (fileSize == 40964)
    {
        Serial.println("FORMAT: 160x128 HEADER IMAGE");
        Serial.println("ROTATING TO 128x160");

        uint8_t header[4];

        if (file.read(header, 4) != 4)
        {
            Serial.println("HEADER READ FAILED");
            file.close();
            return false;
        }

        uint16_t headerWidth =
            header[0] |
            ((uint16_t)header[1] << 8);

        uint16_t headerHeight =
            header[2] |
            ((uint16_t)header[3] << 8);

        Serial.print("HEADER WIDTH: ");
        Serial.println(headerWidth);

        Serial.print("HEADER HEIGHT: ");
        Serial.println(headerHeight);

        if (
            headerWidth != 160 ||
            headerHeight != 128
        )
        {
            Serial.println("INVALID ROTATED HEADER");
            file.close();
            return false;
        }

        display.setRotation(0);
        display.fill(ST77XX_BLACK);

        // -------------------------------------------------
        // 160 x 128 source
        // 128 x 160 destination
        //
        // Rotate 90 degrees clockwise:
        //
        // destination X = 127 - source Y
        // destination Y = source X
        // -------------------------------------------------

        static uint16_t sourceLine[160];

        for (int sourceY = 0;
             sourceY < 128;
             sourceY++)
        {
            size_t readBytes =
                file.read(
                    (uint8_t*)sourceLine,
                    160 * 2
                );

            if (readBytes != 320)
            {
                Serial.println("ROTATED IMAGE READ ERROR");
                file.close();
                return false;
            }

            for (int sourceX = 0;
                 sourceX < 160;
                 sourceX++)
            {
                uint16_t pixel =
                    sourceLine[sourceX];

                int destX =
                    127 - sourceY;

                int destY =
                    sourceX;

                display.drawPixel(
                    destX,
                    destY,
                    pixel
                );
            }
        }

        file.close();

        Serial.println("ROTATED IMAGE DISPLAYED");
        return true;
    }

    Serial.println("UNKNOWN IMAGE FORMAT");

    file.close();
    return false;
}

// =====================================================
// NORMAL IMAGE
//
// 40960 bytes
// 128 x 160 x 2
// =====================================================

bool Media::showNormalImage(File &file)
{
    if (!file)
    {
        return false;
    }

    if (file.size() != IMAGE_SIZE)
    {
        return false;
    }

    // -----------------------------------------------
    // Always start at beginning
    // -----------------------------------------------

    file.seek(0);

    display.fill(ST77XX_BLACK);

    // -----------------------------------------------
    // Line buffer
    // -----------------------------------------------

    for (int y = 0; y < IMAGE_H; y += CHUNK_LINES)
    {
        int lines = (IMAGE_H - y < CHUNK_LINES) ? (IMAGE_H - y) : CHUNK_LINES;
        size_t want = (size_t)lines * IMAGE_W * 2;

        // the converted files are already MSB first (bigEndian in pushImage)
        if (file.read((uint8_t*)chunkBuf, want) != want)
        {
            Serial.println("IMAGE READ ERROR");
            return false;
        }

        display.pushImage(0, y, IMAGE_W, lines, chunkBuf);
    }

    Serial.println("NORMAL IMAGE DISPLAYED");

    return true;
}

// =====================================================
// ROTATED IMAGE
//
// FILE:
//
// 2 bytes = width
// 2 bytes = height
// 160x128 RGB565
//
// TOTAL = 40964
//
// We read source as 160x128 and rotate
// clockwise into 128x160.
//
// Destination:
//
// dstX = sourceY
// dstY = 127 - sourceX
// =====================================================

bool Media::showRotatedImage(File &file)
{
    if (!file)
    {
        return false;
    }

    if (file.size() != ROTATED_IMAGE_SIZE)
    {
        return false;
    }

    file.seek(0);

    // -------------------------------------------------
    // HEADER
    // -------------------------------------------------

    uint16_t sourceW =
        read16(file);

    uint16_t sourceH =
        read16(file);

    Serial.print("HEADER WIDTH: ");
    Serial.println(sourceW);

    Serial.print("HEADER HEIGHT: ");
    Serial.println(sourceH);

    // -------------------------------------------------
    // Validate header
    // -------------------------------------------------

    if (
        sourceW != 160 ||
        sourceH != 128
    )
    {
        Serial.println("INVALID ROTATED HEADER");
        return false;
    }

    // -------------------------------------------------
    // Buffer for one source line
    // -------------------------------------------------

    uint16_t sourceLine[160];

    // -------------------------------------------------
    // We cannot simply setRotation() here because
    // that would change the whole TFT orientation.
    //
    // Instead we physically remap each pixel.
    // -------------------------------------------------

    display.fill(ST77XX_BLACK);

    for (int sy = 0; sy < 128; sy++)
    {
        size_t bytesRead =
            file.read(
                (uint8_t*)sourceLine,
                160 * 2
            );

        if (bytesRead != 160 * 2)
        {
            Serial.println("ROTATED IMAGE READ ERROR");
            return false;
        }

        for (int sx = 0; sx < 160; sx++)
        {
            uint16_t color =
                sourceLine[sx];

            int dx =
                sy;

            int dy =
                127 - sx;

            // ---------------------------------------
            // After rotation:
            //
            // source 160x128
            // becomes
            // 128x160
            //
            // However, the destination coordinate
            // must stay inside 128x160.
            // ---------------------------------------

            if (
                dx >= 0 &&
                dx < 128 &&
                dy >= 0 &&
                dy < 160
            )
            {
                display.drawPixel(
                    dx,
                    dy,
                    color
                );
            }
        }
    }

    Serial.println("ROTATED IMAGE DISPLAYED");

    return true;
}

// =====================================================
// PLAY GIF
//
// GIF BIN FORMAT:
//
// frame1 = 40960 bytes
// frame2 = 40960 bytes
// frame3 = 40960 bytes
// ...
//
// IMPORTANT:
// GIF files are NOT interpreted using the 40964
// image-header rule.
//
// Every GIF frame remains 128x160.
// =====================================================

bool Media::playGIFImpl(const char* path)
{
    if (!path)
    {
        return false;
    }

    closeFile();

    Serial.println();
    Serial.println("====================");
    Serial.println("MEDIA GIF");
    Serial.println("====================");

    Serial.print("PATH: ");
    Serial.println(path);

    // -------------------------------------------------
    // OPEN
    // -------------------------------------------------

    xSemaphoreTake(mediaMutex, portMAX_DELAY);
    mediaFile =
        SD.open(
            path,
            FILE_READ
        );
    xSemaphoreGive(mediaMutex);

    if (!mediaFile)
    {
        Serial.println("GIF OPEN FAILED");
        return false;
    }

    fileSize =
        mediaFile.size();

    Serial.print("GIF SIZE: ");
    Serial.println(fileSize);

    // -------------------------------------------------
    // GIF MUST BE MULTIPLE OF 40960
    // -------------------------------------------------

    if (
        fileSize < GIF_FRAME_SIZE ||
        (fileSize % GIF_FRAME_SIZE) != 0
    )
    {
        Serial.println("INVALID GIF BIN");

        mediaFile.close();

        return false;
    }

    // -------------------------------------------------
    // FRAME COUNT
    // -------------------------------------------------

    frameSize =
        GIF_FRAME_SIZE;

    frameCount =
        fileSize /
        frameSize;

    currentFrame = 0;

    frameDelay =
        GIF_FRAME_DELAY;
    gifFrameMs =
        0;

    // ---- per-file GIF speed from sidecar .meta file ----
    String metaPath =
        String(path) + ".meta";

    xSemaphoreTake(mediaMutex, portMAX_DELAY);
    File metaFile =
        SD.open(metaPath, FILE_READ);
    xSemaphoreGive(mediaMutex);
    if (metaFile) {
        String meta =
            metaFile.readString();
        metaFile.close();
        meta.trim();
        int eq =
            meta.indexOf("frameMs=");
        if (eq >= 0) {
            String val =
                meta.substring(eq + 8);
            val.trim();
            int comma =
                val.indexOf(',');
            if (comma >= 0) val =
                val.substring(0, comma);
            uint32_t ms =
                (uint32_t)val.toInt();
            if (ms > 0 && ms <= 5000) {
                gifFrameMs =
                    ms;
                frameDelay =
                    ms;
                Serial.printf("GIF per-file speed: %u ms/frame\r\n", ms);
            }
        }
    }

    lastFrameTime =
        0;

    isGif = true;
    playing = true;

    Serial.print("FRAME SIZE: ");
    Serial.println(frameSize);

    Serial.print("FRAME COUNT: ");
    Serial.println(frameCount);

    // -------------------------------------------------
    // DISPLAY FIRST FRAME IMMEDIATELY
    // -------------------------------------------------

    if (!loadNextFrame())
    {
        closeFile();
        return false;
    }

    lastFrameTime =
        millis();

    Serial.println("GIF PLAYING");

    return true;
}

// =====================================================
// LOAD NEXT GIF FRAME
// =====================================================

bool Media::loadNextFrame()
{
    if (!mediaFile)
    {
        return false;
    }

    if (currentFrame >= frameCount)
    {
        currentFrame = 0;
    }

    uint32_t offset =
        currentFrame *
        frameSize;

    if (!mediaFile.seek(offset))
    {
        Serial.println("GIF SEEK FAILED");
        return false;
    }

    drawFrame(mediaFile);

    currentFrame++;

    if (currentFrame >= frameCount)
    {
        currentFrame = 0;
    }

    return true;
}

// =====================================================
// DRAW GIF FRAME
//
// 128x160 RGB565
// 40960 bytes
// =====================================================

void Media::drawFrame(File &file)
{
    uint32_t readUs = 0;
    uint32_t drawUs = 0;

    for (int y = 0; y < IMAGE_H; y += CHUNK_LINES)
    {
        int lines = (IMAGE_H - y < CHUNK_LINES) ? (IMAGE_H - y) : CHUNK_LINES;
        size_t want = (size_t)lines * IMAGE_W * 2;

        uint32_t t0 = micros();
        size_t got = file.read((uint8_t*)chunkBuf, want);
        uint32_t t1 = micros();

        if (got != want)
        {
            Serial.println("GIF FRAME READ ERROR (lower SD_CLOCK_HZ in config.h)");
            return;
        }

        display.pushImage(0, y, IMAGE_W, lines, chunkBuf);
        uint32_t t2 = micros();

        readUs += t1 - t0;
        drawUs += t2 - t1;
    }

    statReadUs += readUs;
    statDrawUs += drawUs;
    statFrames++;

    if (statFrames >= 60)
    {
        unsigned long ms = millis() - statStartMs;

        Serial.printf(
            "GIF: %.1f fps  (SD read %lu ms + draw %lu ms per frame)\n",
            statFrames * 1000.0f / (ms ? ms : 1),
            (unsigned long)(statReadUs / statFrames / 1000),
            (unsigned long)(statDrawUs / statFrames / 1000)
        );

        statFrames = 0;
        statReadUs = 0;
        statDrawUs = 0;
        statStartMs = millis();
    }
}

// =====================================================
// SHOW LIVE FRAME
//
// Draws a raw 128x160 RGB565 frame to the screen immediately,
// without saving anything to the SD card. Used by the Studio's
// live mode (drag / zoom / rotate preview on the real display).
// =====================================================

bool Media::showLiveFrame(const uint8_t* data, size_t len)
{
    if (!data || len < IMAGE_SIZE)
    {
        return false;
    }

    xSemaphoreTake(mediaMutex, portMAX_DELAY);
    closeFile();

    Serial.println();
    Serial.println("====================");
    Serial.println("MEDIA LIVE FRAME");
    Serial.println("====================");

    display.setRotation(0);
    display.fill(ST77XX_BLACK);

    for (int y = 0; y < IMAGE_H; y += CHUNK_LINES)
    {
        int lines =
            (IMAGE_H - y < CHUNK_LINES) ? (IMAGE_H - y) : CHUNK_LINES;
        size_t want =
            (size_t)lines * IMAGE_W * 2;
        uint16_t* linePtr =
            (uint16_t*)(data + (size_t)y * IMAGE_W * 2);
        display.pushImage(0, y, IMAGE_W, lines, linePtr);
    }

    strncpy(currentFile, "<live>", sizeof(currentFile) - 1);
    currentFile[sizeof(currentFile) - 1] = '\0';
    currentGif = false;
    playing = false;

    Serial.println("LIVE FRAME DRAWN");
    xSemaphoreGive(mediaMutex);
    return true;
}

// =====================================================
// UPDATE
// =====================================================

void Media::update()
{
    if (!playing)
    {
        return;
    }

    if (!isGif)
    {
        return;
    }

    unsigned long now =
        millis();

    unsigned long delay =
        gifFrameMs ? gifFrameMs : frameDelay;
    if (
        now -
        lastFrameTime <
        delay
    )
    {
        return;
    }

    lastFrameTime =
        now;

    loadNextFrame();
}
