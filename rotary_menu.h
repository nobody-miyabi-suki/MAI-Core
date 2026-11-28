#ifndef ROTARY_MENU_H
#define ROTARY_MENU_H

#include <Arduino.h>
#include "config.h"

class RotaryMenu
{
public:
    RotaryMenu();
    void begin();
    void update();
    void externalMediaStarted();
    void externalMediaStopped();

private:
    enum MenuState {
        MAIN_MENU,
        IMAGE_MENU,
        GIF_MENU,
#if MAI_ENABLE_AUDIO
        AUDIO_MENU,
        AUDIO_SCREEN,
#endif
        CLOCK_SCREEN,
        WAIT_SCREEN,
        MEDIA_SCREEN
    };

    MenuState state;
    MenuState previousMenuState;
    int previousSelected;

    static const uint16_t MAX_ITEMS = MEDIA_MENU_MAX_ITEMS;
    static const uint8_t NAME_LEN = MEDIA_MENU_NAME_LEN;
    static const uint16_t PATH_LEN = MEDIA_MENU_PATH_LEN;

    char itemNames[MAX_ITEMS][NAME_LEN];
    char itemPaths[MAX_ITEMS][PATH_LEN];
    bool itemIsGIF[MAX_ITEMS];
    uint16_t itemCount;
    int selected;

    bool mediaPlaying;
    int lastCLK;
    bool lastSW;
    unsigned long lastButtonTime;
    unsigned long lastRotateTime;

    bool buttonPressed();
    void handleRotation();
    void handleButton();
    void scanDirectory(const char* folder, bool isGIF);
    void scanDirectoryRecursive(const char* folder, bool isGIF, uint8_t depth);
#if MAI_ENABLE_AUDIO
    void scanAudio(const char* folder);
    void openAudio();
    void drawAudioScreen();
    void updateAudioScreen();
#endif
    int rotationStep();
    void drawMainMenu();
    void drawFileMenu();
    void openImages();
    void openGIFs();
    void showSelected();
    void drawClock();
    void drawWait();
    void drawHeart(int x, int y, bool big);
    void drawTextSafe(const char* text, int x, int y, int size);
};

extern RotaryMenu rotaryMenu;

#endif
