#include "rotary_menu.h"
#include <Arduino.h>
#include <SD.h>
#include <SPI.h>
#include "config.h"
#include "display.h"
#include "storage.h"
#include "media.h"
#if MAI_ENABLE_AUDIO
#include "audio.h"
#endif
#include <string.h>

RotaryMenu rotaryMenu;

#define MENU_VISIBLE_ITEMS 6
#define MENU_ITEM_HEIGHT   18
#define MENU_START_Y       31
#define BUTTON_DEBOUNCE    250
#define ROTATE_DEBOUNCE    30

#define UI_BLACK       ST77XX_BLACK
#define UI_WHITE       ST77XX_WHITE
#define UI_PINK        0xF81F
#define UI_LIGHT_PINK  0xFDD7
#define UI_RED         0xF800
#define UI_DARK_RED    0x7800
#define UI_SOFT_RED    0xE104

// audio screen: last values drawn (to redraw only what changed)
static int audioShownProgress = -1;
static int audioShownVolume   = -1;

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

    for (uint16_t i = 0; i < MAX_ITEMS; i++) {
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

    state = MAIN_MENU;
    selected = 0;
    drawMainMenu();
}

// ---------- update ----------
void RotaryMenu::update()
{
    if (state == MEDIA_SCREEN) {
        // media.update() is called once from the main loop, not here.
        // A non-looping GIF may finish by itself; leave its viewer screen then.
        if (!media.isPlaying() && media.currentPath()[0] == '\0') {
            externalMediaStopped();
            return;
        }
        if (buttonPressed()) {
            media.stop();
            mediaPlaying = false;
            delay(120);
            state = previousMenuState;
            selected = previousSelected;
            if (state == MAIN_MENU) drawMainMenu();
            else drawFileMenu();
        }
        return;
    }

#if MAI_ENABLE_AUDIO
    if (state == AUDIO_SCREEN) {
        int step = rotationStep();
        if (step != 0) {
            int volume = (int)audio.volume() + step * 5;
            volume = constrain(volume, 0, 100);
            audio.setVolume((uint8_t)volume);
        }
        const bool stopped = buttonPressed();
        if (stopped) {
            audio.stop();
            delay(120);
        }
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

    if (state == CLOCK_SCREEN) {
        drawClock();
        if (buttonPressed()) {
            state = MAIN_MENU;
            selected = 0;
            delay(120);
            drawMainMenu();
        }
        return;
    }

    if (state == WAIT_SCREEN) {
        drawWait();
        if (buttonPressed()) {
            state = MAIN_MENU;
            selected = 0;
            delay(120);
            drawMainMenu();
        }
        return;
    }

    handleRotation();
    handleButton();
}

void RotaryMenu::externalMediaStarted()
{
    if (state != MEDIA_SCREEN) {
        previousMenuState = state;
        previousSelected = selected;
    }
    state = MEDIA_SCREEN;
    mediaPlaying = media.isPlaying();
}

void RotaryMenu::externalMediaStopped()
{
    if (state == MEDIA_SCREEN) {
        state = previousMenuState;
        selected = previousSelected;
        mediaPlaying = false;

        if (state == IMAGE_MENU) {
            itemCount = 0;
            scanDirectory(IMAGE_FOLDER, false);
        } else if (state == GIF_MENU) {
            itemCount = 0;
            scanDirectory(GIF_FOLDER, true);
        }
#if MAI_ENABLE_AUDIO
        else if (state == AUDIO_MENU) {
            itemCount = 0;
            scanAudio(AUDIO_FOLDER);
        }
#endif
        if (selected > (int)itemCount) selected = itemCount;
        if (state == MAIN_MENU) drawMainMenu();
        else drawFileMenu();
    }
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

void RotaryMenu::handleRotation()
{
    uint16_t maxItems = 0;
    if (state == MAIN_MENU) {
#if MAI_ENABLE_AUDIO
        maxItems = 5;
#else
        maxItems = 4;
#endif
    } else {
        maxItems = itemCount + 1; // BACK
    }
    if (maxItems == 0) return;

    const int clk = digitalRead(ROTARY_CLK);
    if (clk != lastCLK && clk == HIGH) {
        const unsigned long now = millis();
        if (now - lastRotateTime > ROTATE_DEBOUNCE) {
            const int dt = digitalRead(ROTARY_DT);
            selected += (dt != clk) ? 1 : -1;
            if (selected >= (int)maxItems) selected = 0;
            if (selected < 0) selected = (int)maxItems - 1;
            lastRotateTime = now;
            if (state == MAIN_MENU) drawMainMenu();
            else drawFileMenu();
        }
    }
    lastCLK = clk;
}

void RotaryMenu::handleButton()
{
    if (!buttonPressed()) return;

    if (state == MAIN_MENU) {
        switch (selected) {
            case 0: openImages(); break;
            case 1: openGIFs(); break;
#if MAI_ENABLE_AUDIO
            case 2: openAudio(); break;
            case 3: state = CLOCK_SCREEN; selected = 0; drawClock(); break;
            case 4: state = WAIT_SCREEN; selected = 0; drawWait(); break;
#else
            case 2: state = CLOCK_SCREEN; selected = 0; drawClock(); break;
            case 3: state = WAIT_SCREEN; selected = 0; drawWait(); break;
#endif
            default: break;
        }
        return;
    }

    if (state == IMAGE_MENU || state == GIF_MENU) {
        if (selected == itemCount) {
            state = MAIN_MENU;
            selected = 0;
            drawMainMenu();
        } else {
            previousMenuState = state;
            previousSelected = selected;
            showSelected();
        }
        return;
    }

#if MAI_ENABLE_AUDIO
    if (state == AUDIO_MENU) {
        if (selected == itemCount) {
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
#endif
}

// ---------- file scanning & menus ----------
void RotaryMenu::scanDirectory(const char* folder, bool isGIF)
{
    if (!storage.sdReady() || !storage.lock(2000)) return;
    scanDirectoryRecursive(folder, isGIF, 0);
    storage.unlock();
}

void RotaryMenu::scanDirectoryRecursive(const char* folder, bool isGIF, uint8_t depth)
{
    if (folder == nullptr || depth > 4 || itemCount >= MAX_ITEMS) return;

    File dir = SD.open(folder);
    if (!dir || !dir.isDirectory()) {
        if (dir) dir.close();
        return;
    }

    File file = dir.openNextFile();
    while (file && itemCount < MAX_ITEMS) {
        String entry = file.name();
        if (entry.length() == 0 || entry.startsWith(".")) {
            file.close();
            file = dir.openNextFile();
            continue;
        }

        String fullPath = entry;
        if (!fullPath.startsWith("/")) {
            fullPath = String(folder);
            if (!fullPath.endsWith("/")) fullPath += '/';
            fullPath += entry;
        }

        const int slash = fullPath.lastIndexOf('/');
        const String filename = fullPath.substring(slash + 1);
        if (filename.startsWith(".")) {
            file.close();
            file = dir.openNextFile();
            continue;
        }

        if (file.isDirectory()) {
            file.close();
            scanDirectoryRecursive(fullPath.c_str(), isGIF, depth + 1);
        } else {
            String lower = filename;
            lower.toLowerCase();
            const bool accepted = isGIF
                ? (lower.endsWith(".gif") || lower.endsWith(".bin"))
                : lower.endsWith(".bin");

            if (accepted && filename.length() < NAME_LEN && fullPath.length() < PATH_LEN) {
                strcpy(itemNames[itemCount], filename.c_str());
                strcpy(itemPaths[itemCount], fullPath.c_str());
                itemIsGIF[itemCount] = isGIF;
                ++itemCount;
            }
            file.close();
        }
        file = dir.openNextFile();
    }
    dir.close();
}

// Returns +1 / -1 for one encoder detent, 0 for no movement.
int RotaryMenu::rotationStep()
{
    int step = 0;
    int clk = digitalRead(ROTARY_CLK);

    if (clk != lastCLK && clk == HIGH) {
        unsigned long now = millis();
        if (now - lastRotateTime > ROTATE_DEBOUNCE) {
            int dt = digitalRead(ROTARY_DT);
            step = (dt != clk) ? 1 : -1;
            lastRotateTime = now;
        }
    }

    lastCLK = clk;
    return step;
}

#if MAI_ENABLE_AUDIO
void RotaryMenu::scanAudio(const char* folder)
{
    if (itemCount >= MAX_ITEMS || !storage.sdReady() || !storage.lock(1500)) return;
    File dir = SD.open(folder);
    if (!dir || !dir.isDirectory()) {
        if (dir) dir.close();
        storage.unlock();
        return;
    }
    File file = dir.openNextFile();
    while (file && itemCount < MAX_ITEMS) {
        if (!file.isDirectory()) {
            String fullPath = file.name();
            if (!fullPath.startsWith("/")) fullPath = String(folder) + "/" + fullPath;
            String filename = fullPath.substring(fullPath.lastIndexOf('/') + 1);
            String lower = filename;
            lower.toLowerCase();
            if (!filename.startsWith(".") && lower.endsWith(".wav") &&
                filename.length() < NAME_LEN && fullPath.length() < PATH_LEN) {
                strcpy(itemNames[itemCount], filename.c_str());
                strcpy(itemPaths[itemCount], fullPath.c_str());
                itemIsGIF[itemCount] = false;
                ++itemCount;
            }
        }
        file.close();
        file = dir.openNextFile();
    }
    dir.close();
    storage.unlock();
}
#endif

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

#if MAI_ENABLE_AUDIO
void RotaryMenu::openAudio() {
    state = AUDIO_MENU; selected = 0; itemCount = 0;
    scanAudio(AUDIO_FOLDER);
    drawFileMenu();
}
#endif

void RotaryMenu::drawMainMenu() {
    display.fill(UI_BLACK);
    display.drawLine(5,3,122,3,UI_PINK);
    drawHeart(10,11,false); drawHeart(117,11,true);
    display.drawText("MAI CORE", 32,8,2);
    display.drawLine(5,27,122,27,UI_RED);

#if MAI_ENABLE_AUDIO
    const char* names[5] = {"IMAGES", "GIFS", "AUDIO", "CLOCK", "WAIT"};
    const char* icons[5] = {"<3", "*", "))", "o", "~"};
    const uint8_t count = 5;
#else
    const char* names[4] = {"IMAGES", "GIFS", "CLOCK", "WAIT"};
    const char* icons[4] = {"<3", "*", "o", "~"};
    const uint8_t count = 4;
#endif
    for (uint8_t i = 0; i < count; ++i) {
        const int y = 39 + i * 23;
        if (selected == i) {
            display.fillRect(5, y-4, 118, 19, UI_DARK_RED);
            display.drawRect(5, y-4, 118, 19, UI_PINK);
            display.drawText(">", 10, y, 1);
        }
        display.drawText(icons[i], 25, y, 1);
        display.drawText(names[i], 55, y, 1);
    }
    display.drawLine(5,135,122,135,UI_PINK);
    display.drawText("SW = SELECT", 27, 143, 1);
}

void RotaryMenu::drawFileMenu() {
    display.fill(UI_BLACK);
#if MAI_ENABLE_AUDIO
    const char* title = (state == IMAGE_MENU) ? "IMAGES" : (state == AUDIO_MENU) ? "AUDIO" : "GIFS";
    int titleX = (state == IMAGE_MENU) ? 39 : (state == AUDIO_MENU) ? 34 : 48;
#else
    const char* title = (state == IMAGE_MENU) ? "IMAGES" : "GIFS";
    int titleX = (state == IMAGE_MENU) ? 39 : 48;
#endif
    display.drawText(title, titleX, 5, 2);
    display.drawLine(5, 25, 122, 25, UI_PINK);

    if (itemCount == 0) {
        display.drawText("NO FILES", 32, 65, 2);
        display.drawText("SW = BACK", 28, 105, 1);
        return;
    }

    uint16_t total = itemCount + 1;
    int first = selected - 2;
    if (first < 0) first = 0;
    if (first > total - MENU_VISIBLE_ITEMS) first = total - MENU_VISIBLE_ITEMS;
    if (first < 0) first = 0;

    for (uint8_t row = 0; row < MENU_VISIBLE_ITEMS; row++) {
        int index = first + row;
        if (index >= total) break;
        int y = MENU_START_Y + row * MENU_ITEM_HEIGHT;
        bool back = (index == itemCount);

        if (index == selected) {
            display.fillRect(2, y-2, 122, 17, UI_DARK_RED);
            display.drawRect(2, y-2, 122, 17, UI_PINK);
            display.drawText(">", 6, y, 1);
        }
        if (back) display.drawText("BACK", 22, y, 1);
        else {
            String name = String(itemNames[index]);
            if (name.length() > 17) name = name.substring(0, 17);
            display.drawText(name, 22, y, 1);
        }
    }

    if (total > MENU_VISIBLE_ITEMS) {
        int barHeight = 110 / total;
        if (barHeight < 6) barHeight = 6;
        int barY = 30 + (selected * (110 - barHeight)) / (total - 1);
        display.fillRect(124, barY, 3, barHeight, UI_PINK);
    }

    display.drawLine(3, 140, 124, 140, UI_RED);
    display.drawText("SW SELECT", 32, 146, 1);
}

// ---------- Clock & Wait screens ----------
void RotaryMenu::drawClock() {
    static unsigned long lastDraw = 0;
    unsigned long now = millis();
    if (now - lastDraw < 250) return;
    lastDraw = now;

    unsigned long totalSec = now / 1000;
    unsigned int h = totalSec / 3600, m = (totalSec % 3600) / 60, s = totalSec % 60;
    char buf[16];
    sprintf(buf, "%02u:%02u:%02u", h, m, s);

    display.fill(UI_BLACK);
    display.drawLine(5, 5, 122, 5, UI_PINK);
    drawHeart(12, 13, false); drawHeart(115, 13, true);
    display.drawText("CLOCK", 42, 13, 2);
    display.drawLine(5, 36, 122, 36, UI_RED);
    display.drawText(buf, 27, 65, 2);
    display.drawLine(20, 91, 107, 91, UI_PINK);
    display.drawText("UPTIME", 44, 103, 1);
    display.drawText("SW = BACK", 35, 140, 1);
}

void RotaryMenu::drawWait() {
    static unsigned long lastDraw = 0;
    static uint8_t frame = 0;
    unsigned long now = millis();
    if (now - lastDraw < 180) return;
    lastDraw = now;
    frame = (frame + 1) % 12;

    display.fill(UI_BLACK);
    display.drawLine(5, 5, 122, 5, UI_PINK);
    display.drawText("MAI CORE", 38, 14, 2);
    bool pulse = (frame == 0 || frame == 1 || frame == 10 || frame == 11);
    drawHeart(64, 65, pulse);
    const char* dots[4] = {".", "..", "...", "...."};
    uint8_t dotFrame = (frame / 3) % 4;
    display.drawText("PLEASE WAIT", 30, 95, 1);
    display.drawText(dots[dotFrame], 61, 108, 2);
    display.drawText("PROCESSING", 37, 123, 1);
    display.drawText("SW = BACK", 35, 143, 1);
}

#if MAI_ENABLE_AUDIO
// ---------- Audio screen ----------
void RotaryMenu::drawAudioScreen() {
    display.fill(UI_BLACK);
    display.drawLine(5, 3, 122, 3, UI_PINK);
    drawHeart(10, 11, false); drawHeart(117, 11, true);
    display.drawText("AUDIO", 34, 8, 2);
    display.drawLine(5, 27, 122, 27, UI_RED);

    // file name without extension, shortened to fit
    char name[20];
    strncpy(name, audio.currentName(), sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';
    char* dot = strrchr(name, '.');
    if (dot) *dot = '\0';
    display.drawText(name, 8, 40, 1);
    display.drawText("PLAYING", 8, 56, 1);

    display.drawRect(8, 76, 112, 12, UI_PINK);          // progress bar frame
    display.drawText("VOL", 8, 104, 1);
    display.drawRect(34, 102, 62, 10, UI_PINK);          // volume bar frame

    display.drawLine(5, 135, 122, 135, UI_PINK);
    display.drawText("TURN = VOLUME", 20, 140, 1);
    display.drawText("SW = STOP", 35, 150, 1);

    audioShownProgress = -1;
    audioShownVolume   = -1;
    updateAudioScreen();
}

void RotaryMenu::updateAudioScreen() {
    int p = audio.progress();
    int v = audio.volume();

    if (p != audioShownProgress) {
        audioShownProgress = p;
        display.fillRect(9, 77, 110, 10, UI_BLACK);
        display.fillRect(9, 77, (110 * p) / 100, 10, UI_PINK);
    }

    if (v != audioShownVolume) {
        audioShownVolume = v;
        display.fillRect(35, 103, 60, 8, UI_BLACK);
        display.fillRect(35, 103, (60 * v) / 100, 8, UI_RED);
        display.fillRect(98, 102, 28, 10, UI_BLACK);
        char buf[8];
        snprintf(buf, sizeof(buf), "%d", v);
        display.drawText(buf, 100, 104, 1);
    }
}

#endif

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
        display.fillCircle(x-5, y-3, 6, UI_PINK);
        display.fillCircle(x+5, y-3, 6, UI_PINK);
        display.fillTriangle(x-11, y, x+11, y, x, y+13, UI_PINK);
        display.fillCircle(x, y+2, 2, UI_RED);
    } else {
        display.fillCircle(x-3, y-2, 3, UI_RED);
        display.fillCircle(x+3, y-2, 3, UI_RED);
        display.fillTriangle(x-6, y, x+6, y, x, y+8, UI_RED);
    }
}

void RotaryMenu::drawTextSafe(const char* text, int x, int y, int size) {
    if (text) display.drawText(String(text), x, y, size);
}
