#ifndef ROTARY_MENU_H
#define ROTARY_MENU_H

#include <Arduino.h>
#include "config.h"

class RotaryMenu
{
public:
    struct SlideInfo
    {
        bool     active;
        bool     gifs;
        uint16_t intervalSec;
        bool     shuffle;
        uint16_t index;
        uint16_t total;
    };

    RotaryMenu();
    void begin();
    void update();

    // ---- remote control: safe to call from other tasks (the web server) ----
    void requestPlay(const char* path);                       // show image / play GIF
    void requestStop();                                       // stop and go to the main menu
    void requestSlideshow(bool gifs, uint16_t intervalSec, bool shuffle);
    void requestRestart();

    // ---- read-only status for the web API ----
    const char* screenName();
    SlideInfo   slideshowInfo();

private:
    enum MenuState {
        MAIN_MENU,
        IMAGE_MENU,
        GIF_MENU,
        SLIDESHOW_SCREEN,
        INFO_SCREEN,
        CLOCK_SCREEN,
        WAIT_SCREEN,
        MEDIA_SCREEN,
        AUDIO_MENU,
        AUDIO_SCREEN
    };

    MenuState state;
    MenuState previousMenuState;   // where to go back from the media screen
    int       previousSelected;    // selected file there

    static const uint8_t NAME_LEN = 48;

    char     itemNames[MAX_MENU_ITEMS][NAME_LEN];
    uint16_t itemCount;
    bool     listTruncated;
    int      selected;

    // slideshow
    bool          slideGifs;
    bool          slideShuffle;
    unsigned long slideIntervalMs;
    unsigned long slideLastChange;
    int           slideIndex;

    bool          mediaPlaying;

    bool          lastSW;
    unsigned long lastButtonTime;
    unsigned long lastRotateTime;

    void processRequests();
    bool buttonPressed();
    int  rotationStep();
    void handleRotation();
    void handleButton();

    // lists
    void        scanFolder(const char* folder, const char* ext);
    void        sortItems();
    void        openList(MenuState which);
    const char* folderFor(MenuState which);
    void        buildPath(const char* folder, int index, char* out, size_t n);
    void        showSelected();

    // slideshow
    void startSlideshow(bool gifs, uint16_t intervalSec, bool shuffle);
    bool slideShow(int index);
    void slideAdvance(int step);

    // navigation helpers
    void backToMain(uint8_t action);

    // drawing
    void drawMainMenu();
    void drawFileMenu();
    void drawLoading(const char* text);
    void drawInfo(bool full);
    void drawClock();
    void drawWait();
    void drawHeart(int x, int y, bool big);

    void drawAudioScreen();
    void updateAudioScreen();
};

extern RotaryMenu rotaryMenu;
#endif
