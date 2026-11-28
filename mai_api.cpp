#include "mai_api.h"
#include "mai_api_secrets.h"

#include <Arduino.h>
#include <SD.h>
#include <WiFi.h>
#include <string.h>
#include <stdio.h>

#include "audio.h"
#include "config.h"
#include "display.h"
#include "mai_network.h"
#include "media.h"
#include "rotary_menu.h"
#include "storage.h"
#include "system.h"

MaiAPI api;

namespace {
enum PendingAction : uint8_t {
    ACTION_NONE = 0,
    ACTION_PLAY_MEDIA,
    ACTION_STOP_MEDIA,
    ACTION_DELETE_FILE,
    ACTION_TOGGLE_LED,
    ACTION_RESTART
};

static portMUX_TYPE actionMux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint8_t pendingAction = ACTION_NONE;
static char pendingPath[MEDIA_MENU_PATH_LEN] = {0};
static bool ledState = false;
static SemaphoreHandle_t uploadStateMutex = nullptr;
static File activeUploadFile;
static AsyncWebServerRequest* activeUploadRequest = nullptr;
static bool uploadActive = false;
static String uploadTempPath;
static String uploadFinalPath;
static uint32_t uploadBytes = 0;
static uint32_t uploadLastActivity = 0;

static bool requireAuthentication(AsyncWebServerRequest* request)
{
    if (request != nullptr && request->authenticate(MAI_API_USERNAME, MAI_API_PASSWORD)) {
        return true;
    }
    if (request != nullptr) request->requestAuthentication(AsyncAuthType::AUTH_BASIC, "MAI Core");
    return false;
}

static void clearUploadState(bool removeTemporaryFile)
{
    if (activeUploadFile) {
        // The upload owns an SD handle, so always close it under the shared
        // SD/TFT SPI mutex. Other users release this lock after each transfer.
        while (!storage.lock(5000)) delay(1);
        activeUploadFile.close();
        storage.unlock();
    }

    if (removeTemporaryFile && uploadTempPath.length() && storage.sdReady()) {
        storage.remove(uploadTempPath.c_str());
    }

    activeUploadFile = File();
    activeUploadRequest = nullptr;
    uploadActive = false;
    uploadTempPath = String();
    uploadFinalPath = String();
    uploadBytes = 0;
    uploadLastActivity = 0;
}

static String uint64ToString(uint64_t value)
{
    char buffer[21];
    snprintf(buffer, sizeof(buffer), "%llu", (unsigned long long)value);
    return String(buffer);
}

static String jsonQuote(const String& input)
{
    String output;
    output.reserve(input.length() + 8);
    output += '"';
    for (size_t i = 0; i < input.length(); ++i) {
        const char c = input[i];
        switch (c) {
            case '"': output += "\\\""; break;
            case '\\': output += "\\\\"; break;
            case '\b': output += "\\b"; break;
            case '\f': output += "\\f"; break;
            case '\n': output += "\\n"; break;
            case '\r': output += "\\r"; break;
            case '\t': output += "\\t"; break;
            default:
                if ((uint8_t)c < 0x20) output += ' ';
                else output += c;
                break;
        }
    }
    output += '"';
    return output;
}

static bool isAllowedMediaPath(const String& path)
{
    if (path.length() < 2 || path.length() >= MEDIA_MENU_PATH_LEN) return false;
    if (!path.startsWith(MEDIA_FOLDER "/")) return false;
    if (path.indexOf("..") >= 0 || path.indexOf('\\') >= 0 || path.indexOf(":") >= 0) return false;
    return path.startsWith(IMAGE_FOLDER "/") ||
           path.startsWith(GIF_FOLDER "/") ||
           path.startsWith(AUDIO_FOLDER "/");
}

static bool queueAction(PendingAction action, const String& path = String())
{
    if (path.length() >= sizeof(pendingPath)) return false;
    bool queued = false;
    portENTER_CRITICAL(&actionMux);
    if (pendingAction == ACTION_NONE) {
        if (path.length()) {
            strncpy(pendingPath, path.c_str(), sizeof(pendingPath) - 1);
            pendingPath[sizeof(pendingPath) - 1] = '\0';
        } else {
            pendingPath[0] = '\0';
        }
        pendingAction = action;
        queued = true;
    }
    portEXIT_CRITICAL(&actionMux);
    return queued;
}

static bool fileTypeAllowed(const String& folder, const String& filename)
{
    String lower = filename;
    lower.toLowerCase();
    if (folder == IMAGE_FOLDER) return lower.endsWith(".bin");
    if (folder == GIF_FOLDER) return lower.endsWith(".gif") || lower.endsWith(".bin");
    if (folder == AUDIO_FOLDER) return lower.endsWith(".wav");
    return false;
}

static String classifyFile(const String& path, const String& filename)
{
    String lower = filename;
    lower.toLowerCase();
    if (path.startsWith(GIF_FOLDER "/") && (lower.endsWith(".gif") || lower.endsWith(".bin"))) return "gif";
    if (path.startsWith(IMAGE_FOLDER "/") && lower.endsWith(".bin")) return "image";
    if (path.startsWith(AUDIO_FOLDER "/") && lower.endsWith(".wav")) return "audio";
    if (lower.endsWith(".html")) return "html";
    if (lower.endsWith(".css")) return "css";
    if (lower.endsWith(".js")) return "javascript";
    if (lower.endsWith(".json")) return "json";
    return "other";
}
}

MaiAPI::MaiAPI() : server(80) {}

String MaiAPI::getContentType(const String& path)
{
    String lower = path;
    lower.toLowerCase();
    if (lower.endsWith(".html")) return "text/html; charset=utf-8";
    if (lower.endsWith(".css")) return "text/css";
    if (lower.endsWith(".js")) return "application/javascript";
    if (lower.endsWith(".json")) return "application/json";
    if (lower.endsWith(".png")) return "image/png";
    if (lower.endsWith(".jpg") || lower.endsWith(".jpeg")) return "image/jpeg";
    if (lower.endsWith(".gif")) return "image/gif";
    if (lower.endsWith(".svg")) return "image/svg+xml";
    if (lower.endsWith(".ico")) return "image/x-icon";
    if (lower.endsWith(".txt")) return "text/plain";
    if (lower.endsWith(".bin")) return "application/octet-stream";
    return "application/octet-stream";
}

void MaiAPI::handleStaticFile(AsyncWebServerRequest* request)
{
    if (!requireAuthentication(request)) return;
    if (request->method() != HTTP_GET) {
        request->send(404, "text/plain", "Not Found");
        return;
    }

    String path = request->url();
    if (path == "/") path = "/index.html";
    // Only serve the three dashboard assets from the SD root. Never expose
    // arbitrary media files or other SD-card content through the static route.
    if (path != "/index.html" && path != "/script.js" && path != "/style.css") {
        request->send(404, "text/plain", "Not Found");
        return;
    }
    if (!storage.sdReady() || !storage.lock(2000)) {
        request->send(503, "text/plain", "SD unavailable or busy");
        return;
    }

    File file = SD.open(path, FILE_READ);
    if (!file || file.isDirectory()) {
        if (file) file.close();
        storage.unlock();
        request->send(404, "text/plain", "File Not Found");
        return;
    }

    const size_t fileSize = file.size();
    if (fileSize > 32768U) {
        file.close();
        storage.unlock();
        request->send(413, "text/plain", "Static dashboard files are limited to 32 KiB");
        return;
    }

    String body;
    body.reserve(fileSize);
    uint8_t chunk[512];
    size_t remaining = fileSize;
    bool readOk = true;
    while (remaining > 0) {
        const size_t requested = (remaining > sizeof(chunk)) ? sizeof(chunk) : remaining;
        const size_t count = file.read(chunk, requested);
        if (count == 0) {
            readOk = false;
            break;
        }
        body.concat((const char*)chunk, count);
        remaining -= count;
    }
    file.close();
    storage.unlock();

    if (!readOk) {
        request->send(500, "text/plain", "Could not read dashboard file");
        return;
    }
    AsyncWebServerResponse* response = request->beginResponse(200, getContentType(path), body);
    response->addHeader("Cache-Control", "no-cache");
    request->send(response);
}

void MaiAPI::appendFilesRecursive(String& json, bool& first, const char* folder,
                                  uint32_t offset, uint16_t limit,
                                  uint32_t& seen, uint16_t& added, uint8_t depth)
{
    if (depth > 5 || added >= limit) return;
    File root = SD.open(folder);
    if (!root || !root.isDirectory()) {
        if (root) root.close();
        return;
    }

    File file = root.openNextFile();
    while (file && added < limit) {
        String entryName = file.name();
        if (entryName.length() == 0) {
            file.close();
            file = root.openNextFile();
            continue;
        }

        String normalizedPath = entryName;
        if (!normalizedPath.startsWith("/")) {
            normalizedPath = String(folder);
            if (!normalizedPath.endsWith("/")) normalizedPath += '/';
            normalizedPath += entryName;
        }
        const String baseName = normalizedPath.substring(normalizedPath.lastIndexOf('/') + 1);
        if (baseName.startsWith(".") || baseName.endsWith(".bak") || baseName.endsWith(".part")) {
            file.close();
            file = root.openNextFile();
            continue;
        }

        if (file.isDirectory()) {
            String subPath = normalizedPath;
            file.close();
            appendFilesRecursive(json, first, subPath.c_str(), offset, limit, seen, added, depth + 1);
        } else {
            String fullPath = normalizedPath;
            String cleanName = baseName;
            if (fullPath.length() >= MEDIA_MENU_PATH_LEN) {
                file.close();
                file = root.openNextFile();
                continue;
            }
            const uint32_t size = file.size();
            file.close();

            if (seen++ >= offset && added < limit) {
                if (!first) json += ',';
                first = false;
                json += "{\"name\":" + jsonQuote(cleanName);
                json += ",\"path\":" + jsonQuote(fullPath);
                json += ",\"type\":" + jsonQuote(classifyFile(fullPath, cleanName));
                json += ",\"size\":" + String(size) + "}";
                ++added;
            }
        }
        file = root.openNextFile();
    }
    root.close();
}

void MaiAPI::begin()
{
    Serial.println("WEB API INIT");
    if (uploadStateMutex == nullptr) uploadStateMutex = xSemaphoreCreateMutex();

    pinMode(STATUS_LED_PIN, OUTPUT);
    ledState = false;
#if STATUS_LED_ACTIVE_HIGH
    digitalWrite(STATUS_LED_PIN, LOW);
#else
    digitalWrite(STATUS_LED_PIN, HIGH);
#endif

    // Media operations are queued and executed by handle() in loop() context.
    // This prevents display writes from racing the rotary UI task.
    server.on("/api/media/play", HTTP_POST, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        if (!request->hasParam("file")) {
            request->send(400, "application/json", "{\"error\":\"missing file\"}");
            return;
        }
        String path = request->getParam("file")->value();
        path.trim();
        if (!isAllowedMediaPath(path) ||
            (!path.startsWith(IMAGE_FOLDER "/") && !path.startsWith(GIF_FOLDER "/"))) {
            request->send(400, "application/json", "{\"error\":\"unsupported path\"}");
            return;
        }
        String lower = path;
        lower.toLowerCase();
        if (path.startsWith(GIF_FOLDER "/") && !(lower.endsWith(".gif") || lower.endsWith(".bin"))) {
            request->send(400, "application/json", "{\"error\":\"GIF files must end in .gif or legacy .bin\"}");
            return;
        }
        if (path.startsWith(IMAGE_FOLDER "/") && !lower.endsWith(".bin")) {
            request->send(400, "application/json", "{\"error\":\"images must be MAI RGB565 .bin files\"}");
            return;
        }
        if (!storage.exists(path.c_str())) {
            request->send(404, "application/json", "{\"error\":\"file not found\"}");
            return;
        }
        if (!queueAction(ACTION_PLAY_MEDIA, path)) {
            request->send(503, "application/json", "{\"error\":\"command queue busy\"}");
            return;
        }
        request->send(202, "application/json", "{\"status\":\"play queued\"}");
    });

    server.on("/api/media/stop", HTTP_POST, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        if (!queueAction(ACTION_STOP_MEDIA)) {
            request->send(503, "application/json", "{\"error\":\"command queue busy\"}");
            return;
        }
        request->send(202, "application/json", "{\"status\":\"stop queued\"}");
    });

    server.on("/api/media/status", HTTP_GET, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        bool playing = false;
        bool isGif = false;
        bool isLegacy = false;
        char path[MEDIA_MENU_PATH_LEN] = {0};
        media.getStatus(playing, isGif, isLegacy, path, sizeof(path));
        const char* type = isGif ? "gif" :
                           isLegacy ? "legacy-animation" :
                           (path[0] != '\0' ? "image" : "none");
        String json = "{\"playing\":";
        json += playing ? "true" : "false";
        json += ",\"type\":" + jsonQuote(type);
        json += ",\"file\":" + jsonQuote(String(path));
        json += "}";
        request->send(200, "application/json", json);
    });

#if MAI_ENABLE_AUDIO
    server.on("/api/audio/play", HTTP_GET, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        if (!request->hasParam("file")) {
            request->send(400, "application/json", "{\"error\":\"missing file\"}");
            return;
        }
        String path = request->getParam("file")->value();
        path.trim();
        if (!path.startsWith(AUDIO_FOLDER "/") || path.indexOf("..") >= 0 || !path.endsWith(".wav")) {
            request->send(400, "application/json", "{\"error\":\"unsupported path\"}");
            return;
        }
        if (!storage.exists(path.c_str())) {
            request->send(404, "application/json", "{\"error\":\"file not found\"}");
            return;
        }
        audio.requestPlay(path.c_str());
        request->send(202, "application/json", "{\"status\":\"audio requested\"}");
    });
    server.on("/api/audio/stop", HTTP_GET, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        audio.requestStop();
        request->send(202, "application/json", "{\"status\":\"audio stop requested\"}");
    });
    server.on("/api/audio/volume", HTTP_GET, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        if (!request->hasParam("value")) {
            request->send(400, "application/json", "{\"error\":\"missing value\"}");
            return;
        }
        const int value = constrain(request->getParam("value")->value().toInt(), 0, 100);
        audio.setVolume((uint8_t)value);
        request->send(200, "application/json", "{\"volume\":" + String(value) + "}");
    });
    server.on("/api/audio/status", HTTP_GET, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        String json = "{\"playing\":";
        json += audio.isPlaying() ? "true" : "false";
        json += ",\"file\":" + jsonQuote(audio.currentName());
        json += ",\"volume\":" + String(audio.volume());
        json += ",\"progress\":" + String(audio.progress());
        json += ",\"rate\":" + String(audio.sampleRate());
        json += ",\"underruns\":" + String(audio.underruns()) + "}";
        request->send(200, "application/json", json);
    });
#else
    server.on("/api/audio/play", HTTP_GET, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        request->send(503, "application/json", "{\"error\":\"audio disabled in this experimental build\"}");
    });
    server.on("/api/audio/stop", HTTP_GET, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        request->send(503, "application/json", "{\"error\":\"audio disabled in this experimental build\"}");
    });
    server.on("/api/audio/volume", HTTP_GET, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        request->send(503, "application/json", "{\"error\":\"audio disabled in this experimental build\"}");
    });
    server.on("/api/audio/status", HTTP_GET, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        request->send(503, "application/json", "{\"error\":\"audio disabled in this experimental build\"}");
    });
#endif

    server.on("/api/system", HTTP_GET, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        String json = "{\"name\":" + jsonQuote(MAI_NAME);
        json += ",\"version\":" + jsonQuote(MAI_VERSION);
        json += ",\"cpu\":" + String(systemInfo.cpuFreq());
        json += ",\"ram\":" + String(systemInfo.freeRAM());
        json += ",\"flash\":" + String(systemInfo.flashSize());
        json += ",\"uptime\":" + String(systemInfo.uptime()) + "}";
        request->send(200, "application/json", json);
    });

    server.on("/api/network", HTTP_GET, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        String json = "{\"ssid\":" + jsonQuote(network.getSSID());
        json += ",\"ip\":" + jsonQuote(network.getIP());
        json += ",\"rssi\":" + String(network.getRSSI()) + "}";
        request->send(200, "application/json", json);
    });

    server.on("/api/storage", HTTP_GET, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        if (!storage.sdReady()) {
            request->send(503, "application/json", "{\"ready\":false,\"error\":\"SD unavailable\"}");
            return;
        }
        if (!storage.lock(1000)) {
            request->send(503, "application/json", "{\"ready\":true,\"error\":\"SD busy\"}");
            return;
        }
        const uint64_t total = SD.totalBytes();
        const uint64_t used = SD.usedBytes();
        storage.unlock();
        const uint64_t freeBytes = (used <= total) ? total - used : 0;
        String json = "{\"ready\":true";
        json += ",\"total\":" + uint64ToString(total);
        json += ",\"used\":" + uint64ToString(used);
        json += ",\"free\":" + uint64ToString(freeBytes) + "}";
        request->send(200, "application/json", json);
    });

    server.on("/api/files", HTTP_GET, [this](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        if (!storage.sdReady()) {
            request->send(503, "application/json", "{\"error\":\"SD unavailable\"}");
            return;
        }
        long offsetValue = request->hasParam("offset") ? request->getParam("offset")->value().toInt() : 0;
        long limitValue = request->hasParam("limit") ? request->getParam("limit")->value().toInt() : 40;
        if (offsetValue < 0) offsetValue = 0;
        if (offsetValue > 100000) offsetValue = 100000;
        if (limitValue < 1) limitValue = 1;
        if (limitValue > 50) limitValue = 50;
        const uint32_t offset = (uint32_t)offsetValue;
        const uint16_t limit = (uint16_t)limitValue;
        if (!storage.lock(2000)) {
            request->send(503, "application/json", "{\"error\":\"SD busy\"}");
            return;
        }
        String json;
        json.reserve((size_t)limit * 180U + 2U);
        json = "[";
        bool first = true;
        uint32_t seen = 0;
        uint16_t added = 0;
        appendFilesRecursive(json, first, MEDIA_FOLDER, offset, limit, seen, added, 0);
        json += "]";
        storage.unlock();
        AsyncWebServerResponse* response = request->beginResponse(200, "application/json", json);
        response->addHeader("X-Page-Count", String(added));
        request->send(response);
    });

    server.on("/api/delete", HTTP_POST, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        if (!request->hasParam("file")) {
            request->send(400, "application/json", "{\"error\":\"missing file\"}");
            return;
        }
        String path = request->getParam("file")->value();
        path.trim();
        if (!isAllowedMediaPath(path)) {
            request->send(400, "application/json", "{\"error\":\"invalid media path\"}");
            return;
        }
        if (!storage.exists(path.c_str())) {
            request->send(404, "application/json", "{\"error\":\"file not found\"}");
            return;
        }
        if (!queueAction(ACTION_DELETE_FILE, path)) {
            request->send(503, "application/json", "{\"error\":\"command queue busy\"}");
            return;
        }
        request->send(202, "application/json", "{\"status\":\"delete queued\"}");
    });

    server.on("/api/led", HTTP_POST, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        if (!queueAction(ACTION_TOGGLE_LED)) {
            request->send(503, "application/json", "{\"error\":\"command queue busy\"}");
            return;
        }
        request->send(202, "application/json", "{\"status\":\"LED toggle queued\"}");
    });

    server.on("/api/restart", HTTP_POST, [](AsyncWebServerRequest* request) {
        if (!requireAuthentication(request)) return;
        if (!queueAction(ACTION_RESTART)) {
            request->send(503, "application/json", "{\"error\":\"command queue busy\"}");
            return;
        }
        request->send(202, "application/json", "{\"status\":\"restart queued\"}");
    });

    server.on("/api/upload", HTTP_POST,
        [](AsyncWebServerRequest* request) {
            if (!requireAuthentication(request)) return;
            // Upload chunks are processed by the body callback below.
        },
        [](AsyncWebServerRequest* request, String filename, size_t index,
           uint8_t* data, size_t len, bool final) {
            if (request == nullptr || !request->authenticate(MAI_API_USERNAME, MAI_API_PASSWORD)) return;
            if (uploadStateMutex == nullptr ||
                xSemaphoreTake(uploadStateMutex, pdMS_TO_TICKS(3000)) != pdTRUE) {
                request->send(503, "application/json", "{\"error\":\"upload handler busy\"}");
                return;
            }

            // Clean up an abandoned connection before accepting a new upload.
            if (uploadActive && (uint32_t)(millis() - uploadLastActivity) > 120000UL) {
                clearUploadState(true);
            }

            if (index == 0) {
                if (uploadActive) {
                    xSemaphoreGive(uploadStateMutex);
                    request->send(409, "application/json", "{\"error\":\"another upload is active\"}");
                    return;
                }
                if (!storage.sdReady()) {
                    xSemaphoreGive(uploadStateMutex);
                    request->send(503, "application/json", "{\"error\":\"SD unavailable\"}");
                    return;
                }
                if (filename.length() == 0 || filename.length() > 64 ||
                    filename.indexOf('/') >= 0 || filename.indexOf('\\') >= 0 ||
                    filename.indexOf("..") >= 0 || filename.startsWith(".")) {
                    xSemaphoreGive(uploadStateMutex);
                    request->send(400, "application/json", "{\"error\":\"invalid filename\"}");
                    return;
                }
                for (size_t i = 0; i < filename.length(); ++i) {
                    const uint8_t c = (uint8_t)filename[i];
                    if (c < 32 || c == 127 || c == ':' || c == '?') {
                        xSemaphoreGive(uploadStateMutex);
                        request->send(400, "application/json", "{\"error\":\"filename contains unsupported characters\"}");
                        return;
                    }
                }

                String folder = request->hasParam("folder")
                    ? request->getParam("folder")->value()
                    : String(IMAGE_FOLDER);
                if (folder != IMAGE_FOLDER && folder != GIF_FOLDER && folder != AUDIO_FOLDER) {
                    xSemaphoreGive(uploadStateMutex);
                    request->send(400, "application/json", "{\"error\":\"invalid upload folder\"}");
                    return;
                }
                if (!fileTypeAllowed(folder, filename)) {
                    xSemaphoreGive(uploadStateMutex);
                    request->send(415, "application/json", "{\"error\":\"file extension does not match destination\"}");
                    return;
                }

                uploadFinalPath = folder + "/" + filename;
                char tempName[40];
                snprintf(tempName, sizeof(tempName), ".mai-upload-%08lx.part", (unsigned long)millis());
                uploadTempPath = folder + "/" + tempName;
                if (uploadFinalPath.length() >= MEDIA_MENU_PATH_LEN ||
                    uploadTempPath.length() >= MEDIA_MENU_PATH_LEN) {
                    clearUploadState(false);
                    xSemaphoreGive(uploadStateMutex);
                    request->send(400, "application/json", "{\"error\":\"file path too long\"}");
                    return;
                }

                if (!storage.lock(2000)) {
                    clearUploadState(false);
                    xSemaphoreGive(uploadStateMutex);
                    request->send(503, "application/json", "{\"error\":\"SD busy\"}");
                    return;
                }
                if (!SD.exists(folder)) SD.mkdir(folder);
                if (SD.exists(uploadTempPath)) SD.remove(uploadTempPath);
                activeUploadFile = SD.open(uploadTempPath, FILE_WRITE);
                storage.unlock();
                if (!activeUploadFile) {
                    clearUploadState(false);
                    xSemaphoreGive(uploadStateMutex);
                    request->send(500, "application/json", "{\"error\":\"cannot create temporary upload file\"}");
                    return;
                }
                activeUploadRequest = request;
                uploadActive = true;
                uploadBytes = 0;
                uploadLastActivity = millis();
                Serial.printf("Upload started: %s\n", uploadFinalPath.c_str());
            }

            if (!uploadActive || activeUploadRequest != request) {
                xSemaphoreGive(uploadStateMutex);
                if (index == 0) request->send(409, "application/json", "{\"error\":\"upload session not accepted\"}");
                return;
            }

            if ((uint64_t)index + (uint64_t)len > MAI_MAX_UPLOAD_BYTES || index != uploadBytes) {
                clearUploadState(true);
                xSemaphoreGive(uploadStateMutex);
                request->send((uint64_t)index + (uint64_t)len > MAI_MAX_UPLOAD_BYTES ? 413 : 400,
                              "application/json",
                              (uint64_t)index + (uint64_t)len > MAI_MAX_UPLOAD_BYTES
                                  ? "{\"error\":\"upload exceeds 8 MiB limit\"}"
                                  : "{\"error\":\"upload chunk offset is not sequential\"}");
                return;
            }

            uploadLastActivity = millis();
            if (len > 0) {
                if (!storage.lock(2500)) {
                    clearUploadState(true);
                    xSemaphoreGive(uploadStateMutex);
                    request->send(503, "application/json", "{\"error\":\"SD busy while writing\"}");
                    return;
                }
                const size_t written = activeUploadFile.write(data, len);
                storage.unlock();
                if (written != len) {
                    clearUploadState(true);
                    xSemaphoreGive(uploadStateMutex);
                    request->send(500, "application/json", "{\"error\":\"SD write failed\"}");
                    return;
                }
                uploadBytes += (uint32_t)written;
            }

            if (final && uploadBytes == 0) {
                clearUploadState(true);
                xSemaphoreGive(uploadStateMutex);
                request->send(400, "application/json", "{\"error\":\"empty upload\"}");
                return;
            }

            if (final) {
                bool committed = false;
                if (storage.lock(3000)) {
                    activeUploadFile.flush();
                    activeUploadFile.close();

                    // Keep the previous file until the new upload is complete.
                    String backupPath = uploadFinalPath + ".bak";
                    bool hadOriginal = false;
                    if (SD.exists(backupPath)) SD.remove(backupPath);
                    if (SD.exists(uploadFinalPath)) {
                        hadOriginal = SD.rename(uploadFinalPath, backupPath);
                    }
                    committed = SD.rename(uploadTempPath, uploadFinalPath);
                    if (committed) {
                        if (hadOriginal && SD.exists(backupPath)) SD.remove(backupPath);
                    } else {
                        if (hadOriginal && SD.exists(backupPath)) SD.rename(backupPath, uploadFinalPath);
                        if (SD.exists(uploadTempPath)) SD.remove(uploadTempPath);
                    }
                    storage.unlock();
                }

                const String completedPath = uploadFinalPath;
                const uint32_t completedBytes = uploadBytes;
                clearUploadState(!committed);
                xSemaphoreGive(uploadStateMutex);
                if (committed) {
                    request->send(200, "application/json", "{\"status\":\"success\",\"message\":\"file uploaded\"}");
                    Serial.printf("Upload complete: %s (%lu bytes)\n", completedPath.c_str(), (unsigned long)completedBytes);
                } else {
                    request->send(500, "application/json", "{\"error\":\"could not commit uploaded file\"}");
                }
                return;
            }

            xSemaphoreGive(uploadStateMutex);
        }
    );

    server.onNotFound([this](AsyncWebServerRequest* request) { handleStaticFile(request); });
    server.begin();
    Serial.println("API READY");
}

void MaiAPI::handle()
{
    if (uploadStateMutex != nullptr && xSemaphoreTake(uploadStateMutex, 0) == pdTRUE) {
        if (uploadActive && (uint32_t)(millis() - uploadLastActivity) > 120000UL) {
            Serial.println("Upload timed out; removing incomplete file");
            clearUploadState(true);
        }
        xSemaphoreGive(uploadStateMutex);
    }

    PendingAction action = ACTION_NONE;
    char path[MEDIA_MENU_PATH_LEN] = {0};

    portENTER_CRITICAL(&actionMux);
    action = (PendingAction)pendingAction;
    if (action != ACTION_NONE) {
        strncpy(path, pendingPath, sizeof(path) - 1);
        pendingPath[0] = '\0';
        pendingAction = ACTION_NONE;
    }
    portEXIT_CRITICAL(&actionMux);

    switch (action) {
        case ACTION_PLAY_MEDIA: {
            media.stop();
            const bool isGif = strncmp(path, GIF_FOLDER "/", strlen(GIF_FOLDER) + 1) == 0;
            const bool ok = isGif ? media.playGIF(path) : media.showImage(path);
            if (ok) rotaryMenu.externalMediaStarted();
            else Serial.printf("WEB MEDIA PLAY FAILED: %s\n", path);
            break;
        }
        case ACTION_STOP_MEDIA:
            media.stop();
            rotaryMenu.externalMediaStopped();
            break;
        case ACTION_DELETE_FILE:
            if (strcmp(media.currentPath(), path) == 0) {
                media.stop();
                rotaryMenu.externalMediaStopped();
            }
            if (!storage.remove(path)) Serial.printf("WEB DELETE FAILED: %s\n", path);
            else Serial.printf("WEB DELETED: %s\n", path);
            break;
        case ACTION_TOGGLE_LED:
            ledState = !ledState;
#if STATUS_LED_ACTIVE_HIGH
            digitalWrite(STATUS_LED_PIN, ledState ? HIGH : LOW);
#else
            digitalWrite(STATUS_LED_PIN, ledState ? LOW : HIGH);
#endif
            break;
        case ACTION_RESTART:
            Serial.println("Restart requested from dashboard");
            delay(250);
            ESP.restart();
            break;
        case ACTION_NONE:
        default:
            break;
    }
}
