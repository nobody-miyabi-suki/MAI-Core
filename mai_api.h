#ifndef MAI_API_H
#define MAI_API_H

#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include "config.h"

class MaiAPI
{
private:
    AsyncWebServer server;

    String getContentType(const String& path);
    void handleStaticFile(AsyncWebServerRequest* request);
    void appendFilesRecursive(String& json, bool& first, const char* folder,
                              uint32_t offset, uint16_t limit,
                              uint32_t& seen, uint16_t& added, uint8_t depth);

public:
    MaiAPI();
    void begin();
    void handle(); // runs queued hardware/SD commands in loop() context
};

extern MaiAPI api;

#endif
