#include "media.h"

#include <Arduino.h>
#include <AnimatedGIF.h>
#include <SD.h>
#include <SPI.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "display.h"
#include "storage.h"

namespace {
constexpr uint16_t MEDIA_DISPLAY_WIDTH = TFT_WIDTH;
constexpr uint16_t MEDIA_DISPLAY_HEIGHT = TFT_HEIGHT;
constexpr uint32_t FRAME_BYTES = (uint32_t)MEDIA_DISPLAY_WIDTH * MEDIA_DISPLAY_HEIGHT * 2U;
constexpr uint32_t LEGACY_FRAME_DELAY_MS = 40;
constexpr uint32_t MIN_GIF_DELAY_MS = 20;

// One RGB565 canvas is reused for still images, legacy animations and decoded GIFs.
// Allocate it from the heap: a 40 KiB global array can overflow the ESP32 DRAM
// linker region before the firmware even starts.
static uint16_t* displayFrame = nullptr;

static bool ensureDisplayFrame()
{
    if (displayFrame != nullptr) return true;
    displayFrame = static_cast<uint16_t*>(malloc(FRAME_BYTES));
    if (displayFrame == nullptr) {
        Serial.printf("[Media] Framebuffer allocation failed (%lu bytes, free heap: %lu)\\n",
                      (unsigned long)FRAME_BYTES,
                      (unsigned long)ESP.getFreeHeap());
        return false;
    }
    memset(displayFrame, 0, FRAME_BYTES);
    Serial.printf("[Media] Framebuffer allocated (%lu bytes, free heap: %lu)\\n",
                  (unsigned long)FRAME_BYTES,
                  (unsigned long)ESP.getFreeHeap());
    return true;
}
static AnimatedGIF gifDecoder;
static bool gifDecoderInitialized = false;
static File gifSourceFile;
static bool gifIoFailed = false;
static portMUX_TYPE mediaStatusMux = portMUX_INITIALIZER_UNLOCKED;

struct GifRenderContext {
    uint16_t* destination;
    int16_t xOffset;
    int16_t yOffset;
    bool frameActive;
    bool failed;
    int16_t dirtyX0;
    int16_t dirtyY0;
    int16_t dirtyX1;
    int16_t dirtyY1;
    int16_t previousX;
    int16_t previousY;
    int16_t previousWidth;
    int16_t previousHeight;
    uint8_t previousDisposal;
    uint16_t previousBackground;
    uint16_t logicalBackgroundColor;
    bool logicalBackgroundValid;
    uint16_t* restorePixels;
    size_t restoreCapacity;
    bool previousRestoreValid;
};
static GifRenderContext gifRenderContext = {};

static void resetGifRenderState(int16_t xOffset, int16_t yOffset, bool clearCanvas)
{
    gifRenderContext.destination = displayFrame;
    if (displayFrame == nullptr) {
        gifRenderContext.failed = true;
        return;
    }
    gifRenderContext.xOffset = xOffset;
    gifRenderContext.yOffset = yOffset;
    gifRenderContext.frameActive = false;
    gifRenderContext.failed = false;
    gifRenderContext.dirtyX0 = MEDIA_DISPLAY_WIDTH;
    gifRenderContext.dirtyY0 = MEDIA_DISPLAY_HEIGHT;
    gifRenderContext.dirtyX1 = 0;
    gifRenderContext.dirtyY1 = 0;
    gifRenderContext.previousX = 0;
    gifRenderContext.previousY = 0;
    gifRenderContext.previousWidth = 0;
    gifRenderContext.previousHeight = 0;
    gifRenderContext.previousDisposal = 0;
    gifRenderContext.previousBackground = ST77XX_BLACK;
    gifRenderContext.logicalBackgroundColor = ST77XX_BLACK;
    gifRenderContext.logicalBackgroundValid = false;
    gifRenderContext.previousRestoreValid = false;
    if (clearCanvas) {
        memset(displayFrame, 0, FRAME_BYTES);
        display.fill(ST77XX_BLACK);
    }
}

static void freeGifRestoreBuffer()
{
    free(gifRenderContext.restorePixels);
    gifRenderContext.restorePixels = nullptr;
    gifRenderContext.restoreCapacity = 0;
    gifRenderContext.previousRestoreValid = false;
}

static bool reserveGifRestoreBuffer(size_t pixels)
{
    if (pixels <= gifRenderContext.restoreCapacity) return true;
    if (pixels > (SIZE_MAX / sizeof(uint16_t))) return false;
    void* resized = realloc(gifRenderContext.restorePixels, pixels * sizeof(uint16_t));
    if (resized == nullptr) return false;
    gifRenderContext.restorePixels = static_cast<uint16_t*>(resized);
    gifRenderContext.restoreCapacity = pixels;
    return true;
}

static void includeDirtyRect(GifRenderContext* context, int x, int y, int width, int height)
{
    if (context == nullptr || width <= 0 || height <= 0) return;
    const int x0 = (x < 0) ? 0 : x;
    const int y0 = (y < 0) ? 0 : y;
    const int x1 = (x + width > MEDIA_DISPLAY_WIDTH) ? MEDIA_DISPLAY_WIDTH : x + width;
    const int y1 = (y + height > MEDIA_DISPLAY_HEIGHT) ? MEDIA_DISPLAY_HEIGHT : y + height;
    if (x0 >= x1 || y0 >= y1) return;
    if (x0 < context->dirtyX0) context->dirtyX0 = x0;
    if (y0 < context->dirtyY0) context->dirtyY0 = y0;
    if (x1 > context->dirtyX1) context->dirtyX1 = x1;
    if (y1 > context->dirtyY1) context->dirtyY1 = y1;
}

static void restorePreviousGifFrame(GifRenderContext* context)
{
    if (context == nullptr) return;
    const int x0 = context->previousX;
    const int y0 = context->previousY;
    const int width = context->previousWidth;
    const int height = context->previousHeight;
    if (width <= 0 || height <= 0) return;

    if (context->previousDisposal == 2) {
        for (int row = 0; row < height; ++row) {
            uint16_t* line = context->destination + (y0 + row) * MEDIA_DISPLAY_WIDTH + x0;
            for (int column = 0; column < width; ++column) {
                line[column] = context->previousBackground;
            }
        }
        includeDirtyRect(context, x0, y0, width, height);
    } else if (context->previousDisposal == 3 && context->previousRestoreValid &&
               context->restorePixels != nullptr) {
        for (int row = 0; row < height; ++row) {
            memcpy(context->destination + (y0 + row) * MEDIA_DISPLAY_WIDTH + x0,
                   context->restorePixels + row * width,
                   (size_t)width * sizeof(uint16_t));
        }
        includeDirtyRect(context, x0, y0, width, height);
    }
    context->previousRestoreValid = false;
}

static bool flushGifDirtyRect(const GifRenderContext& context)
{
    const int width = context.dirtyX1 - context.dirtyX0;
    const int height = context.dirtyY1 - context.dirtyY0;
    if (width <= 0 || height <= 0) return true;

    // GIF_PALETTE_RGB565_BE produces a big-endian pixel buffer. Display owns
    // the shared SD/TFT SPI lock and performs one bounded dirty-rectangle push.
    uint16_t* pixels = context.destination +
        (uint32_t)context.dirtyY0 * MEDIA_DISPLAY_WIDTH + context.dirtyX0;
    return display.pushImageRect(context.dirtyX0, context.dirtyY0, width, height,
                                 pixels, MEDIA_DISPLAY_WIDTH, true);
}


static void* allocGifBuffer(uint32_t bytes)
{
    return malloc((size_t)bytes);
}

static void freeGifBuffer(void* memory)
{
    free(memory);
}

static void* openGifFile(const char* filename, int32_t* fileSize)
{
    if (!storage.lock(1500)) {
        gifIoFailed = true;
        return nullptr;
    }
    gifSourceFile = SD.open(filename, FILE_READ);
    if (gifSourceFile && fileSize != nullptr) {
        *fileSize = (int32_t)gifSourceFile.size();
    }
    const bool ok = (bool)gifSourceFile;
    storage.unlock();
    return ok ? &gifSourceFile : nullptr;
}

static void closeGifFile(void* handle)
{
    if (handle == nullptr) return;
    File* file = static_cast<File*>(handle);
    // A file handle is only opened after Storage has created its mutex. Wait
    // for current SD/TFT transfers rather than closing the shared SPI device
    // without ownership of the bus.
    while (!storage.lock(5000)) delay(1);
    file->close();
    storage.unlock();
}

static int32_t readGifFile(GIFFILE* fileInfo, uint8_t* buffer, int32_t length)
{
    if (fileInfo == nullptr || fileInfo->fHandle == nullptr || buffer == nullptr || length <= 0) {
        gifIoFailed = true;
        return 0;
    }
    if (!storage.lock(1500)) {
        gifIoFailed = true;
        return 0;
    }
    File* file = static_cast<File*>(fileInfo->fHandle);
    int32_t bytesRead = (int32_t)file->read(buffer, (size_t)length);
    storage.unlock();
    if (bytesRead > 0) fileInfo->iPos += bytesRead;
    return bytesRead;
}

static int32_t seekGifFile(GIFFILE* fileInfo, int32_t position)
{
    if (fileInfo == nullptr || fileInfo->fHandle == nullptr || position < 0) {
        gifIoFailed = true;
        return -1;
    }
    if (!storage.lock(1500)) {
        gifIoFailed = true;
        return -1;
    }
    File* file = static_cast<File*>(fileInfo->fHandle);
    const bool ok = file->seek((uint32_t)position);
    storage.unlock();
    if (!ok) return -1;
    fileInfo->iPos = position;
    return position;
}

// RAW mode gives us the original palette indexes, so transparency and GIF
// disposal are composed into one RGB565 canvas without repeatedly redrawing
// transparent runs on the SPI display. The TFT is flushed after playFrame()
// returns, avoiding overlap with SD reads on the shared SPI bus.
static void drawGifLine(GIFDRAW* draw)
{
    if (draw == nullptr || draw->pUser == nullptr) return;
    GifRenderContext* context = static_cast<GifRenderContext*>(draw->pUser);
    if (context->failed) return;
    if (draw->pPixels == nullptr || draw->pPalette == nullptr) {
        context->failed = true;
        return;
    }

    // The logical-screen background index belongs to the global palette.
    // A local frame palette must never be indexed with the global background.
    if (draw->ucIsGlobalPalette) {
        context->logicalBackgroundColor = draw->pPalette[draw->ucBackground];
        context->logicalBackgroundValid = true;
    }

    const int frameX = context->xOffset + draw->iX;
    const int frameY = context->yOffset + draw->iY;
    const int frameWidth = draw->iWidth;
    const int frameHeight = draw->iHeight;

    if (frameWidth <= 0 || frameHeight <= 0 || frameX < 0 || frameY < 0 ||
        frameX + frameWidth > MEDIA_DISPLAY_WIDTH || frameY + frameHeight > MEDIA_DISPLAY_HEIGHT ||
        draw->y < 0 || draw->y >= frameHeight) {
        context->failed = true;
        return;
    }

    if (!context->frameActive) {
        // Dispose the preceding frame before composing this one.
        restorePreviousGifFrame(context);

        context->previousX = frameX;
        context->previousY = frameY;
        context->previousWidth = frameWidth;
        context->previousHeight = frameHeight;
        context->previousDisposal = draw->ucDisposalMethod;
        context->previousBackground = context->logicalBackgroundValid
            ? context->logicalBackgroundColor : ST77XX_BLACK;

        // Disposal 3 means restore the canvas to what it looked like before
        // this frame. Keep only this frame's rectangle, not a second full
        // 128x160 canvas. Reuse the buffer between frames when possible.
        if (draw->ucDisposalMethod == 3) {
            const size_t pixels = (size_t)frameWidth * (size_t)frameHeight;
            if (!reserveGifRestoreBuffer(pixels)) {
                context->failed = true;
                return;
            }
            for (int row = 0; row < frameHeight; ++row) {
                memcpy(context->restorePixels + row * frameWidth,
                       context->destination + (frameY + row) * MEDIA_DISPLAY_WIDTH + frameX,
                       (size_t)frameWidth * sizeof(uint16_t));
            }
            context->previousRestoreValid = true;
        } else {
            context->previousRestoreValid = false;
        }

        includeDirtyRect(context, frameX, frameY, frameWidth, frameHeight);
        context->frameActive = true;
    }

    uint16_t* destination = context->destination +
        (frameY + draw->y) * MEDIA_DISPLAY_WIDTH + frameX;
    for (int column = 0; column < frameWidth; ++column) {
        const uint8_t colorIndex = draw->pPixels[column];
        if (draw->ucHasTransparency && colorIndex == draw->ucTransparent) continue;
        destination[column] = draw->pPalette[colorIndex];
    }
}



}

Media media;

Media::Media()
    : playing(false),
      legacyAnimation(false),
      gifOpened(false),
      gifEndReached(false),
      gifTurboAllocated(false),
      gifInfiniteLoop(false),
      legacyFrameCount(0),
      legacyFrameIndex(0),
      lastFrameTime(0),
      frameDelay(LEGACY_FRAME_DELAY_MS),
      gifLoopsRemaining(-1)
{
    activePath[0] = '\0';
}

void Media::begin()
{
    Serial.println("MEDIA INIT");
    if (!ensureDisplayFrame()) {
        Serial.println("[Media] Framebuffer unavailable; image/GIF playback will retry allocation");
    }
    if (!gifDecoderInitialized) {
        gifDecoder.begin(GIF_PALETTE_RGB565_BE);
        gifDecoderInitialized = true;
    }
    portENTER_CRITICAL(&mediaStatusMux);
    playing = false;
    legacyAnimation = false;
    gifOpened = false;
    activePath[0] = '\0';
    portEXIT_CRITICAL(&mediaStatusMux);
    Serial.println("Media Ready (RGB565 + optimized GIF decoder)");
}

void Media::closePlayback()
{
    if (gifOpened) {
        gifDecoder.close();
        if (gifTurboAllocated) {
            gifDecoder.freeTurboBuf(freeGifBuffer);
            gifTurboAllocated = false;
        }
    }
    freeGifRestoreBuffer();

    if (legacyFile) {
        while (!storage.lock(5000)) delay(1);
        legacyFile.close();
        storage.unlock();
    }

    gifEndReached = false;
    legacyFrameCount = 0;
    legacyFrameIndex = 0;
    gifLoopsRemaining = -1;
    gifInfiniteLoop = false;
    portENTER_CRITICAL(&mediaStatusMux);
    playing = false;
    legacyAnimation = false;
    gifOpened = false;
    activePath[0] = '\0';
    portEXIT_CRITICAL(&mediaStatusMux);
}

void Media::stop()
{
    closePlayback();
    display.fill(ST77XX_BLACK);
}

bool Media::isPlaying() const
{
    bool value;
    portENTER_CRITICAL(&mediaStatusMux);
    value = playing;
    portEXIT_CRITICAL(&mediaStatusMux);
    return value;
}

bool Media::isGIF() const
{
    bool value;
    portENTER_CRITICAL(&mediaStatusMux);
    value = playing && gifOpened && !legacyAnimation;
    portEXIT_CRITICAL(&mediaStatusMux);
    return value;
}

bool Media::isLegacyAnimation() const
{
    bool value;
    portENTER_CRITICAL(&mediaStatusMux);
    value = playing && legacyAnimation;
    portEXIT_CRITICAL(&mediaStatusMux);
    return value;
}

const char* Media::currentPath() const
{
    // Intended for same-loop callers only. Async code must use getStatus().
    return activePath;
}

void Media::getStatus(bool& playingOut, bool& gifOut, bool& legacyOut,
                      char* pathOut, size_t pathOutSize) const
{
    portENTER_CRITICAL(&mediaStatusMux);
    playingOut = playing;
    gifOut = playing && gifOpened && !legacyAnimation;
    legacyOut = playing && legacyAnimation;
    if (pathOut != nullptr && pathOutSize > 0) {
        strncpy(pathOut, activePath, pathOutSize - 1);
        pathOut[pathOutSize - 1] = '\0';
    }
    portEXIT_CRITICAL(&mediaStatusMux);
}

bool Media::showImage(const char* path)
{
    if (path == nullptr || !storage.sdReady()) return false;
    closePlayback();
    if (!ensureDisplayFrame()) return false;

    if (!storage.lock(2000)) return false;
    File file = SD.open(path, FILE_READ);
    if (!file) {
        storage.unlock();
        Serial.printf("IMAGE OPEN FAILED: %s\n", path);
        return false;
    }

    const uint32_t size = file.size();
    bool ok = false;

    if (size == FRAME_BYTES) {
        ok = file.read((uint8_t*)displayFrame, FRAME_BYTES) == FRAME_BYTES;
    } else if (size == FRAME_BYTES + 4U) {
        uint8_t header[4];
        if (file.read(header, sizeof(header)) == sizeof(header)) {
            const uint16_t sourceWidth = (uint16_t)header[0] | ((uint16_t)header[1] << 8);
            const uint16_t sourceHeight = (uint16_t)header[2] | ((uint16_t)header[3] << 8);
            if (sourceWidth == 160 && sourceHeight == 128) {
                memset(displayFrame, 0, FRAME_BYTES);
                uint16_t sourceLine[160];
                ok = true;
                for (int sourceY = 0; sourceY < 128; ++sourceY) {
                    if (file.read((uint8_t*)sourceLine, sizeof(sourceLine)) != sizeof(sourceLine)) {
                        ok = false;
                        break;
                    }
                    for (int sourceX = 0; sourceX < 160; ++sourceX) {
                        const int destinationX = 127 - sourceY;
                        const int destinationY = sourceX;
                        displayFrame[destinationY * MEDIA_DISPLAY_WIDTH + destinationX] = sourceLine[sourceX];
                    }
                }
            }
        }
    }

    file.close();
    storage.unlock();

    if (!ok) {
        Serial.printf("UNSUPPORTED OR CORRUPT IMAGE: %s (%lu bytes)\n", path, (unsigned long)size);
        return false;
    }

    display.setRotation(0);
    if (!display.pushImage(0, 0, MEDIA_DISPLAY_WIDTH, MEDIA_DISPLAY_HEIGHT, displayFrame)) {
        Serial.println("IMAGE DISPLAY FAILED: shared SPI bus busy");
        return false;
    }
    portENTER_CRITICAL(&mediaStatusMux);
    strncpy(activePath, path, sizeof(activePath) - 1);
    activePath[sizeof(activePath) - 1] = '\0';
    portEXIT_CRITICAL(&mediaStatusMux);
    Serial.printf("IMAGE DISPLAYED: %s\n", path);
    return true;
}

bool Media::playGIF(const char* path)
{
    if (path == nullptr || !storage.sdReady()) return false;
    closePlayback();
    if (!ensureDisplayFrame()) return false;

    // Probe the first six bytes. Real GIFs begin with GIF87a/GIF89a; old MAI
    // animation dumps are kept working as raw RGB565 frame sequences (.bin).
    uint8_t signature[6] = {0};
    if (!storage.lock(1500)) return false;
    File probe = SD.open(path, FILE_READ);
    if (!probe) {
        storage.unlock();
        return false;
    }
    const uint32_t size = probe.size();
    const size_t signatureBytes = probe.read(signature, sizeof(signature));
    probe.close();
    storage.unlock();

    const bool isStandardGif = signatureBytes == 6 &&
        (memcmp(signature, "GIF87a", 6) == 0 || memcmp(signature, "GIF89a", 6) == 0);

    if (isStandardGif) {
        gifDecoder.begin(GIF_PALETTE_RGB565_BE);
        gifIoFailed = false;
        const int opened = gifDecoder.open(path, openGifFile, closeGifFile,
                                           readGifFile, seekGifFile, drawGifLine);
        if (!opened) {
            Serial.printf("GIF DECODE OPEN FAILED (%d): %s\n", gifDecoder.getLastError(), path);
            gifDecoder.close();
            return false;
        }

        const int width = gifDecoder.getCanvasWidth();
        const int height = gifDecoder.getCanvasHeight();
        if (width <= 0 || height <= 0 || width > MEDIA_DISPLAY_WIDTH || height > MEDIA_DISPLAY_HEIGHT) {
            Serial.printf("GIF SIZE NOT SUPPORTED: %dx%d (maximum %ux%u)\n",
                          width, height, MEDIA_DISPLAY_WIDTH, MEDIA_DISPLAY_HEIGHT);
            gifDecoder.close();
            return false;
        }

        // RAW output lets MAI compose transparency and disposal directly into
        // the RGB565 canvas. This avoids the library's extra cooked line buffer.
        if (gifDecoder.setDrawType(GIF_DRAW_RAW) != GIF_SUCCESS) {
            Serial.println("GIF RAW DRAW MODE FAILED");
            gifDecoder.close();
            return false;
        }

        gifTurboAllocated = false;
#if MAI_ENABLE_GIF_TURBO
        // Turbo mode adds a roughly 32 KiB LZW dictionary plus an 8-bit canvas.
        // Keep a heap reserve for Wi-Fi/AsyncWebServer and fall back gracefully.
        const uint32_t estimatedTurboBytes = 32768UL + (uint32_t)width * (uint32_t)height;
        if (ESP.getFreeHeap() >= estimatedTurboBytes + MAI_GIF_TURBO_MIN_FREE_HEAP) {
            if (gifDecoder.allocTurboBuf(allocGifBuffer) == GIF_SUCCESS) {
                gifTurboAllocated = true;
                Serial.printf("GIF TURBO ENABLED (heap remaining: %lu bytes)\n",
                              (unsigned long)ESP.getFreeHeap());
            } else {
                Serial.println("GIF TURBO ALLOCATION FAILED; using normal decoder");
            }
        } else {
            Serial.println("GIF TURBO SKIPPED; heap reserve is low");
        }
#endif

        resetGifRenderState((MEDIA_DISPLAY_WIDTH - width) / 2,
                            (MEDIA_DISPLAY_HEIGHT - height) / 2, true);
        display.setRotation(0);
        gifLoopsRemaining = gifDecoder.getLoopCount();
        gifInfiniteLoop = (gifLoopsRemaining == 0);
        gifEndReached = false;
        portENTER_CRITICAL(&mediaStatusMux);
        gifOpened = true;
        legacyAnimation = false;
        playing = true;
        strncpy(activePath, path, sizeof(activePath) - 1);
        activePath[sizeof(activePath) - 1] = '\0';
        portEXIT_CRITICAL(&mediaStatusMux);

        if (!decodeGIFFrame()) {
            closePlayback();
            return false;
        }
        lastFrameTime = millis();
        Serial.printf("GIF READY: %s (%dx%d, loop=%d)\n", path, width, height, gifLoopsRemaining);
        return true;
    }

    // Backward compatibility: a .bin made of consecutive full-screen RGB565 frames.
    if (size < FRAME_BYTES || (size % FRAME_BYTES) != 0) {
        Serial.printf("NOT A GIF OR LEGACY MAI ANIMATION: %s\n", path);
        return false;
    }

    if (!storage.lock(1500)) return false;
    legacyFile = SD.open(path, FILE_READ);
    if (!legacyFile) {
        storage.unlock();
        return false;
    }
    legacyFrameCount = size / FRAME_BYTES;
    legacyFrameIndex = 0;
    frameDelay = LEGACY_FRAME_DELAY_MS;
    lastFrameTime = 0;
    portENTER_CRITICAL(&mediaStatusMux);
    gifOpened = false;
    legacyAnimation = true;
    playing = true;
    strncpy(activePath, path, sizeof(activePath) - 1);
    activePath[sizeof(activePath) - 1] = '\0';
    portEXIT_CRITICAL(&mediaStatusMux);
    storage.unlock();

    if (!drawLegacyFrame()) {
        closePlayback();
        return false;
    }
    lastFrameTime = millis();
    return true;
}

bool Media::drawLegacyFrame()
{
    if (displayFrame == nullptr || !legacyFile || legacyFrameCount == 0) return false;
    const uint32_t offset = legacyFrameIndex * FRAME_BYTES;
    if (!storage.lock(1500)) return false;
    const bool seekOk = legacyFile.seek(offset);
    const size_t bytesRead = seekOk ? legacyFile.read((uint8_t*)displayFrame, FRAME_BYTES) : 0;
    storage.unlock();
    if (bytesRead != FRAME_BYTES) {
        Serial.println("LEGACY GIF FRAME READ ERROR");
        return false;
    }
    if (!display.pushImage(0, 0, MEDIA_DISPLAY_WIDTH, MEDIA_DISPLAY_HEIGHT, displayFrame)) {
        Serial.println("LEGACY FRAME DISPLAY FAILED: shared SPI bus busy");
        return false;
    }
    legacyFrameIndex = (legacyFrameIndex + 1) % legacyFrameCount;
    return true;
}

bool Media::decodeGIFFrame()
{
    if (displayFrame == nullptr || gifRenderContext.destination == nullptr) return false;
    int delayMs = 0;
    gifRenderContext.frameActive = false;
    gifRenderContext.failed = false;
    gifRenderContext.dirtyX0 = MEDIA_DISPLAY_WIDTH;
    gifRenderContext.dirtyY0 = MEDIA_DISPLAY_HEIGHT;
    gifRenderContext.dirtyX1 = 0;
    gifRenderContext.dirtyY1 = 0;

    gifIoFailed = false;
    const int result = gifDecoder.playFrame(false, &delayMs, &gifRenderContext);
    const int error = gifDecoder.getLastError();

    const bool cleanEnd = (result == 0 && error == GIF_EMPTY_FRAME && !gifIoFailed);
    if (gifIoFailed || gifRenderContext.failed || result < 0 ||
        (error != GIF_SUCCESS && !cleanEnd)) {
        Serial.printf("GIF FRAME DECODE ERROR: library=%d renderer=%d\n",
                      error, gifRenderContext.failed ? 1 : 0);
        return false;
    }

    if (!flushGifDirtyRect(gifRenderContext)) {
        Serial.println("GIF DISPLAY FAILED: shared SPI bus busy");
        return false;
    }
    frameDelay = (delayMs < (int)MIN_GIF_DELAY_MS) ? MIN_GIF_DELAY_MS : (uint32_t)delayMs;
    gifEndReached = (result == 0);
    return true;
}

void Media::update()
{
    if (!playing) return;

    if (millis() - lastFrameTime < frameDelay) return;

    if (legacyAnimation) {
        if (!drawLegacyFrame()) {
            closePlayback();
        } else {
            lastFrameTime = millis();
        }
        return;
    }

    if (!gifOpened) {
        closePlayback();
        return;
    }

    if (gifEndReached) {
        if (gifInfiniteLoop || gifLoopsRemaining > 0) {
            if (!gifInfiniteLoop) --gifLoopsRemaining;
            gifDecoder.reset();
            resetGifRenderState(gifRenderContext.xOffset, gifRenderContext.yOffset, true);
            gifEndReached = false;
        } else {
            closePlayback();
            return;
        }
    }

    if (!decodeGIFFrame()) {
        closePlayback();
    } else {
        // Measure the delay from the moment the rendered frame is available,
        // not from before the potentially expensive SD/LZW decode.
        lastFrameTime = millis();
    }
}
