#include <esp_ota_ops.h>
#include <Arduino.h>
#include <SD.h>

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

    const esp_partition_t* r = esp_ota_get_running_partition();
    const esp_partition_t* n = esp_ota_get_next_update_partition(NULL);
    Serial.printf("RUN: %s  NEXT_OTA: %s\n", r ? r->label : "null", n ? n->label : "NULL");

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

    if (SD.exists(BOOT_IMAGE)) {
        media.showImage(BOOT_IMAGE);
        Serial.println("Boot image displayed");
    } else {
        Serial.println("No boot image (" BOOT_IMAGE ")");
    }


#if MAI_ENABLE_AUDIO
    // =========================
    // AUDIO
    // =========================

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


    // ========================
    // WEB API
    // ========================
    api.begin();


    Serial.println();
    Serial.println("====================");
    Serial.println("SYSTEM READY");
    Serial.println("====================");
}


void loop()
{
    // Media فقط یک بار اینجا آپدیت می‌شود
    media.update();

#if MAI_ENABLE_AUDIO
    // Audio: keeps the DAC ring buffer filled from the SD card
    audio.update();
#endif

    // Wi-Fi reconnect + mDNS
    network.update();

    // NTP clock + weather refresh
    systemInfo.ntpUpdate();

    // Rotary فقط منو را کنترل می‌کند
    rotaryMenu.update();

    delay(2);
}
