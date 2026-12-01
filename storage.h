#ifndef STORAGE_H
#define STORAGE_H

#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include <SPI.h>

#include "config.h"

// SD pins are defined in config.h


class Storage
{
public:

    // -----------------------------
    // Initialization
    // -----------------------------

    bool begin();

    // -----------------------------
    // Status
    // -----------------------------

    bool sdReady();

    // -----------------------------
    // File operations
    // -----------------------------

    bool exists(
        const char* path
    );

    size_t fileSize(
        const char* path
    );

    bool remove(
        const char* path
    );

    // -----------------------------
    // File listing
    // -----------------------------

    void listFiles(
        const char* folder
    );

    // -----------------------------
    // Free space (cached: computing it can take a while on big cards)
    // -----------------------------

    bool getSpace(
        uint64_t& total,
        uint64_t& used,
        bool force = false
    );

    void invalidateSpace();

    // SD clock that is actually in use (Hz)
    uint32_t clockHz();

private:

    // -----------------------------
    // SD status
    // -----------------------------

    bool _sdReady;

    uint32_t _clockHz = 0;

    uint64_t _spaceTotal = 0;
    uint64_t _spaceUsed = 0;
    unsigned long _spaceStamp = 0;

    // -----------------------------
    // Recursive listing
    // -----------------------------

    void listRecursive(
        const char* folder,
        uint8_t depth
    );
};


extern Storage storage;

#endif
