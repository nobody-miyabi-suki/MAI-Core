#ifndef SYSTEM_H
#define SYSTEM_H

#include <Arduino.h>

class SystemInfo
{

private:

    unsigned long startTime;

public:

    void begin();

    uint32_t cpuFreq();
    uint32_t freeRAM();
    uint32_t flashSize();
    uint32_t uptime();
    uint32_t heapTotal();
    uint32_t heapMinFree();
    const char* chipModel();

    // ---- NTP clock + weather (MAI_NTP_ENABLE) ----
    void ntpBegin();                        // call once Wi-Fi is up (configTime)
    void ntpUpdate();                       // call from loop(): refresh time + weather
    bool  ntpReady();                       // true if we have a valid time
    String getDateTime();                   // "Wed 14:30  2026-12-02"
    String getTimeString();                 // "14:30"
    String getDateString();                 // "2026-12-02"
    int    getTemperature();                // Celsius * 10 (e.g. 235 = 23.5C)
    String getWeatherDesc();                // short description

private:

    struct tm timeInfo;
    bool   haveTime;
    int    temperature;      // Celsius * 10
    String weatherDesc;
    unsigned long lastWeatherFetch;
};

extern SystemInfo systemInfo;

#endif
