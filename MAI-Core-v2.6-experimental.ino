#include <Arduino.h>

#include "config.h"
#include "display.h"
#include "media.h"
#if MAI_ENABLE_AUDIO
#include "audio.h"
#endif
#include "storage.h"
#include "mai_network.h"
#include "system.h"
#include "mai_api.h"
#include "rotary_menu.h"


void setup()
{
    Serial.begin(115200);
    delay(500);

    Serial.println();
    Serial.println("====================");
    Serial.println(MAI_NAME);
    Serial.println(MAI_VERSION);
    Serial.println("====================");


    // =========================
    // STORAGE
    // =========================

    storage.begin();


    // =========================
    // DISPLAY
    // =========================

    display.begin();


    // =========================
    // MEDIA
    // =========================

    media.begin();

    if (media.showImage("/media/images/miyabi.bin")) {
        Serial.println("Initial image displayed");
    } else {
        Serial.println("Initial image unavailable; continuing to menu");
    }


#if MAI_ENABLE_AUDIO
    // Audio stays available in source but is disabled for the speaker-less v2.6 build.
    audio.begin();
#endif


    // =========================
    // NETWORK
    // =========================

    network.begin();

    Serial.println();
    Serial.println("====================");
    Serial.println("NETWORK TEST");
    Serial.println("====================");

    Serial.print("SSID: ");
    Serial.println(network.getSSID());

    Serial.print("IP: ");
    Serial.println(network.getIP());

    Serial.print("RSSI: ");
    Serial.print(network.getRSSI());
    Serial.println(" dBm");


    // =========================
    // SYSTEM
    // =========================

    systemInfo.begin();

    Serial.println();
    Serial.println("====================");
    Serial.println("SYSTEM TEST");
    Serial.println("====================");

    Serial.print("CPU Frequency: ");
    Serial.print(systemInfo.cpuFreq());
    Serial.println(" MHz");

    Serial.print("Free RAM: ");
    Serial.print(systemInfo.freeRAM());
    Serial.println(" bytes");

    Serial.print("Flash: ");
    Serial.print(systemInfo.flashSize());
    Serial.println(" KB");

    Serial.print("Uptime: ");
    Serial.print(systemInfo.uptime());
    Serial.println(" sec");


    // =========================
    // ROTARY MENU
    // =========================

    rotaryMenu.begin();


    // =========================
    // WEB API
    // =========================

    api.begin();


    Serial.println();
    Serial.println("====================");
    Serial.println("SYSTEM READY");
    Serial.println("====================");
}


void loop()
{
    // Update the media engine exactly once per loop.
    media.update();

#if MAI_ENABLE_AUDIO
    audio.update();
#endif

    // The rotary handler updates the menu; media decoding stays above.
    rotaryMenu.update();
    api.handle();

    delay(2);
}
