#include "system.h"

#include <time.h>
#include <WiFi.h>
#include <HTTPClient.h>

#include "config.h"

SystemInfo systemInfo;

void SystemInfo::begin()
{
    startTime = millis();
    haveTime = false;
    temperature = -1000;
    lastWeatherFetch = 0;
}

uint32_t SystemInfo::cpuFreq()
{
    return ESP.getCpuFreqMHz();
}

uint32_t SystemInfo::freeRAM()
{
    return ESP.getFreeHeap();
}

uint32_t SystemInfo::flashSize()
{
    return ESP.getFlashChipSize() / 1024;
}

uint32_t SystemInfo::uptime()
{
    return (millis() - startTime) / 1000;
}

uint32_t SystemInfo::heapTotal()
{
    return ESP.getHeapSize();
}

uint32_t SystemInfo::heapMinFree()
{
    return ESP.getMinFreeHeap();
}

const char* SystemInfo::chipModel()
{
    return ESP.getChipModel();
}

// =====================================================
// NTP CLOCK + WEATHER
// =====================================================

void SystemInfo::ntpBegin()
{
#if MAI_NTP_ENABLE
    configTime(0, 0, "pool.ntp.org", "time.nist.gov");
    setenv("TZ", MAI_TIMEZONE, 1);
    tzset();
    Serial.println("NTP: started");
#endif
}

void SystemInfo::ntpUpdate()
{
#if MAI_NTP_ENABLE
    if (WiFi.status() != WL_CONNECTED) return;

    if (!getLocalTime(&timeInfo)) return;
    haveTime = true;

    // Fetch weather once every 10 minutes (Open-Meteo, free, no API key)
    unsigned long now = millis();
    if (MAI_WEATHER_LAT != 0 && (now - lastWeatherFetch > 600000UL || lastWeatherFetch == 0)) {
        lastWeatherFetch = now;

        char url[160];
        snprintf(url, sizeof(url),
            "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
            "&current=temperature_2m,weather_code&timezone=auto",
            MAI_WEATHER_LAT, MAI_WEATHER_LON);

        HTTPClient http;
        http.setTimeout(5000);
        if (http.begin(url)) {
            int code = http.GET();
            if (code == 200) {
                String payload = http.getString();
                int tIdx = payload.indexOf("\"temperature_2m\":");
                if (tIdx >= 0) {
                    String tStr = payload.substring(tIdx + 17);
                    tStr = tStr.substring(0, tStr.indexOf(","));
                    temperature = (int)(tStr.toFloat() * 10.0f);
                }
                int wIdx = payload.indexOf("\"weather_code\":");
                if (wIdx >= 0) {
                    String wStr = payload.substring(wIdx + 15);
                    wStr = wStr.substring(0, wStr.indexOf(","));
                    int code = wStr.toInt();
                    switch (code) {
                        case 0:  weatherDesc = "Clear"; break;
                        case 1:  weatherDesc = "Mainly clear"; break;
                        case 2:  weatherDesc = "Partly cloudy"; break;
                        case 3:  weatherDesc = "Overcast"; break;
                        case 45: weatherDesc = "Fog"; break;
                        case 48: weatherDesc = "Depositing rime fog"; break;
                        case 51: weatherDesc = "Light drizzle"; break;
                        case 53: weatherDesc = "Moderate drizzle"; break;
                        case 55: weatherDesc = "Dense drizzle"; break;
                        case 61: weatherDesc = "Slight rain"; break;
                        case 63: weatherDesc = "Moderate rain"; break;
                        case 65: weatherDesc = "Heavy rain"; break;
                        case 71: weatherDesc = "Slight snow"; break;
                        case 73: weatherDesc = "Moderate snow"; break;
                        case 75: weatherDesc = "Heavy snow"; break;
                        case 95: weatherDesc = "Thunderstorm"; break;
                        default: weatherDesc = "Unknown"; break;
                    }
                }
            }
            http.end();
        }
    }
#endif
}

bool SystemInfo::ntpReady()
{
    return haveTime;
}

String SystemInfo::getDateTime()
{
    if (!haveTime) return "no time";
    char buf[40];
    const char* days[] = {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
    snprintf(buf, sizeof(buf), "%s %02d:%02d  %04d-%02d-%02d",
        days[timeInfo.tm_wday],
        timeInfo.tm_hour, timeInfo.tm_min,
        timeInfo.tm_year + 1900, timeInfo.tm_mon + 1, timeInfo.tm_mday);
    return String(buf);
}

String SystemInfo::getTimeString()
{
    if (!haveTime) return "--:--";
    char buf[9];
    snprintf(buf, sizeof(buf), "%02d:%02d", timeInfo.tm_hour, timeInfo.tm_min);
    return String(buf);
}

String SystemInfo::getDateString()
{
    if (!haveTime) return "----";
    char buf[16];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d",
        timeInfo.tm_year + 1900, timeInfo.tm_mon + 1, timeInfo.tm_mday);
    return String(buf);
}

int SystemInfo::getTemperature()
{
    return temperature;
}

String SystemInfo::getWeatherDesc()
{
    return weatherDesc;
}
