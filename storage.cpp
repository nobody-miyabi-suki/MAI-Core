#include "storage.h"

// =====================================================
// GLOBAL OBJECT
// =====================================================

Storage storage;

Storage::Storage() : _sdReady(false), _sdMutex(nullptr) {}

bool Storage::lock(uint32_t timeoutMs)
{
    if (_sdMutex == nullptr) return false;
    return xSemaphoreTake(_sdMutex, pdMS_TO_TICKS(timeoutMs)) == pdTRUE;
}

void Storage::unlock()
{
    if (_sdMutex != nullptr) xSemaphoreGive(_sdMutex);
}

bool Storage::begin()
{
    Serial.println();
    Serial.println("====================");
    Serial.println("STORAGE INIT");
    Serial.println("====================");


    _sdReady = false;
    if (_sdMutex == nullptr) _sdMutex = xSemaphoreCreateMutex();
    if (_sdMutex == nullptr) {
        Serial.println("SD mutex allocation failed");
        return false;
    }

    // =================================================
    // SPI
    // =================================================

    Serial.println(
        "Initializing shared SPI..."
    );


    SPI.begin(
        SD_SCK,
        SD_MISO,
        SD_MOSI,
        SD_CS
    );


    delay(50);


    // =================================================
    // SD
    // =================================================

    Serial.println(
        "Initializing SD..."
    );


    if (
        !SD.begin(
            SD_CS,
            SPI,
            4000000
        )
    )
    {
        Serial.println(
            "SD FAILED!"
        );

        _sdReady = false;

        return false;
    }


    // =================================================
    // READY
    // =================================================

    _sdReady = true;

    // Ensure the standard media folders exist so the menu and uploader have
    // predictable destinations on a freshly formatted card.
    if (!SD.exists(MEDIA_FOLDER)) SD.mkdir(MEDIA_FOLDER);
    if (!SD.exists(IMAGE_FOLDER)) SD.mkdir(IMAGE_FOLDER);
    if (!SD.exists(GIF_FOLDER)) SD.mkdir(GIF_FOLDER);
    if (!SD.exists(AUDIO_FOLDER)) SD.mkdir(AUDIO_FOLDER);

    Serial.println(
        "SD OK!"
    );


    // =================================================
    // CARD TYPE
    // =================================================

    uint8_t type =
        SD.cardType();


    Serial.print(
        "Card Type: "
    );


    if (type == CARD_NONE)
    {
        Serial.println(
            "NONE"
        );
    }
    else if (type == CARD_MMC)
    {
        Serial.println(
            "MMC"
        );
    }
    else if (type == CARD_SD)
    {
        Serial.println(
            "SDSC"
        );
    }
    else if (type == CARD_SDHC)
    {
        Serial.println(
            "SDHC"
        );
    }
    else
    {
        Serial.println(
            "UNKNOWN"
        );
    }


    // =================================================
    // CARD SIZE
    // =================================================

    uint64_t cardSize =
        SD.cardSize();


    Serial.print(
        "Card Size: "
    );


    Serial.print(
        cardSize /
        (1024ULL * 1024ULL)
    );


    Serial.println(
        " MB"
    );


    // =================================================
    // TOTAL
    // =================================================

    uint64_t total =
        SD.totalBytes();


    Serial.print(
        "Total: "
    );


    Serial.print(
        total
    );


    Serial.println(
        " bytes"
    );


    // =================================================
    // USED
    // =================================================

    uint64_t used =
        SD.usedBytes();


    Serial.print(
        "Used: "
    );


    Serial.print(
        used
    );


    Serial.println(
        " bytes"
    );


    // =================================================
    // FREE
    // =================================================

    Serial.print(
        "Free: "
    );


    Serial.print(
        total - used
    );


    Serial.println(
        " bytes"
    );


    // =================================================
    // READY
    // =================================================

    Serial.println();
    Serial.println("====================");
    Serial.println("STORAGE READY");
    Serial.println("====================");


    return true;
}


// =====================================================
// SD READY
// =====================================================

bool Storage::sdReady()
{
    return _sdReady;
}


// =====================================================
// EXISTS
// =====================================================

bool Storage::exists(
    const char* path
)
{
    if (!_sdReady)
        return false;


    if (path == nullptr)
        return false;


    if (!lock()) return false;
    bool result = SD.exists(path);
    unlock();
    return result;
}


// =====================================================
// FILE SIZE
// =====================================================

size_t Storage::fileSize(
    const char* path
)
{
    if (!_sdReady)
        return 0;


    if (path == nullptr)
        return 0;


    if (!lock()) return 0;
    File file = SD.open(path, FILE_READ);


    if (!file) {
        unlock();
        return 0;
    }


    size_t size =
        file.size();


    file.close();
    unlock();
    return size;
}


// =====================================================
// REMOVE
// =====================================================

bool Storage::remove(
    const char* path
)
{
    if (!_sdReady)
        return false;


    if (path == nullptr)
        return false;


    if (!lock()) return false;
    if (!SD.exists(path)) {
        unlock();
        return false;
    }
    bool result = SD.remove(path);
    unlock();
    return result;
}


// =====================================================
// LIST FILES
// =====================================================

void Storage::listFiles(
    const char* folder
)
{
    if (!_sdReady)
    {
        Serial.println(
            "SD NOT READY"
        );

        return;
    }


    Serial.println();
    Serial.println(
        "SD FILE LIST"
    );
    Serial.println(
        "------------"
    );


    if (!lock()) {
        Serial.println("SD BUSY");
        return;
    }
    listRecursive(folder, 0);
    unlock();


    Serial.println(
        "------------"
    );
}


// =====================================================
// RECURSIVE LIST
// =====================================================

void Storage::listRecursive(
    const char* folder,
    uint8_t depth
)
{
    if (folder == nullptr || depth > 5) return;

    File root =
        SD.open(
            folder
        );


    if (!root)
    {
        Serial.print(
            "OPEN FAILED: "
        );

        Serial.println(
            folder
        );

        return;
    }


    if (!root.isDirectory())
    {
        root.close();

        return;
    }


    File file =
        root.openNextFile();


    while (file)
    {
        // =================================================
        // INDENT
        // =================================================

        for (
            uint8_t i = 0;
            i < depth;
            i++
        )
        {
            Serial.print(
                "  "
            );
        }


        // =================================================
        // DIRECTORY
        // =================================================

        if (
            file.isDirectory()
        )
        {
            Serial.print(
                "[DIR]  "
            );


            Serial.println(
                file.name()
            );


            String subPath = file.name();
            if (!subPath.startsWith("/")) {
                subPath = String(folder);
                if (!subPath.endsWith("/")) subPath += '/';
                subPath += file.name();
            }

            file.close();


            listRecursive(
                subPath.c_str(),
                depth + 1
            );
        }


        // =================================================
        // FILE
        // =================================================

        else
        {
            Serial.print(
                "[FILE] "
            );


            Serial.print(
                file.name()
            );


            Serial.print(
                "  "
            );


            Serial.print(
                file.size()
            );


            Serial.println(
                " bytes"
            );


            file.close();
        }


        // =================================================
        // NEXT
        // =================================================

        file =
            root.openNextFile();
    }


    root.close();
}
