#include "rotary_menu.h"
#include <Arduino.h>
#include <SD.h>
#include <SPI.h>
#include "driver/gpio.h"
#include "esp_timer.h"
#include "config.h"
#include "display.h"
#include "storage.h"
#include "media.h"
#include "audio.h"

RotaryMenu rotaryMenu;

#define MENU_VISIBLE_ITEMS 6
#define MENU_ITEM_HEIGHT   18
#define MENU_START_Y       33
#define BUTTON_DEBOUNCE    250
#define MAIN_ITEMS         5

#ifndef ROTARY_DEBOUNCE_US
#define ROTARY_DEBOUNCE_US 2000
#endif
#ifndef ROTARY_REVERSED
#define ROTARY_REVERSED 0
#endif

// =====================================================
// THEME: sakura pastel (light pink)
// =====================================================

#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

#define UI_BG      RGB565(255, 235, 242)   // page background, soft pink
#define UI_BG2     RGB565(255, 214, 228)   // footer strip
#define UI_CARD    RGB565(255, 255, 255)   // cards
#define UI_SOFT    RGB565(248, 187, 208)   // borders, tracks
#define UI_PINK    RGB565(255, 143, 177)   // header, selected card
#define UI_HOT     RGB565(240, 98, 146)    // accents, hearts, bars
#define UI_TEXT    RGB565(136, 14, 79)     // dark berry text
#define UI_SHADOW  RGB565(173, 20, 87)     // text shadow


// audio screen: last values drawn (to redraw only what changed)
static int audioShownProgress = -1;
static int audioShownVolume   = -1;

// static frames of the clock / wait screens are drawn once
static bool clockFrameDrawn = false;
static bool waitFrameDrawn  = false;


// =====================================================
// ENCODER (interrupt driven)
//
// Same rule as the original polling code (one step per CLK rising edge,
// direction from DT), but evaluated inside the interrupt. The direction is
// read the instant the edge happens, so it stays correct even while the
// main loop is busy drawing or reading the SD card.
// =====================================================

static volatile int32_t encSteps  = 0;
static volatile int64_t encLastUs = 0;

static portMUX_TYPE encMux = portMUX_INITIALIZER_UNLOCKED;

static void IRAM_ATTR encoderISR()
{
    // act on the rising edge of CLK only
    if (!gpio_get_level((gpio_num_t)ROTARY_CLK)) return;

    // ignore contact bounce right after a step
    int64_t now = esp_timer_get_time();
    if (now - encLastUs < ROTARY_DEBOUNCE_US) return;
    encLastUs = now;

    // DT low at the rising edge = clockwise (same as the original code)
    if (gpio_get_level((gpio_num_t)ROTARY_DT)) encSteps = encSteps - 1;
    else                                       encSteps = encSteps + 1;
}


// =====================================================
// small drawing helpers
// =====================================================

static void drawTextShadow(const char* t, int x, int y, uint8_t size, uint16_t fg, uint16_t sh)
{
    display.drawText(t, x + 1, y + 1, size, sh);
    display.drawText(t, x, y, size, fg);
}

static void miniHeart(int x, int y, uint16_t c)
{
    display.fillCircle(x - 2, y - 1, 2, c);
    display.fillCircle(x + 2, y - 1, 2, c);
    display.fillTriangle(x - 4, y, x + 4, y, x, y + 5, c);
}

static void sparkle(int x, int y, uint16_t c)
{
    display.drawLine(x - 3, y, x + 3, y, c);
    display.drawLine(x, y - 3, x, y + 3, c);
    display.drawPixel(x - 1, y - 1, c);
    display.drawPixel(x + 1, y - 1, c);
    display.drawPixel(x - 1, y + 1, c);
    display.drawPixel(x + 1, y + 1, c);
}

// header bar with a scalloped (cloud-like) bottom edge
static void drawHeader(const char* title)
{
    display.fill(UI_BG);
    display.fillRect(0, 0, 128, 24, UI_PINK);
    for (int x = 4; x < 128; x += 8) display.fillCircle(x, 24, 4, UI_PINK);

    int w = (int)strlen(title) * 12;
    drawTextShadow(title, (128 - w) / 2, 5, 2, UI_CARD, UI_SHADOW);
    sparkle(8, 12, UI_CARD);
    sparkle(120, 12, UI_CARD);
}

static void drawFooter(const char* text)
{
    display.fillRect(0, 142, 128, 18, UI_BG2);
    display.drawLine(0, 142, 127, 142, UI_SOFT);
    int w = (int)strlen(text) * 6;
    display.drawText(text, (128 - w) / 2, 147, 1, UI_TEXT);
}

static void drawCard(int x, int y, int w, int h, bool selected)
{
    if (selected) {
        display.fillRoundRect(x, y, w, h, 6, UI_PINK);
        display.drawRoundRect(x, y, w, h, 6, UI_HOT);
    } else {
        display.fillRoundRect(x, y, w, h, 6, UI_CARD);
        display.drawRoundRect(x, y, w, h, 6, UI_SOFT);
    }
}

// 12x12 icons: 0 heart, 1 sparkle, 2 note, 3 clock, 4 dots
static void drawIcon(int which, int cx, int cy, uint16_t fg)
{
    switch (which) {
        case 0:
            display.fillCircle(cx - 3, cy - 2, 3, fg);
            display.fillCircle(cx + 3, cy - 2, 3, fg);
            display.fillTriangle(cx - 6, cy - 1, cx + 6, cy - 1, cx, cy + 6, fg);
            break;
        case 1:
            display.fillTriangle(cx, cy - 6, cx - 2, cy, cx + 2, cy, fg);
            display.fillTriangle(cx, cy + 6, cx - 2, cy, cx + 2, cy, fg);
            display.fillTriangle(cx - 6, cy, cx, cy - 2, cx, cy + 2, fg);
            display.fillTriangle(cx + 6, cy, cx, cy - 2, cx, cy + 2, fg);
            break;
        case 2:
            display.fillCircle(cx - 2, cy + 4, 3, fg);
            display.fillRect(cx, cy - 6, 2, 11, fg);
            display.fillRect(cx, cy - 6, 5, 3, fg);
            break;
        case 3:
            display.drawCircle(cx, cy, 6, fg);
            display.drawCircle(cx, cy, 5, fg);
            display.drawLine(cx, cy, cx, cy - 4, fg);
            display.drawLine(cx, cy, cx + 3, cy, fg);
            break;
        default:
            display.fillCircle(cx - 5, cy, 2, fg);
            display.fillCircle(cx, cy, 2, fg);
            display.fillCircle(cx + 5, cy, 2, fg);
            break;
    }
}

// pill-shaped bar with a round knob
static void drawBar(int x, int y, int w, int h, int percent, uint16_t fillColor)
{
    display.fillRoundRect(x, y, w, h, h / 2, UI_SOFT);

    if (percent > 0) {
        int fw = (w * percent) / 100;
        if (fw < h) fw = h;
        display.fillRoundRect(x, y, fw, h, h / 2, fillColor);
    }

    int kx = x + (w * percent) / 100;
    if (kx < x + h) kx = x + h;
    if (kx > x + w - h) kx = x + w - h;
    display.fillCircle(kx, y + h / 2, h / 2 + 2, fillColor);
    display.fillCircle(kx, y + h / 2, h / 2 - 1, UI_CARD);
}


// ---------- constructor ----------
RotaryMenu::RotaryMenu()
{
    state = MAIN_MENU;
    previousMenuState = MAIN_MENU;
    previousSelected = 0;
    itemCount = 0;
    selected = 0;
    lastCLK = HIGH;
    lastSW  = HIGH;
    lastButtonTime = 0;
    lastRotateTime = 0;
    mediaPlaying = false;

    for (uint8_t i = 0; i < MAX_ITEMS; i++) {
        itemNames[i][0] = '\0';
        itemPaths[i][0] = '\0';
        itemIsGIF[i] = false;
    }
}

// ---------- begin ----------
void RotaryMenu::begin()
{
    Serial.println();
    Serial.println("====================");
    Serial.println("ROTARY MENU");
    Serial.println("====================");

    pinMode(ROTARY_CLK, INPUT);
    pinMode(ROTARY_DT, INPUT);
    pinMode(ROTARY_SW, INPUT_PULLUP);

    lastCLK = digitalRead(ROTARY_CLK);
    lastSW  = digitalRead(ROTARY_SW);

    encSteps = 0;
    encLastUs = 0;
    attachInterrupt(digitalPinToInterrupt(ROTARY_CLK), encoderISR, CHANGE);

    state = MAIN_MENU;
    selected = 0;
    drawMainMenu();
}

// ---------- update ----------
void RotaryMenu::update()
{
    if (state == MEDIA_SCREEN) {
        rotationStep();                 // discard turns on this screen
        media.update();
        if (buttonPressed()) {
            media.stop();
            mediaPlaying = false;
            delay(150);
            // back to the previous menu (Images or GIFs), keeping the selection
            state = previousMenuState;
            selected = previousSelected;
            drawFileMenu();
        }
        return;
    }

    if (state == AUDIO_SCREEN) {
        int step = rotationStep();
        if (step != 0) {
            int v = (int)audio.volume() + step * 5;
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            audio.setVolume((uint8_t)v);
            Serial.print("VOLUME ");
            Serial.println(v);
        }

        bool stopped = buttonPressed();
        if (stopped) {
            audio.stop();
            delay(150);
        }

        // button pressed, or the track finished by itself
        if (stopped || !audio.isPlaying()) {
            state = AUDIO_MENU;
            selected = previousSelected;
            drawFileMenu();
            return;
        }

        updateAudioScreen();
        return;
    }

    if (state == CLOCK_SCREEN) {
        rotationStep();
        drawClock();
        if (buttonPressed()) {
            state = MAIN_MENU;
            selected = 0;
            delay(150);
            drawMainMenu();
        }
        return;
    }

    if (state == WAIT_SCREEN) {
        rotationStep();
        drawWait();
        if (buttonPressed()) {
            state = MAIN_MENU;
            selected = 0;
            delay(150);
            drawMainMenu();
        }
        return;
    }

    handleRotation();
    handleButton();
}

// ---------- button & rotation ----------
bool RotaryMenu::buttonPressed()
{
    int stateNow = digitalRead(ROTARY_SW);
    unsigned long now = millis();
    bool pressed = (stateNow == LOW && lastSW == HIGH && (now - lastButtonTime) > BUTTON_DEBOUNCE);
    lastSW = stateNow;
    if (pressed) {
        lastButtonTime = now;
        return true;
    }
    return false;
}

// Detents turned since the last call (+ clockwise, - counter-clockwise).
int RotaryMenu::rotationStep()
{
    portENTER_CRITICAL(&encMux);
    int32_t s = encSteps;
    encSteps = 0;
    portEXIT_CRITICAL(&encMux);

    if (s > 4)  s = 4;
    if (s < -4) s = -4;

#if ROTARY_REVERSED
    s = -s;
#endif
    return (int)s;
}

void RotaryMenu::handleRotation()
{
    int maxItems = (state == MAIN_MENU) ? MAIN_ITEMS : (int)itemCount + 1;   // +1 for BACK
    if (maxItems <= 0) return;

    int steps = rotationStep();
    if (steps == 0) return;

    selected = ((selected + steps) % maxItems + maxItems) % maxItems;

    if (state == MAIN_MENU) drawMainMenu();
    else drawFileMenu();
}

void RotaryMenu::handleButton()
{
    if (!buttonPressed()) return;

    if (state == MAIN_MENU) {
        switch (selected) {
            case 0: openImages(); break;
            case 1: openGIFs();   break;
            case 2: openAudio();  break;
            case 3: state = CLOCK_SCREEN; selected = 0; clockFrameDrawn = false; drawClock(); break;
            case 4: state = WAIT_SCREEN;  selected = 0; waitFrameDrawn  = false; drawWait();  break;
        }
        return;
    }

    if (state == IMAGE_MENU || state == GIF_MENU) {
        if (selected == itemCount) { // BACK
            state = MAIN_MENU;
            selected = 0;
            drawMainMenu();
        } else {
            // remember the current menu and selection for the way back
            previousMenuState = state;
            previousSelected  = selected;
            showSelected();
        }
        return;
    }

    if (state == AUDIO_MENU) {
        if (selected == itemCount) { // BACK
            state = MAIN_MENU;
            selected = 0;
            drawMainMenu();
        } else {
            previousSelected = selected;
            if (audio.play(itemPaths[selected])) {
                state = AUDIO_SCREEN;
                drawAudioScreen();
            }
        }
    }
}

// ---------- file scanning & menus ----------
void RotaryMenu::scanDirectory(const char* folder, bool isGIF)
{
    if (itemCount >= MAX_ITEMS) return;
    File dir = SD.open(folder);
    if (!dir) return;
    if (!dir.isDirectory()) { dir.close(); return; }

    File file = dir.openNextFile();
    while (file && itemCount < MAX_ITEMS) {
        if (!file.isDirectory()) {
            const char* fullName = file.name();
            const char* slash = strrchr(fullName, '/');
            const char* filename = slash ? slash + 1 : fullName;
            size_t len = strlen(filename);
            if (len >= 4 && strcmp(filename + len - 4, ".bin") == 0) {
                strncpy(itemNames[itemCount], filename, NAME_LEN - 1);
                itemNames[itemCount][NAME_LEN - 1] = '\0';
                snprintf(itemPaths[itemCount], PATH_LEN, "%s/%s", folder, filename);
                itemIsGIF[itemCount] = isGIF;
                itemCount++;
            }
        }
        file.close();
        file = dir.openNextFile();
    }
    dir.close();
}

void RotaryMenu::scanAudio(const char* folder)
{
    if (itemCount >= MAX_ITEMS) return;
    File dir = SD.open(folder);
    if (!dir) return;
    if (!dir.isDirectory()) { dir.close(); return; }

    File file = dir.openNextFile();
    while (file && itemCount < MAX_ITEMS) {
        if (!file.isDirectory()) {
            const char* fullName = file.name();
            const char* slash = strrchr(fullName, '/');
            const char* filename = slash ? slash + 1 : fullName;
            size_t len = strlen(filename);
            if (filename[0] != '.' && len >= 4 && strcasecmp(filename + len - 4, ".wav") == 0) {
                strncpy(itemNames[itemCount], filename, NAME_LEN - 1);
                itemNames[itemCount][NAME_LEN - 1] = '\0';
                snprintf(itemPaths[itemCount], PATH_LEN, "%s/%s", folder, filename);
                itemIsGIF[itemCount] = false;
                itemCount++;
            }
        }
        file.close();
        file = dir.openNextFile();
    }
    dir.close();
}

void RotaryMenu::openImages() {
    state = IMAGE_MENU; selected = 0; itemCount = 0;
    scanDirectory(IMAGE_FOLDER, false);
    drawFileMenu();
}
void RotaryMenu::openGIFs() {
    state = GIF_MENU; selected = 0; itemCount = 0;
    scanDirectory(GIF_FOLDER, true);
    drawFileMenu();
}
void RotaryMenu::openAudio() {
    state = AUDIO_MENU; selected = 0; itemCount = 0;
    scanAudio(AUDIO_FOLDER);
    drawFileMenu();
}

// ---------- main menu ----------
void RotaryMenu::drawMainMenu() {
    drawHeader("MAI CORE");

    static const char* names[MAIN_ITEMS] = {"IMAGES", "GIFS", "AUDIO", "CLOCK", "WAIT"};

    for (uint8_t i = 0; i < MAIN_ITEMS; i++) {
        int y = 36 + i * 21;
        bool sel = (selected == i);

        drawCard(6, y, 116, 18, sel);
        drawIcon(i, 21, y + 9, sel ? UI_CARD : UI_HOT);

        if (sel) {
            drawTextShadow(names[i], 38, y + 5, 1, UI_CARD, UI_SHADOW);
            miniHeart(108, y + 8, UI_CARD);
        } else {
            display.drawText(names[i], 38, y + 5, 1, UI_TEXT);
        }
    }

    drawFooter("TURN + CLICK");
}

// ---------- file menus (images, gifs, audio) ----------
void RotaryMenu::drawFileMenu() {
    const char* title = (state == IMAGE_MENU) ? "IMAGES" : (state == AUDIO_MENU) ? "AUDIO" : "GIFS";
    drawHeader(title);

    if (itemCount == 0) {
        display.fillRoundRect(6, 44, 116, 80, 8, UI_CARD);
        display.drawRoundRect(6, 44, 116, 80, 8, UI_SOFT);
        display.drawText("(;_;)", 34, 62, 2, UI_HOT);
        display.drawText("NO FILES", 16, 92, 2, UI_TEXT);
        drawFooter("CLICK = BACK");
        return;
    }

    uint8_t total = itemCount + 1;
    int first = selected - 2;
    if (first < 0) first = 0;
    if (first > total - MENU_VISIBLE_ITEMS) first = total - MENU_VISIBLE_ITEMS;
    if (first < 0) first = 0;

    for (uint8_t row = 0; row < MENU_VISIBLE_ITEMS; row++) {
        int index = first + row;
        if (index >= total) break;

        int y = MENU_START_Y + row * MENU_ITEM_HEIGHT;
        bool sel  = (index == selected);
        bool back = (index == itemCount);

        drawCard(4, y, 116, 16, sel);

        if (sel) miniHeart(12, y + 6, UI_CARD);
        else     display.fillCircle(12, y + 8, 2, UI_SOFT);

        char label[17];
        if (back) {
            strcpy(label, "< BACK");
        } else {
            strncpy(label, itemNames[index], 15);
            label[15] = '\0';

            // hide the file extension (.bin / .wav) so more of the name fits
            char* dotPos = strrchr(itemNames[index], '.');
            if (dotPos) {
                size_t keep = (size_t)(dotPos - itemNames[index]);
                if (keep > 15) keep = 15;
                memcpy(label, itemNames[index], keep);
                label[keep] = '\0';
            }
        }

        if (sel) drawTextShadow(label, 22, y + 4, 1, UI_CARD, UI_SHADOW);
        else     display.drawText(label, 22, y + 4, 1, UI_TEXT);
    }

    if (total > MENU_VISIBLE_ITEMS) {
        int trackH = 106;
        int barH = (trackH * MENU_VISIBLE_ITEMS) / total;
        if (barH < 10) barH = 10;
        int barY = MENU_START_Y + (selected * (trackH - barH)) / (total - 1);
        display.fillRoundRect(123, MENU_START_Y, 4, trackH, 2, UI_SOFT);
        display.fillRoundRect(123, barY, 4, barH, 2, UI_HOT);
    }

    drawFooter("CLICK = SELECT");
}

// ---------- Clock screen ----------
void RotaryMenu::drawClock() {
    static unsigned long lastDraw = 0;
    unsigned long now = millis();

    if (clockFrameDrawn && now - lastDraw < 250) return;
    lastDraw = now;

    if (!clockFrameDrawn) {
        drawHeader("CLOCK");
        display.fillRoundRect(6, 36, 116, 90, 8, UI_CARD);
        display.drawRoundRect(6, 36, 116, 90, 8, UI_SOFT);
        miniHeart(22, 50, UI_PINK);
        miniHeart(106, 50, UI_PINK);
        sparkle(64, 48, UI_HOT);
        display.drawText("UPTIME", 46, 94, 1, UI_HOT);
        miniHeart(44, 112, UI_SOFT);
        miniHeart(64, 112, UI_PINK);
        miniHeart(84, 112, UI_SOFT);
        drawFooter("CLICK = BACK");
        clockFrameDrawn = true;
    }

    unsigned long totalSec = now / 1000;
    unsigned int h = totalSec / 3600, m = (totalSec % 3600) / 60, s = totalSec % 60;
    char buf[16];
    snprintf(buf, sizeof(buf), "%02u:%02u:%02u", h, m, s);

    display.fillRect(10, 62, 108, 24, UI_CARD);
    display.drawText(buf, 16, 66, 2, UI_TEXT);
}

// ---------- Wait screen ----------
void RotaryMenu::drawWait() {
    static unsigned long lastDraw = 0;
    static uint8_t frame = 0;
    unsigned long now = millis();

    if (!waitFrameDrawn) {
        drawHeader("MAI CORE");
        display.fillRoundRect(6, 36, 116, 100, 8, UI_CARD);
        display.drawRoundRect(6, 36, 116, 100, 8, UI_SOFT);
        display.drawText("PLEASE WAIT", 31, 90, 1, UI_TEXT);
        display.drawText("PROCESSING", 34, 122, 1, UI_HOT);
        sparkle(20, 50, UI_PINK);
        sparkle(108, 50, UI_PINK);
        drawFooter("CLICK = BACK");
        waitFrameDrawn = true;
        lastDraw = 0;
    }

    if (lastDraw != 0 && now - lastDraw < 180) return;
    lastDraw = now;
    frame = (frame + 1) % 12;

    bool pulse = (frame == 0 || frame == 1 || frame == 10 || frame == 11);
    display.fillRect(40, 44, 48, 42, UI_CARD);
    drawHeart(64, 58, pulse);

    static const char* dots[4] = {".", "..", "...", "...."};
    const char* d = dots[(frame / 3) % 4];
    display.fillRect(36, 102, 56, 18, UI_CARD);
    display.drawText(d, (128 - (int)strlen(d) * 12) / 2, 102, 2, UI_HOT);
}

// ---------- Audio screen ----------
static void drawEqualizer()
{
    display.fillRect(10, 48, 42, 22, UI_CARD);
    uint32_t t = millis() / 120;
    for (int i = 0; i < 5; i++) {
        int h = 3 + (int)((t * (i + 3) + i * 7) % 14);
        display.fillRoundRect(14 + i * 7, 66 - h, 4, h, 2, (i % 2) ? UI_PINK : UI_HOT);
    }
}

void RotaryMenu::drawAudioScreen() {
    drawHeader("AUDIO");

    // now-playing card
    display.fillRoundRect(6, 32, 116, 58, 8, UI_CARD);
    display.drawRoundRect(6, 32, 116, 58, 8, UI_SOFT);

    // file name without extension, shortened to fit
    char name[19];
    strncpy(name, audio.currentName(), sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';
    char* dot = strrchr(name, '.');
    if (dot) *dot = '\0';
    display.drawText(name, 12, 38, 1, UI_TEXT);

    display.drawText("PLAYING", 56, 56, 1, UI_HOT);
    miniHeart(106, 59, UI_PINK);

    // volume card
    display.fillRoundRect(6, 96, 116, 40, 8, UI_CARD);
    display.drawRoundRect(6, 96, 116, 40, 8, UI_SOFT);
    display.drawText("VOLUME", 12, 102, 1, UI_TEXT);

    drawFooter("TURN=VOL CLICK=STOP");

    audioShownProgress = -1;
    audioShownVolume   = -1;
    updateAudioScreen();
}

void RotaryMenu::updateAudioScreen() {
    static unsigned long lastEq = 0;
    unsigned long now = millis();

    if (now - lastEq >= 130) {
        lastEq = now;
        drawEqualizer();
    }

    int p = audio.progress();
    int v = audio.volume();

    if (p != audioShownProgress) {
        audioShownProgress = p;
        display.fillRect(10, 70, 108, 16, UI_CARD);
        drawBar(14, 76, 100, 6, p, UI_HOT);
    }

    if (v != audioShownVolume) {
        audioShownVolume = v;
        display.fillRect(10, 100, 108, 30, UI_CARD);
        display.drawText("VOLUME", 12, 102, 1, UI_TEXT);

        char buf[8];
        snprintf(buf, sizeof(buf), "%d", v);
        display.drawText(buf, 116 - (int)strlen(buf) * 6, 102, 1, UI_HOT);

        drawBar(14, 118, 100, 6, v, UI_PINK);
    }
}

// ---------- helpers ----------
void RotaryMenu::showSelected() {
    if (selected < 0 || selected >= itemCount) return;
    const char* path = itemPaths[selected];
    if (itemIsGIF[selected]) {
        if (media.playGIF(path)) {
            mediaPlaying = true;
            state = MEDIA_SCREEN;
        }
    } else {
        if (media.showImage(path)) {
            mediaPlaying = false;
            state = MEDIA_SCREEN;
        }
    }
}

void RotaryMenu::drawHeart(int x, int y, bool big) {
    if (big) {
        display.fillCircle(x - 6, y - 4, 7, UI_HOT);
        display.fillCircle(x + 6, y - 4, 7, UI_HOT);
        display.fillTriangle(x - 13, y - 1, x + 13, y - 1, x, y + 16, UI_HOT);
        display.fillCircle(x - 8, y - 7, 2, UI_CARD);
    } else {
        display.fillCircle(x - 4, y - 3, 5, UI_PINK);
        display.fillCircle(x + 4, y - 3, 5, UI_PINK);
        display.fillTriangle(x - 9, y - 1, x + 9, y - 1, x, y + 10, UI_PINK);
        display.fillCircle(x - 6, y - 5, 1, UI_CARD);
    }
}

void RotaryMenu::drawTextSafe(const char* text, int x, int y, int size) {
    if (text) display.drawText(String(text), x, y, size, UI_TEXT);
}
