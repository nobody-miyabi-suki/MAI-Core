#include "display.h"
#include "config.h"
#include "storage.h"

namespace {
constexpr uint32_t DISPLAY_SPI_LOCK_TIMEOUT_MS = 250;
}

#ifndef TFT_CS
#define TFT_CS 5
#endif
#ifndef TFT_DC
#define TFT_DC 2
#endif
#ifndef TFT_RST
#define TFT_RST 4
#endif

Display display;

Display::Display()
    : tft(TFT_CS, TFT_DC, TFT_RST)
{
}

void Display::begin()
{
    Serial.println();
    Serial.println("====================");
    Serial.println("DISPLAY");
    Serial.println("====================");

    if (!storage.lock(2000)) {
        Serial.println("DISPLAY INIT FAILED: shared SPI bus is busy");
        return;
    }
    tft.initR(INITR_BLACKTAB);
    tft.setRotation(0);
    tft.fillScreen(ST77XX_BLACK);
    storage.unlock();

    Serial.println("ST7735 READY");
    Serial.print("WIDTH: ");
    Serial.println(tft.width());
    Serial.print("HEIGHT: ");
    Serial.println(tft.height());
}

void Display::fill(uint16_t color) {
    if (!storage.lock(DISPLAY_SPI_LOCK_TIMEOUT_MS)) return;
    tft.fillScreen(color);
    storage.unlock();
}

void Display::drawPixel(int16_t x, int16_t y, uint16_t color) {
    if (!storage.lock(DISPLAY_SPI_LOCK_TIMEOUT_MS)) return;
    tft.drawPixel(x, y, color);
    storage.unlock();
}

void Display::drawLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t color) {
    if (!storage.lock(DISPLAY_SPI_LOCK_TIMEOUT_MS)) return;
    tft.drawLine(x0, y0, x1, y1, color);
    storage.unlock();
}

void Display::drawRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
    if (!storage.lock(DISPLAY_SPI_LOCK_TIMEOUT_MS)) return;
    tft.drawRect(x, y, w, h, color);
    storage.unlock();
}

void Display::fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
    if (!storage.lock(DISPLAY_SPI_LOCK_TIMEOUT_MS)) return;
    tft.fillRect(x, y, w, h, color);
    storage.unlock();
}

void Display::drawCircle(int16_t x, int16_t y, int16_t r, uint16_t color) {
    if (!storage.lock(DISPLAY_SPI_LOCK_TIMEOUT_MS)) return;
    tft.drawCircle(x, y, r, color);
    storage.unlock();
}

void Display::fillCircle(int16_t x, int16_t y, int16_t r, uint16_t color) {
    if (!storage.lock(DISPLAY_SPI_LOCK_TIMEOUT_MS)) return;
    tft.fillCircle(x, y, r, color);
    storage.unlock();
}

void Display::drawTriangle(int16_t x0, int16_t y0, int16_t x1, int16_t y1, int16_t x2, int16_t y2, uint16_t color) {
    if (!storage.lock(DISPLAY_SPI_LOCK_TIMEOUT_MS)) return;
    tft.drawTriangle(x0, y0, x1, y1, x2, y2, color);
    storage.unlock();
}

void Display::fillTriangle(int16_t x0, int16_t y0, int16_t x1, int16_t y1, int16_t x2, int16_t y2, uint16_t color) {
    if (!storage.lock(DISPLAY_SPI_LOCK_TIMEOUT_MS)) return;
    tft.fillTriangle(x0, y0, x1, y1, x2, y2, color);
    storage.unlock();
}

// ========== تابع سریع و اصلاح‌شده (مثل V2.1) ==========
bool Display::pushImage(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t* data)
{
    if (data == nullptr || w <= 0 || h <= 0) return false;
    if (!storage.lock(DISPLAY_SPI_LOCK_TIMEOUT_MS)) return false;

    tft.startWrite();
    tft.setAddrWindow(x, y, w, h);
    // MAI's existing .bin image format is native little-endian RGB565.
    tft.writePixels(data, (uint32_t)w * (uint32_t)h, true, false);
    tft.endWrite();

    storage.unlock();
    return true;
}

bool Display::pushImageRect(int16_t x, int16_t y, int16_t w, int16_t h,
                            uint16_t* data, uint16_t stride, bool bigEndian)
{
    if (data == nullptr || w <= 0 || h <= 0 || stride < (uint16_t)w) return false;
    if (!storage.lock(DISPLAY_SPI_LOCK_TIMEOUT_MS)) return false;

    tft.startWrite();
    tft.setAddrWindow(x, y, w, h);
    for (int16_t row = 0; row < h; ++row) {
        tft.writePixels(data + ((uint32_t)row * stride), (uint32_t)w, true, bigEndian);
    }
    tft.endWrite();

    storage.unlock();
    return true;
}

void Display::drawText(String text, int16_t x, int16_t y, uint8_t size) {
    if (!storage.lock(DISPLAY_SPI_LOCK_TIMEOUT_MS)) return;
    tft.setTextColor(ST77XX_WHITE);
    tft.setTextSize(size);
    tft.setCursor(x, y);
    tft.print(text);
    storage.unlock();
}

void Display::drawText(const char* text, int16_t x, int16_t y, uint8_t size) {
    if (text == nullptr || !storage.lock(DISPLAY_SPI_LOCK_TIMEOUT_MS)) return;
    tft.setTextColor(ST77XX_WHITE);
    tft.setTextSize(size);
    tft.setCursor(x, y);
    tft.print(text);
    storage.unlock();
}

void Display::setRotation(uint8_t rotation) {
    if (!storage.lock(DISPLAY_SPI_LOCK_TIMEOUT_MS)) return;
    tft.setRotation(rotation);
    storage.unlock();
}

int16_t Display::width() {
    return tft.width();
}

int16_t Display::height() {
    return tft.height();
}


