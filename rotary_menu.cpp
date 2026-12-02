#include "rotary_menu.h"
#include <Arduino.h>
#include <SD.h>
#include <SPI.h>
#include <WiFi.h>
#include "driver/gpio.h"
#include "esp_timer.h"
#include "config.h"
#include "display.h"
#include "storage.h"
#include "media.h"
#include "mai_network.h"
#include "system.h"
#if MAI_ENABLE_AUDIO
#include "audio.h"
#endif

RotaryMenu rotaryMenu;

#define MENU_VISIBLE_ITEMS 6
#define MENU_ITEM_HEIGHT   18
#define MENU_START_Y       33
#define BUTTON_DEBOUNCE    250
#define FAST_TURN_MS       70

// =====================================================
// THEME
// =====================================================

#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

#if MAI_THEME == 1
// ---- light pink (sakura) ----
#define UI_BG      RGB565(255, 235, 242)   // page background
#define UI_BG2     RGB565(255, 214, 228)   // footer strip
#define UI_CARD    RGB565(255, 255, 255)   // cards
#define UI_SOFT    RGB565(248, 187, 208)   // borders, tracks
#define UI_PINK    RGB565(255, 143, 177)   // header, selected card
#define UI_HOT     RGB565(240, 98, 146)    // accents, icons, bars
#define UI_TEXT    RGB565(136, 14, 79)     // text
#define UI_SHADOW  RGB565(173, 20, 87)     // text shadow
#else
// ---- dark purple ----
#define UI_BG      RGB565(20, 14, 36)
#define UI_BG2     RGB565(32, 22, 56)
#define UI_CARD    RGB565(38, 28, 64)
#define UI_SOFT    RGB565(78, 58, 124)
#define UI_PINK    RGB565(124, 77, 255)
#define UI_HOT     RGB565(196, 150, 255)
#define UI_TEXT    RGB565(236, 228, 255)
#define UI_SHADOW  RGB565(52, 26, 120)
#endif
#define UI_WHITE   0xFFFF

// state of the audio screen / static frames
static int  audioShownProgress = -1;
static int  audioShownVolume   = -1;
static bool clockFrameDrawn    = false;
static bool waitFrameDrawn     = false;

// =====================================================
// MAIN MENU ENTRIES (built at start-up)
// =====================================================

enum { ACT_IMAGES, ACT_GIFS, ACT_SLIDES, ACT_AUDIO, ACT_INFO, ACT_CLOCK, ACT_WAIT };
enum { ICON_HEART, ICON_SPARKLE, ICON_PLAY, ICON_NOTE, ICON_INFO, ICON_CLOCK, ICON_DOTS };

struct MainEntry { const char* name; uint8_t icon; uint8_t action; };

static MainEntry mainItems[8];
static uint8_t   mainCount = 0;

static void buildMainItems()
{
    mainCount = 0;
    mainItems[mainCount++] = { "IMAGES", ICON_HEART,   ACT_IMAGES };
    mainItems[mainCount++] = { "GIFS",   ICON_SPARKLE, ACT_GIFS   };
    mainItems[mainCount++] = { "SLIDES", ICON_PLAY,    ACT_SLIDES };
#if MAI_ENABLE_AUDIO
    mainItems[mainCount++] = { "AUDIO",  ICON_NOTE,    ACT_AUDIO  };
#endif
    mainItems[mainCount++] = { "INFO",   ICON_INFO,    ACT_INFO   };
    mainItems[mainCount++] = { "CLOCK",  ICON_CLOCK,   ACT_CLOCK  };
    mainItems[mainCount++] = { "WAIT",   ICON_DOTS,    ACT_WAIT   };
}

static int mainIndexOf(uint8_t action)
{
    for (uint8_t i = 0; i < mainCount; i++) {
        if (mainItems[i].action == action) return i;
    }
    return 0;
}

// =====================================================
// REMOTE REQUESTS (filled by the web server task, handled in update())
// =====================================================

#define REQ_PLAY     1
#define REQ_STOP     2
#define REQ_SLIDE    4

static volatile uint8_t  reqFlags    = 0;
static char              reqPath[96] = "";
static volatile uint16_t reqInterval = SLIDESHOW_DEFAULT_SEC;
static volatile bool     reqGifs     = false;
static volatile bool     reqShuffle  = false;
static volatile uint32_t restartAt   = 0;

static portMUX_TYPE reqMux = portMUX_INITIALIZER_UNLOCKED;

// =====================================================
// ENCODER (interrupt driven)
//
// One step per CLK rising edge, direction from DT, evaluated inside the
// interrupt so it stays correct while the display redraws or the SD is read.
// =====================================================

static volatile int32_t encSteps  = 0;
static volatile int64_t encLastUs = 0;

static portMUX_TYPE encMux = portMUX_INITIALIZER_UNLOCKED;

static volatile uint8_t encLastState = 0;

static void IRAM_ATTR encoderISR()
{
    uint8_t clk = gpio_get_level((gpio_num_t)ROTARY_CLK);
    uint8_t dt  = gpio_get_level((gpio_num_t)ROTARY_DT);
    uint8_t state = (clk << 1) | dt;

    // debounce
    int64_t now = esp_timer_get_time();
    if (now - encLastUs < ROTARY_DEBOUNCE_US) return;
    encLastUs = now;

    // Quadrature state machine: every valid transition = one detent step
    // CW / forward:  00->10, 10->11, 11->01, 01->00
    // CCW / back:    00->01, 01->11, 11->10, 10->00
    if ((encLastState == 0 && state == 2) ||
        (encLastState == 2 && state == 3) ||
        (encLastState == 3 && state == 1) ||
        (encLastState == 1 && state == 0)) {
        encSteps++;   // forward
    } else if ((encLastState == 0 && state == 1) ||
               (encLastState == 1 && state == 3) ||
               (encLastState == 3 && state == 2) ||
               (encLastState == 2 && state == 0)) {
        encSteps--;   // back
    }

    encLastState = state;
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
    drawTextShadow(title, (128 - w) / 2, 5, 2, UI_WHITE, UI_SHADOW);
    sparkle(8, 12, UI_WHITE);
    sparkle(120, 12, UI_WHITE);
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

// icons fit in an 11x11 box around (cx, cy)
static void drawIcon(int which, int cx, int cy, uint16_t fg)
{
    switch (which) {
        case ICON_HEART:
            display.fillCircle(cx - 2, cy - 2, 3, fg);
            display.fillCircle(cx + 2, cy - 2, 3, fg);
            display.fillTriangle(cx - 5, cy - 1, cx + 5, cy - 1, cx, cy + 5, fg);
            break;
        case ICON_SPARKLE:
            display.fillTriangle(cx, cy - 5, cx - 2, cy, cx + 2, cy, fg);
            display.fillTriangle(cx, cy + 5, cx - 2, cy, cx + 2, cy, fg);
            display.fillTriangle(cx - 5, cy, cx, cy - 2, cx, cy + 2, fg);
            display.fillTriangle(cx + 5, cy, cx, cy - 2, cx, cy + 2, fg);
            break;
        case ICON_PLAY:
            display.fillTriangle(cx - 3, cy - 5, cx - 3, cy + 5, cx + 5, cy, fg);
            break;
        case ICON_NOTE:
            display.fillCircle(cx - 2, cy + 3, 2, fg);
            display.fillRect(cx, cy - 5, 2, 9, fg);
            display.fillRect(cx, cy - 5, 4, 2, fg);
            break;
        case ICON_INFO:
            display.drawCircle(cx, cy, 5, fg);
            display.fillCircle(cx, cy - 2, 1, fg);
            display.fillRect(cx - 1, cy, 2, 4, fg);
            break;
        case ICON_CLOCK:
            display.drawCircle(cx, cy, 5, fg);
            display.drawLine(cx, cy, cx, cy - 3, fg);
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

// file name without the extension, cut to maxChars
static void shortLabel(const char* name, char* out, size_t maxChars)
{
    size_t len = strlen(name);
    const char* dot = strrchr(name, '.');
    if (dot && dot != name) len = (size_t)(dot - name);
    if (len > maxChars) len = maxChars;
    memcpy(out, name, len);
    out[len] = '\0';
}

// =====================================================
// CONSTRUCTOR / BEGIN
// =====================================================

RotaryMenu::RotaryMenu()
{
    state = MAIN_MENU;
    previousMenuState = MAIN_MENU;
    previousSelected = 0;
    itemCount = 0;
    listTruncated = false;
    selected = 0;

    slideGifs = false;
    slideShuffle = false;
    slideIntervalMs = SLIDESHOW_DEFAULT_SEC * 1000UL;
    slideLastChange = 0;
    slideIndex = 0;

    mediaPlaying = false;
    lastSW  = HIGH;
    lastButtonTime = 0;
    lastRotateTime = 0;

    itemNames[0][0] = '\0';
}

void RotaryMenu::begin()
{
    Serial.println();
    Serial.println("====================");
    Serial.println("ROTARY MENU");
    Serial.println("====================");

    pinMode(ROTARY_CLK, INPUT);
    pinMode(ROTARY_DT, INPUT);
    pinMode(ROTARY_SW, INPUT_PULLUP);

    lastSW = digitalRead(ROTARY_SW);

    encSteps = 0;
    encLastUs = 0;
    encLastState = (gpio_get_level((gpio_num_t)ROTARY_CLK) << 1) | gpio_get_level((gpio_num_t)ROTARY_DT);
    attachInterrupt(digitalPinToInterrupt(ROTARY_CLK), encoderISR, CHANGE);

    buildMainItems();

    state = MAIN_MENU;
    selected = 0;
    drawMainMenu();
}

// =====================================================
// REMOTE REQUESTS
// =====================================================

void RotaryMenu::requestPlay(const char* path)
{
    if (!path) return;
    portENTER_CRITICAL(&reqMux);
    strncpy(reqPath, path, sizeof(reqPath) - 1);
    reqPath[sizeof(reqPath) - 1] = '\0';
    reqFlags = (uint8_t)((reqFlags & ~(REQ_STOP | REQ_SLIDE)) | REQ_PLAY);
    portEXIT_CRITICAL(&reqMux);
}

void RotaryMenu::requestStop()
{
    portENTER_CRITICAL(&reqMux);
    reqFlags = REQ_STOP;
    portEXIT_CRITICAL(&reqMux);
}

void RotaryMenu::requestSlideshow(bool gifs, uint16_t intervalSec, bool shuffle)
{
    portENTER_CRITICAL(&reqMux);
    reqGifs = gifs;
    reqInterval = intervalSec;
    reqShuffle = shuffle;
    reqFlags = (uint8_t)((reqFlags & ~(REQ_STOP | REQ_PLAY)) | REQ_SLIDE);
    portEXIT_CRITICAL(&reqMux);
}

void RotaryMenu::requestRestart()
{
    restartAt = millis() + 800;     // let the HTTP answer go out first
    if (restartAt == 0) restartAt = 1;
}

const char* RotaryMenu::screenName()
{
    switch (state) {
        case MAIN_MENU:        return "menu";
        case IMAGE_MENU:       return "images";
        case GIF_MENU:         return "gifs";
        case SLIDESHOW_SCREEN: return "slideshow";
        case INFO_SCREEN:      return "info";
        case CLOCK_SCREEN:     return "clock";
        case WAIT_SCREEN:      return "wait";
        case MEDIA_SCREEN:     return "media";
        case AUDIO_MENU:       return "audio-menu";
        case AUDIO_SCREEN:     return "audio";
    }
    return "menu";
}

RotaryMenu::SlideInfo RotaryMenu::slideshowInfo()
{
    SlideInfo s;
    s.active      = (state == SLIDESHOW_SCREEN);
    s.gifs        = slideGifs;
    s.intervalSec = (uint16_t)(slideIntervalMs / 1000UL);
    s.shuffle     = slideShuffle;
    s.index       = (uint16_t)slideIndex;
    s.total       = itemCount;
    return s;
}

void RotaryMenu::processRequests()
{
    if (restartAt && (int32_t)(millis() - restartAt) >= 0) {
        Serial.println("Restarting...");
        ESP.restart();
    }

    if (!reqFlags) return;

    uint8_t flags;
    char path[96];
    bool gifs, shuffle;
    uint16_t interval;

    portENTER_CRITICAL(&reqMux);
    flags = reqFlags;
    reqFlags = 0;
    strncpy(path, reqPath, sizeof(path) - 1);
    path[sizeof(path) - 1] = '\0';
    gifs = reqGifs;
    shuffle = reqShuffle;
    interval = reqInterval;
    portEXIT_CRITICAL(&reqMux);

    if (flags & REQ_STOP) {
        media.stop();
#if MAI_ENABLE_AUDIO
        audio.stop();
#endif
        state = MAIN_MENU;
        selected = 0;
        drawMainMenu();
    }

    if (flags & REQ_PLAY) {
        bool isGif = (strncmp(path, GIF_FOLDER "/", strlen(GIF_FOLDER) + 1) == 0);
        bool ok = isGif ? media.playGIF(path) : media.showImage(path);
        if (ok) {
            previousMenuState = MAIN_MENU;
            previousSelected = 0;
            mediaPlaying = isGif;
            state = MEDIA_SCREEN;
        }
    }

    if (flags & REQ_SLIDE) {
        startSlideshow(gifs, interval, shuffle);
    }
}

// =====================================================
// UPDATE
// =====================================================

void RotaryMenu::update()
{
    processRequests();

    switch (state) {

    case MEDIA_SCREEN:
        rotationStep();                 // discard turns on this screen
        if (buttonPressed()) {
            media.stop();
            mediaPlaying = false;
            delay(150);
            if (previousMenuState == MAIN_MENU) {
                state = MAIN_MENU;
                selected = 0;
                drawMainMenu();
            } else {
                state = previousMenuState;
                selected = previousSelected;
                drawFileMenu();
            }
        }
        return;

    case SLIDESHOW_SCREEN: {
        int step = rotationStep();
        if (buttonPressed()) {
            media.stop();
            delay(150);
            backToMain(ACT_SLIDES);
            return;
        }
        if (step != 0) {
            slideAdvance(step);
        } else if (millis() - slideLastChange >= slideIntervalMs) {
            slideAdvance(1);
        }
        return;
    }

    case INFO_SCREEN:
        rotationStep();
        drawInfo(false);
        if (buttonPressed()) {
            delay(150);
            backToMain(ACT_INFO);
        }
        return;

    case CLOCK_SCREEN:
        rotationStep();
        drawClock();
        if (buttonPressed()) {
            delay(150);
            backToMain(ACT_CLOCK);
        }
        return;

    case WAIT_SCREEN:
        rotationStep();
        drawWait();
        if (buttonPressed()) {
            delay(150);
            backToMain(ACT_WAIT);
        }
        return;

#if MAI_ENABLE_AUDIO
    case AUDIO_SCREEN: {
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
#endif

    default:
        break;
    }

    handleRotation();
    handleButton();
}

void RotaryMenu::backToMain(uint8_t action)
{
    state = MAIN_MENU;
    selected = mainIndexOf(action);
    drawMainMenu();
}

// =====================================================
// BUTTON & ROTATION
// =====================================================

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

    if (s > 6)  s = 6;
    if (s < -6) s = -6;

#if ROTARY_REVERSED
    s = -s;
#endif
    return (int)s;
}

void RotaryMenu::handleRotation()
{
    int maxItems = (state == MAIN_MENU) ? (int)mainCount : (int)itemCount + 1;   // +1 for BACK
    if (maxItems <= 0) return;

    int steps = rotationStep();
    if (steps == 0) return;

    // long lists: turning fast jumps further
    unsigned long now = millis();
    if (state != MAIN_MENU && maxItems > 20 && (now - lastRotateTime) < FAST_TURN_MS) {
        steps *= 3;
    }
    lastRotateTime = now;

    selected = ((selected + steps) % maxItems + maxItems) % maxItems;

    if (state == MAIN_MENU) drawMainMenu();
    else drawFileMenu();
}

void RotaryMenu::handleButton()
{
    if (!buttonPressed()) return;

    if (state == MAIN_MENU) {
        switch (mainItems[selected].action) {
            case ACT_IMAGES: openList(IMAGE_MENU); break;
            case ACT_GIFS:   openList(GIF_MENU);   break;
            case ACT_SLIDES: startSlideshow(false, SLIDESHOW_DEFAULT_SEC, false); break;
#if MAI_ENABLE_AUDIO
            case ACT_AUDIO:  openList(AUDIO_MENU); break;
#endif
            case ACT_INFO:
                state = INFO_SCREEN;
                drawInfo(true);
                break;
            case ACT_CLOCK:
                state = CLOCK_SCREEN;
                clockFrameDrawn = false;
                drawClock();
                break;
            case ACT_WAIT:
                state = WAIT_SCREEN;
                waitFrameDrawn = false;
                drawWait();
                break;
        }
        return;
    }

    if (state == IMAGE_MENU || state == GIF_MENU) {
        if (selected == (int)itemCount) {                 // BACK
            backToMain(state == IMAGE_MENU ? ACT_IMAGES : ACT_GIFS);
        } else {
            previousMenuState = state;                    // remember for the way back
            previousSelected  = selected;
            showSelected();
        }
        return;
    }

#if MAI_ENABLE_AUDIO
    if (state == AUDIO_MENU) {
        if (selected == (int)itemCount) {                 // BACK
            backToMain(ACT_AUDIO);
        } else {
            previousSelected = selected;
            char path[96];
            buildPath(AUDIO_FOLDER, selected, path, sizeof(path));
            if (audio.play(path)) {
                state = AUDIO_SCREEN;
                drawAudioScreen();
            }
        }
    }
#endif
}

// =====================================================
// FILE LISTS
// =====================================================

void RotaryMenu::scanFolder(const char* folder, const char* ext)
{
    itemCount = 0;
    listTruncated = false;

    File dir = SD.open(folder);
    if (!dir) return;
    if (!dir.isDirectory()) { dir.close(); return; }

    size_t extLen = strlen(ext);

    File file = dir.openNextFile();
    while (file) {
        if (!file.isDirectory()) {
            const char* fullName = file.name();
            const char* slash = strrchr(fullName, '/');
            const char* filename = slash ? slash + 1 : fullName;
            size_t len = strlen(filename);

            if (filename[0] != '.' && len > extLen && len < NAME_LEN &&
                strcasecmp(filename + len - extLen, ext) == 0) {

                if (itemCount >= MAX_MENU_ITEMS) {
                    listTruncated = true;
                    file.close();
                    break;
                }
                strcpy(itemNames[itemCount], filename);
                itemCount++;
            }
        }
        file.close();
        file = dir.openNextFile();
    }
    dir.close();
}

// alphabetical, ignoring case
void RotaryMenu::sortItems()
{
    char tmp[NAME_LEN];

    for (uint16_t i = 1; i < itemCount; i++) {
        memcpy(tmp, itemNames[i], NAME_LEN);

        int j = (int)i - 1;
        while (j >= 0 && strcasecmp(itemNames[j], tmp) > 0) {
            memcpy(itemNames[j + 1], itemNames[j], NAME_LEN);
            j--;
        }
        memcpy(itemNames[j + 1], tmp, NAME_LEN);
    }
}

const char* RotaryMenu::folderFor(MenuState which)
{
    if (which == GIF_MENU)   return GIF_FOLDER;
    if (which == AUDIO_MENU) return AUDIO_FOLDER;
    return IMAGE_FOLDER;
}

void RotaryMenu::buildPath(const char* folder, int index, char* out, size_t n)
{
    snprintf(out, n, "%s/%s", folder, itemNames[index]);
}

void RotaryMenu::openList(MenuState which)
{
    drawLoading("SCANNING FILES");

    const char* ext = (which == AUDIO_MENU) ? ".wav" : ".bin";
    scanFolder(folderFor(which), ext);
    sortItems();

    state = which;
    selected = 0;
    drawFileMenu();
}

void RotaryMenu::showSelected()
{
    if (selected < 0 || selected >= (int)itemCount) return;

    char path[96];
    buildPath(folderFor(state), selected, path, sizeof(path));

    if (state == GIF_MENU) {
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

// =====================================================
// SLIDESHOW
// =====================================================

void RotaryMenu::startSlideshow(bool gifs, uint16_t intervalSec, bool shuffle)
{
    media.stop();
    drawLoading("SCANNING FILES");

    scanFolder(gifs ? GIF_FOLDER : IMAGE_FOLDER, ".bin");
    sortItems();

    if (itemCount == 0) {
        drawLoading("NO FILES FOUND");
        delay(1200);
        backToMain(ACT_SLIDES);
        return;
    }

    if (intervalSec < 2) intervalSec = 2;
    if (intervalSec > 3600) intervalSec = 3600;

    slideGifs = gifs;
    slideShuffle = shuffle;
    slideIntervalMs = (unsigned long)intervalSec * 1000UL;
    slideIndex = shuffle ? (int)random(itemCount) : 0;

    state = SLIDESHOW_SCREEN;

    // the first slide; if it fails, move on to the next one
    if (!slideShow(slideIndex)) {
        slideAdvance(1);
    }
}

bool RotaryMenu::slideShow(int index)
{
    char path[96];
    buildPath(slideGifs ? GIF_FOLDER : IMAGE_FOLDER, index, path, sizeof(path));

    bool ok = slideGifs ? media.playGIF(path) : media.showImage(path);
    slideLastChange = millis();
    return ok;
}

// step: +1 / -1 (or more). A file that fails to open is skipped.
void RotaryMenu::slideAdvance(int step)
{
    int n = (int)itemCount;
    if (n <= 0) return;

    for (int tries = 0; tries < n && tries < 6; tries++) {
        int next;

        if (slideShuffle && step > 0) {
            next = (int)random(n);
            if (n > 1 && next == slideIndex) next = (next + 1) % n;
        } else {
            next = ((slideIndex + step) % n + n) % n;
        }

        slideIndex = next;
        if (slideShow(slideIndex)) return;

        step = (step < 0) ? -1 : 1;       // keep moving in the same direction
    }

    // nothing could be shown
    media.stop();
    backToMain(ACT_SLIDES);
}

// =====================================================
// MAIN MENU
// =====================================================

void RotaryMenu::drawMainMenu()
{
    drawHeader("MAI CORE");

    const int step  = (mainCount <= 6) ? 17 : 15;
    const int cardH = step - 3;

    for (uint8_t i = 0; i < mainCount; i++) {
        int y = 34 + i * step;
        bool sel = ((int)i == selected);

        drawCard(6, y, 116, cardH, sel);
        drawIcon(mainItems[i].icon, 20, y + cardH / 2, sel ? UI_WHITE : UI_HOT);

        int ty = y + (cardH - 8) / 2;
        if (sel) {
            drawTextShadow(mainItems[i].name, 36, ty, 1, UI_WHITE, UI_SHADOW);
            miniHeart(108, y + cardH / 2 - 1, UI_WHITE);
        } else {
            display.drawText(mainItems[i].name, 36, ty, 1, UI_TEXT);
        }
    }

    drawFooter("TURN + CLICK");
}

// =====================================================
// FILE MENUS (images, gifs, audio)
// =====================================================

void RotaryMenu::drawLoading(const char* text)
{
    drawHeader("LOADING");
    display.fillRoundRect(6, 56, 116, 50, 8, UI_CARD);
    display.drawRoundRect(6, 56, 116, 50, 8, UI_SOFT);

    int w = (int)strlen(text) * 6;
    display.drawText(text, (128 - w) / 2, 76, 1, UI_TEXT);

    miniHeart(52, 92, UI_SOFT);
    miniHeart(64, 92, UI_PINK);
    miniHeart(76, 92, UI_SOFT);
    drawFooter("PLEASE WAIT");
}

void RotaryMenu::drawFileMenu()
{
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

    int total = (int)itemCount + 1;                 // files + BACK
    int first = selected - 2;
    if (first > total - MENU_VISIBLE_ITEMS) first = total - MENU_VISIBLE_ITEMS;
    if (first < 0) first = 0;

    for (int row = 0; row < MENU_VISIBLE_ITEMS; row++) {
        int index = first + row;
        if (index >= total) break;

        int y = MENU_START_Y + row * MENU_ITEM_HEIGHT;
        bool sel  = (index == selected);
        bool back = (index == (int)itemCount);

        drawCard(4, y, 116, 16, sel);

        if (sel) miniHeart(12, y + 6, UI_WHITE);
        else     display.fillCircle(12, y + 8, 2, UI_SOFT);

        char label[20];
        if (back) strcpy(label, "< BACK");
        else      shortLabel(itemNames[index], label, 15);

        if (sel) drawTextShadow(label, 22, y + 4, 1, UI_WHITE, UI_SHADOW);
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

    char foot[28];
    if (selected == (int)itemCount) {
        strcpy(foot, "CLICK = BACK");
    } else {
        snprintf(foot, sizeof(foot), "%d/%d%s CLICK = OPEN", selected + 1, (int)itemCount,
                 listTruncated ? "+" : "");
    }
    drawFooter(foot);
}

// =====================================================
// INFO SCREEN
// =====================================================

void RotaryMenu::drawInfo(bool full)
{
    static unsigned long last = 0;
    unsigned long now = millis();

    if (!full && now - last < 1000) return;
    last = now;

    static const char* labels[7] = { "IP", "AP", "NET", "SD", "RAM", "UP", "VER" };

    if (full) {
        drawHeader("INFO");
        display.fillRoundRect(6, 32, 116, 106, 8, UI_CARD);
        display.drawRoundRect(6, 32, 116, 106, 8, UI_SOFT);
        for (int i = 0; i < 7; i++) {
            display.drawText(labels[i], 8, 38 + i * 14, 1, UI_HOT);
        }
        drawFooter("CLICK = BACK");
    }

    char v[7][24];

    // IP (home network) and AP (own hotspot)
    String ip = network.getIP();
    snprintf(v[0], sizeof(v[0]), "%s", network.connected() ? ip.c_str() : "no wifi");
    String apip = network.getAPIP();
    snprintf(v[1], sizeof(v[1]), "%s", apip.c_str());

    // network name and signal
    if (network.connected()) {
        String ssid = network.getSSID();
        snprintf(v[2], sizeof(v[2]), "%.8s %ddBm", ssid.c_str(), network.getRSSI());
    } else {
        snprintf(v[2], sizeof(v[2]), "-");
    }

    // SD card
    uint64_t total = 0, used = 0;
    if (storage.getSpace(total, used)) {
        snprintf(v[3], sizeof(v[3]), "%.1f/%.1f GB", used / 1073741824.0, total / 1073741824.0);
    } else {
        snprintf(v[3], sizeof(v[3]), "no card");
    }

    snprintf(v[4], sizeof(v[4]), "%u KB free", (unsigned)(systemInfo.freeRAM() / 1024));

    unsigned long sec = systemInfo.uptime();
    snprintf(v[5], sizeof(v[5]), "%02lu:%02lu:%02lu", sec / 3600, (sec % 3600) / 60, sec % 60);

    snprintf(v[6], sizeof(v[6]), "v%s", MAI_VERSION);

    for (int i = 0; i < 7; i++) {
        display.fillRect(30, 37 + i * 14, 91, 10, UI_CARD);
        display.drawText(v[i], 31, 38 + i * 14, 1, UI_TEXT);
    }
}

// =====================================================
// CLOCK SCREEN
// =====================================================

void RotaryMenu::drawClock()
{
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
        drawFooter("CLICK = BACK");
        clockFrameDrawn = true;
    }

    // Real time + date from NTP when Wi-Fi is up, otherwise uptime
    if (systemInfo.ntpReady()) {
        String dt = systemInfo.getDateTime();   // "Wed 14:30  2026-12-02"
        String tm = systemInfo.getTimeString(); // "14:30"

        display.fillRect(10, 50, 108, 26, UI_CARD);
        display.drawText(tm.c_str(), 22, 54, 2, UI_TEXT);

        int w = (int)dt.length() * 6;
        display.drawText(dt.c_str(), (128 - w) / 2, 84, 1, UI_HOT);

        // Weather + temperature if available
        int temp = systemInfo.getTemperature();
        String desc = systemInfo.getWeatherDesc();
        if (temp > -1000 && desc.length()) {
            char wbuf[32];
            snprintf(wbuf, sizeof(wbuf), "%s %d.%dC", desc.c_str(), temp / 10, temp % 10);
            int ww = (int)strlen(wbuf) * 6;
            display.fillRect(10, 100, 108, 14, UI_CARD);
            display.drawText(wbuf, (128 - ww) / 2, 102, 1, UI_HOT);
        }
    } else {
        unsigned long totalSec = now / 1000;
        unsigned int h = totalSec / 3600, m = (totalSec % 3600) / 60, s = totalSec % 60;
        char buf[16];
        snprintf(buf, sizeof(buf), "%02u:%02u:%02u", h, m, s);

        display.fillRect(10, 62, 108, 24, UI_CARD);
        display.drawText(buf, 16, 66, 2, UI_TEXT);

        int w = (int)strlen("NO NTP") * 6;
        display.drawText("NO NTP", (128 - w) / 2, 94, 1, UI_HOT);
    }
}

// =====================================================
// WAIT SCREEN
// =====================================================

void RotaryMenu::drawWait()
{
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

void RotaryMenu::drawHeart(int x, int y, bool big)
{
    if (big) {
        display.fillCircle(x - 6, y - 4, 7, UI_HOT);
        display.fillCircle(x + 6, y - 4, 7, UI_HOT);
        display.fillTriangle(x - 13, y - 1, x + 13, y - 1, x, y + 16, UI_HOT);
        display.fillCircle(x - 8, y - 7, 2, UI_WHITE);
    } else {
        display.fillCircle(x - 4, y - 3, 5, UI_PINK);
        display.fillCircle(x + 4, y - 3, 5, UI_PINK);
        display.fillTriangle(x - 9, y - 1, x + 9, y - 1, x, y + 10, UI_PINK);
        display.fillCircle(x - 6, y - 5, 1, UI_WHITE);
    }
}

// =====================================================
// AUDIO SCREEN (only when audio is enabled)
// =====================================================

#if MAI_ENABLE_AUDIO

static void drawEqualizer()
{
    display.fillRect(10, 48, 42, 22, UI_CARD);
    uint32_t t = millis() / 120;
    for (int i = 0; i < 5; i++) {
        int h = 3 + (int)((t * (i + 3) + i * 7) % 14);
        display.fillRoundRect(14 + i * 7, 66 - h, 4, h, 2, (i % 2) ? UI_PINK : UI_HOT);
    }
}

void RotaryMenu::drawAudioScreen()
{
    drawHeader("AUDIO");

    display.fillRoundRect(6, 32, 116, 58, 8, UI_CARD);
    display.drawRoundRect(6, 32, 116, 58, 8, UI_SOFT);

    char name[19];
    shortLabel(audio.currentName(), name, sizeof(name) - 1);
    display.drawText(name, 12, 38, 1, UI_TEXT);

    display.drawText("PLAYING", 56, 56, 1, UI_HOT);
    miniHeart(106, 59, UI_PINK);

    display.fillRoundRect(6, 96, 116, 40, 8, UI_CARD);
    display.drawRoundRect(6, 96, 116, 40, 8, UI_SOFT);
    display.drawText("VOLUME", 12, 102, 1, UI_TEXT);

    drawFooter("TURN=VOL CLICK=STOP");

    audioShownProgress = -1;
    audioShownVolume   = -1;
    updateAudioScreen();
}

void RotaryMenu::updateAudioScreen()
{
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

#else

void RotaryMenu::drawAudioScreen() {}
void RotaryMenu::updateAudioScreen() {}

#endif
