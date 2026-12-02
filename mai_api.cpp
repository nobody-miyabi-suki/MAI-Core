#include "mai_api.h"
#include "config.h"
#include "system.h"
#include "mai_network.h"
#include "media.h"
#include "storage.h"
#include "rotary_menu.h"
#if MAI_ENABLE_AUDIO
#include "audio.h"
#endif
#include <SD.h>
#include <WiFi.h>
#if MAI_OTA_ENABLE
#include <Update.h>
#endif

MaiAPI api;

MaiAPI::MaiAPI() : server(nullptr) {}


// =====================================================
// HELPERS
// =====================================================

static String jsonEscape(const String& s)
{
    String o;
    o.reserve(s.length() + 8);

    for (size_t i = 0; i < s.length(); i++) {
        char c = s[i];
        switch (c) {
            case '"':  o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n";  break;
            case '\t': o += "\\t";  break;
            default:
                if ((uint8_t)c >= 0x20) o += c;
                break;
        }
    }
    return o;
}

static void sendJson(AsyncWebServerRequest* r, int code, const String& body)
{
    AsyncWebServerResponse* res = r->beginResponse(code, "application/json", body);
    res->addHeader("Cache-Control", "no-store");
    r->send(res);
}

static void sendError(AsyncWebServerRequest* r, int code, const char* msg)
{
    sendJson(r, code, String("{\"ok\":false,\"error\":\"") + jsonEscape(msg) + "\"}");
}

static void sendOk(AsyncWebServerRequest* r, const String& extra = "")
{
    String b = "{\"ok\":true";
    if (extra.length()) {
        b += ",";
        b += extra;
    }
    b += "}";
    sendJson(r, 200, b);
}

static String param(AsyncWebServerRequest* r, const char* name, const String& def = "")
{
    return r->hasParam(name) ? r->getParam(name)->value() : def;
}

static bool paramTrue(AsyncWebServerRequest* r, const char* name)
{
    String v = param(r, name);
    v.toLowerCase();
    return v == "1" || v == "true" || v == "on" || v == "yes";
}

// ---- optional token (secrets.h: MAI_API_TOKEN) ----

static bool authRequired()
{
    return strlen(MAI_API_TOKEN) > 0;
}

static bool authorized(AsyncWebServerRequest* r)
{
    if (!authRequired()) return true;

    String t;
    if (r->hasHeader("X-Token"))               t = r->header("X-Token");
    else if (r->hasParam("token"))             t = r->getParam("token")->value();
    else if (r->hasParam("token", true))       t = r->getParam("token", true)->value();

    return t.length() > 0 && t == MAI_API_TOKEN;
}

#define REQUIRE_AUTH(r) \
    do { if (!authorized(r)) { sendError(r, 401, "unauthorized"); return; } } while (0)

// ---- paths and names ----

static bool safePath(const String& p)
{
    if (p.length() == 0 || p.length() > 95) return false;
    if (p.indexOf("..") >= 0 || p.indexOf("//") >= 0 || p.indexOf('\\') >= 0) return false;
    for (size_t i = 0; i < p.length(); i++) {
        if ((uint8_t)p[i] < 0x20) return false;
    }
    return true;
}

// /media/images/x.bin is "directly in" /media/images
static bool directlyIn(const String& p, const char* folder)
{
    String pre = String(folder) + "/";
    return p.startsWith(pre) && p.length() > pre.length() && p.indexOf('/', pre.length()) < 0;
}

static bool endsWithNoCase(const String& s, const char* ext)
{
    String l = s;
    l.toLowerCase();
    return l.endsWith(ext);
}

static bool isShowable(const String& p)        // image or GIF .bin
{
    return (directlyIn(p, IMAGE_FOLDER) || directlyIn(p, GIF_FOLDER)) && endsWithNoCase(p, ".bin");
}

static bool isAudioFile(const String& p)
{
    return directlyIn(p, AUDIO_FOLDER) && endsWithNoCase(p, ".wav");
}

// letters, digits, space and _ - . ( ) ; max 47 characters (the menu limit)
static bool validName(const String& n)
{
    if (n.length() == 0 || n.length() > 47) return false;
    if (n[0] == '.' || n.indexOf("..") >= 0) return false;
    char last = n[n.length() - 1];
    if (last == ' ' || last == '.') return false;

    for (size_t i = 0; i < n.length(); i++) {
        char c = n[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == ' ' || c == '_' || c == '-' || c == '.' || c == '(' || c == ')';
        if (!ok) return false;
    }
    return true;
}

static String baseName(const char* full)
{
    const char* slash = strrchr(full, '/');
    return String(slash ? slash + 1 : full);
}

static const char* folderAlias(const String& f)
{
    if (f == "images") return IMAGE_FOLDER;
    if (f == "gifs")   return GIF_FOLDER;
    if (f == "audio")  return AUDIO_FOLDER;
    if (f == "root")   return "/";
    return nullptr;
}

static const char* typeFor(const String& folder, const String& name)
{
    if (folder == IMAGE_FOLDER && endsWithNoCase(name, ".bin")) return "image";
    if (folder == GIF_FOLDER   && endsWithNoCase(name, ".bin")) return "gif";
    if (folder == AUDIO_FOLDER && endsWithNoCase(name, ".wav")) return "audio";
    if (endsWithNoCase(name, ".html")) return "html";
    if (endsWithNoCase(name, ".css"))  return "css";
    if (endsWithNoCase(name, ".js"))   return "javascript";
    if (endsWithNoCase(name, ".json")) return "json";
    return "other";
}

static bool currentlyShown(const String& path)
{
    return path == media.currentPath();
}

#if MAI_LED_PIN >= 0
static bool ledOn = false;
#else
static const bool ledOn = false;
#endif

#if MAI_OTA_ENABLE
static bool otaActive = false;
#endif
#if MAI_LIVE_ENABLE
static uint8_t liveBuf[40960];
static size_t livePos = 0;
#endif


// =====================================================
// STATUS
// =====================================================

static String buildStatus()
{
    uint64_t total = 0, used = 0;
    bool sd = storage.getSpace(total, used);

    RotaryMenu::SlideInfo si = rotaryMenu.slideshowInfo();

    String j;
    j.reserve(1100);

    j += "{\"ok\":true,\"name\":\"" MAI_NAME "\",\"version\":\"" MAI_VERSION "\"";
    j += ",\"uptime\":" + String(systemInfo.uptime());
    j += ",\"datetime\":\"";
    j += systemInfo.getDateTime();
    j += "\",\"ntp\":\"";
    j += systemInfo.ntpReady() ? "true" : "false";
    j += "\"";
    j += ",\"chip\":\"" + jsonEscape(systemInfo.chipModel()) + "\"";
    j += ",\"flashKB\":" + String(systemInfo.flashSize());

    j += ",\"heap\":{\"free\":" + String(systemInfo.freeRAM());
    j += ",\"min\":" + String(systemInfo.heapMinFree());
    j += ",\"total\":" + String(systemInfo.heapTotal()) + "}";

    j += ",\"wifi\":{\"connected\":" + String(network.connected() ? "true" : "false");
    j += ",\"ssid\":\"" + jsonEscape(network.getSSID()) + "\"";
    j += ",\"ip\":\"" + network.getIP() + "\"";
    j += ",\"rssi\":" + String(network.getRSSI());
    j += ",\"mac\":\"" + network.getMAC() + "\"";
    j += ",\"host\":\"" + network.getHostname() + "\"}";

    j += ",\"ap\":{\"ssid\":\"" AP_SSID "\",\"ip\":\"" + network.getAPIP() + "\"";
    j += ",\"clients\":" + String(network.getAPClients()) + "}";

    j += ",\"sd\":{\"ready\":" + String(sd ? "true" : "false");
    j += ",\"clockHz\":" + String(storage.clockHz());
    j += ",\"total\":" + String((unsigned long long)total);
    j += ",\"used\":" + String((unsigned long long)used);
    j += ",\"free\":" + String((unsigned long long)(total > used ? total - used : 0)) + "}";

    j += ",\"screen\":\"" + String(rotaryMenu.screenName()) + "\"";

    String cur = media.currentPath();
    j += ",\"media\":{\"file\":\"" + jsonEscape(cur) + "\"";
    j += ",\"kind\":\"" + String(cur.length() ? (media.currentIsGif() ? "gif" : "image") : "") + "\"";
    j += ",\"playing\":" + String(media.isPlaying() ? "true" : "false") + "}";

    j += ",\"slideshow\":{\"active\":" + String(si.active ? "true" : "false");
    j += ",\"type\":\"" + String(si.gifs ? "gifs" : "images") + "\"";
    j += ",\"interval\":" + String(si.intervalSec);
    j += ",\"shuffle\":" + String(si.shuffle ? "true" : "false");
    j += ",\"index\":" + String(si.index);
    j += ",\"total\":" + String(si.total) + "}";

#if MAI_ENABLE_AUDIO
    bool ap = audio.isPlaying();
    j += ",\"audio\":{\"playing\":" + String(ap ? "true" : "false");
    j += ",\"file\":\"" + jsonEscape(ap ? audio.currentName() : "") + "\"";
    j += ",\"volume\":" + String(audio.volume());
    j += ",\"progress\":" + String(audio.progress());
    j += ",\"underruns\":" + String(audio.underruns()) + "}";
#endif

    j += ",\"features\":{\"audio\":" + String(MAI_ENABLE_AUDIO ? "true" : "false");
    j += ",\"led\":" + String(MAI_LED_PIN >= 0 ? "true" : "false");
    j += ",\"maxItems\":" + String(MAX_MENU_ITEMS) + "}";

    j += ",\"ledOn\":" + String(ledOn ? "true" : "false");
    j += ",\"auth\":" + String(authRequired() ? "true" : "false");
    j += "}";
    return j;
}

static void handleStatus(AsyncWebServerRequest* request)
{
    sendJson(request, 200, buildStatus());
}


// =====================================================
// FILES (paged, streamed)
//
// GET /api/files?folder=images|gifs|audio|root&offset=0&limit=100&q=text
// =====================================================

static void handleFiles(AsyncWebServerRequest* request)
{
    if (!storage.sdReady()) {
        sendError(request, 503, "SD card not ready");
        return;
    }

    String folder = param(request, "folder", "images");
    const char* dirPath = folderAlias(folder);
    if (!dirPath) {
        sendError(request, 400, "unknown folder (images, gifs, audio, root)");
        return;
    }

    int offset = param(request, "offset", "0").toInt();
    int limit  = param(request, "limit", "100").toInt();
    if (offset < 0) offset = 0;
    if (limit < 1) limit = 1;
    if (limit > 200) limit = 200;

    String q = param(request, "q");
    q.toLowerCase();

    AsyncResponseStream* res = request->beginResponseStream("application/json");
    res->addHeader("Cache-Control", "no-store");
    res->print("{\"ok\":true,\"folder\":\"" + folder + "\",\"items\":[");

    int total = 0;
    int emitted = 0;
    bool first = true;

    File dir = SD.open(dirPath);
    if (dir && dir.isDirectory()) {
        File f = dir.openNextFile();
        while (f) {
            if (!f.isDirectory()) {
                String name = baseName(f.name());

                if (name.length() && name[0] != '.' && !name.endsWith(".part")) {
                    bool match = true;
                    if (q.length()) {
                        String l = name;
                        l.toLowerCase();
                        match = l.indexOf(q) >= 0;
                    }

                    if (match) {
                        if (total >= offset && emitted < limit) {
                            String path = (String(dirPath) == "/") ? ("/" + name) : (String(dirPath) + "/" + name);
                            if (!first) res->print(",");
                            first = false;
                            res->print("{\"name\":\"" + jsonEscape(name) + "\",\"path\":\"" + jsonEscape(path) +
                                       "\",\"type\":\"" + typeFor(dirPath, name) +
                                       "\",\"size\":" + String((unsigned long)f.size()) + "}");
                            emitted++;
                        }
                        total++;
                    }
                }
            }
            f.close();
            f = dir.openNextFile();
        }
    }
    if (dir) dir.close();

    res->print("],\"offset\":" + String(offset) + ",\"count\":" + String(emitted) +
               ",\"total\":" + String(total) + ",\"more\":" + String((offset + emitted) < total ? "true" : "false") + "}");
    request->send(res);
}


// =====================================================
// DELETE / RENAME
// =====================================================

static bool audioIsUsing(const String& path)
{
#if MAI_ENABLE_AUDIO
    return audio.isPlaying() && path == audio.currentPath();
#else
    (void)path;
    return false;
#endif
}

static void handleDelete(AsyncWebServerRequest* request)
{
    REQUIRE_AUTH(request);

    String file = param(request, "file");
    file.trim();

    if (!safePath(file) || !(isShowable(file) || isAudioFile(file))) {
        sendError(request, 400, "unsupported path");
        return;
    }
    if (!storage.sdReady()) { sendError(request, 503, "SD card not ready"); return; }
    if (!SD.exists(file))   { sendError(request, 404, "file not found"); return; }

    if (currentlyShown(file) || audioIsUsing(file)) {
        sendError(request, 409, "file is in use, stop it first");
        return;
    }

    if (!SD.remove(file)) {
        sendError(request, 500, "could not delete");
        return;
    }

    storage.invalidateSpace();
    sendOk(request, "\"deleted\":\"" + jsonEscape(file) + "\"");
}

static void handleRename(AsyncWebServerRequest* request)
{
    REQUIRE_AUTH(request);

    String from = param(request, "from");
    String to   = param(request, "to");
    from.trim();
    to.trim();

    if (!safePath(from) || !(isShowable(from) || isAudioFile(from))) {
        sendError(request, 400, "unsupported path");
        return;
    }
    if (!validName(to)) {
        sendError(request, 400, "invalid new name (letters, digits, space, _ - . ( ) , max 47)");
        return;
    }

    // keep the extension, so the file stays in its type
    int dot = from.lastIndexOf('.');
    String ext = from.substring(dot);
    if (!endsWithNoCase(to, ext.c_str())) {
        to += ext;
        if (!validName(to)) { sendError(request, 400, "invalid new name"); return; }
    }

    int slash = from.lastIndexOf('/');
    String dest = from.substring(0, slash + 1) + to;

    if (!storage.sdReady())  { sendError(request, 503, "SD card not ready"); return; }
    if (!SD.exists(from))    { sendError(request, 404, "file not found"); return; }
    if (SD.exists(dest))     { sendError(request, 409, "a file with that name already exists"); return; }
    if (currentlyShown(from) || audioIsUsing(from)) {
        sendError(request, 409, "file is in use, stop it first");
        return;
    }

    if (!SD.rename(from, dest)) {
        sendError(request, 500, "could not rename");
        return;
    }

    sendOk(request, "\"path\":\"" + jsonEscape(dest) + "\"");
}


// =====================================================
// MEDIA / SLIDESHOW (queued: the screen is driven from loop())
// =====================================================

static void handleMediaPlay(AsyncWebServerRequest* request)
{
    REQUIRE_AUTH(request);

    String file = param(request, "file");
    file.trim();

    if (!safePath(file) || !isShowable(file)) {
        sendError(request, 400, "unsupported path (use /media/images or /media/gifs .bin files)");
        return;
    }
    if (!storage.sdReady()) { sendError(request, 503, "SD card not ready"); return; }
    if (!SD.exists(file))   { sendError(request, 404, "file not found"); return; }

    rotaryMenu.requestPlay(file.c_str());
    sendOk(request, "\"status\":\"queued\"");
}

static void handleMediaStop(AsyncWebServerRequest* request)
{
    REQUIRE_AUTH(request);
    rotaryMenu.requestStop();
    sendOk(request, "\"status\":\"stop queued\"");
}

static void handleMediaStatus(AsyncWebServerRequest* request)
{
    String cur = media.currentPath();
    String j = "{\"ok\":true,\"screen\":\"" + String(rotaryMenu.screenName()) + "\"";
    j += ",\"file\":\"" + jsonEscape(cur) + "\"";
    j += ",\"kind\":\"" + String(cur.length() ? (media.currentIsGif() ? "gif" : "image") : "") + "\"";
    j += ",\"playing\":" + String(media.isPlaying() ? "true" : "false") + "}";
    sendJson(request, 200, j);
}

static void handleSlideshowStart(AsyncWebServerRequest* request)
{
    REQUIRE_AUTH(request);

    if (!storage.sdReady()) { sendError(request, 503, "SD card not ready"); return; }

    String type = param(request, "type", "images");
    if (type != "images" && type != "gifs") {
        sendError(request, 400, "type must be images or gifs");
        return;
    }

    int interval = param(request, "interval", String(SLIDESHOW_DEFAULT_SEC)).toInt();
    if (interval < 2) interval = 2;
    if (interval > 3600) interval = 3600;

    bool shuffle = paramTrue(request, "shuffle");

    rotaryMenu.requestSlideshow(type == "gifs", (uint16_t)interval, shuffle);
    sendOk(request, "\"status\":\"queued\",\"type\":\"" + type + "\",\"interval\":" + String(interval) +
                    ",\"shuffle\":" + String(shuffle ? "true" : "false"));
}


// =====================================================
// LED / RESTART
// =====================================================

static void handleLed(AsyncWebServerRequest* request)
{
    REQUIRE_AUTH(request);

#if MAI_LED_PIN >= 0
    String state = param(request, "state", "toggle");
    state.toLowerCase();

    if (state == "on" || state == "1")       ledOn = true;
    else if (state == "off" || state == "0") ledOn = false;
    else                                     ledOn = !ledOn;

    digitalWrite(MAI_LED_PIN, ledOn ? HIGH : LOW);
    sendOk(request, "\"led\":" + String(ledOn ? "true" : "false"));
#else
    sendError(request, 501, "no LED configured (MAI_LED_PIN)");
#endif
}

static void handleRestart(AsyncWebServerRequest* request)
{
    REQUIRE_AUTH(request);
    sendOk(request, "\"status\":\"restarting\"");
    rotaryMenu.requestRestart();
}


// =====================================================
// AUDIO (needs MAI_ENABLE_AUDIO 1)
// =====================================================

static void handleAudioPlay(AsyncWebServerRequest* request)
{
    REQUIRE_AUTH(request);
#if MAI_ENABLE_AUDIO
    String file = param(request, "file");
    file.trim();
    if (!safePath(file) || !isAudioFile(file)) {
        sendError(request, 400, "unsupported path (use /media/audio .wav files)");
        return;
    }
    if (!SD.exists(file)) { sendError(request, 404, "file not found"); return; }
    audio.requestPlay(file.c_str());
    sendOk(request, "\"status\":\"audio requested\"");
#else
    sendError(request, 501, "audio is disabled in this firmware (MAI_ENABLE_AUDIO)");
#endif
}

static void handleAudioStop(AsyncWebServerRequest* request)
{
    REQUIRE_AUTH(request);
#if MAI_ENABLE_AUDIO
    audio.requestStop();
    sendOk(request, "\"status\":\"audio stop requested\"");
#else
    sendError(request, 501, "audio is disabled in this firmware (MAI_ENABLE_AUDIO)");
#endif
}

static void handleAudioVolume(AsyncWebServerRequest* request)
{
    REQUIRE_AUTH(request);
#if MAI_ENABLE_AUDIO
    if (!request->hasParam("value")) { sendError(request, 400, "missing value"); return; }
    int v = request->getParam("value")->value().toInt();
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    audio.setVolume((uint8_t)v);
    sendOk(request, "\"volume\":" + String(v));
#else
    sendError(request, 501, "audio is disabled in this firmware (MAI_ENABLE_AUDIO)");
#endif
}

static void handleAudioStatus(AsyncWebServerRequest* request)
{
#if MAI_ENABLE_AUDIO
    bool playing = audio.isPlaying();
    String j = "{\"ok\":true,\"playing\":" + String(playing ? "true" : "false");
    j += ",\"file\":\"" + jsonEscape(playing ? audio.currentName() : "") + "\"";
    j += ",\"volume\":" + String(audio.volume());
    j += ",\"progress\":" + String(audio.progress());
    j += ",\"rate\":" + String(audio.sampleRate());
    j += ",\"underruns\":" + String(audio.underruns()) + "}";
    sendJson(request, 200, j);
#else
    sendError(request, 501, "audio is disabled in this firmware (MAI_ENABLE_AUDIO)");
#endif
}


// =====================================================
// LEGACY ENDPOINTS (kept for older scripts)
// =====================================================

static void handleSystem(AsyncWebServerRequest* request)
{
    String j = "{";
    j += "\"name\":\"" MAI_NAME "\",";
    j += "\"version\":\"" MAI_VERSION "\",";
    j += "\"cpu\":" + String(systemInfo.cpuFreq()) + ",";
    j += "\"ram\":" + String(systemInfo.freeRAM()) + ",";
    j += "\"flash\":" + String(systemInfo.flashSize()) + ",";
    j += "\"uptime\":" + String(systemInfo.uptime());
    j += "}";
    sendJson(request, 200, j);
}

static void handleNetwork(AsyncWebServerRequest* request)
{
    String j = "{";
    j += "\"ssid\":\"" + jsonEscape(network.getSSID()) + "\",";
    j += "\"ip\":\"" + network.getIP() + "\",";
    j += "\"rssi\":" + String(network.getRSSI());
    j += "}";
    sendJson(request, 200, j);
}

static void handleStorage(AsyncWebServerRequest* request)
{
    uint64_t total = 0, used = 0;
    bool ready = storage.getSpace(total, used, paramTrue(request, "refresh"));

    String j = "{";
    j += "\"ready\":" + String(ready ? "true" : "false") + ",";
    j += "\"total\":" + String((unsigned long long)total) + ",";
    j += "\"used\":" + String((unsigned long long)used) + ",";
    j += "\"free\":" + String((unsigned long long)(total > used ? total - used : 0));
    j += "}";
    sendJson(request, 200, j);
}


// =====================================================
// UPLOAD
//
// POST /api/upload   multipart form, fields: folder (optional, first), file
//   .bin -> /media/images (default) or /media/gifs
//   .wav -> /media/audio
// The file is written as NAME.part and renamed when it is complete, so an
// interrupted upload never replaces a good file.
// =====================================================

static bool uploadLooksValid(const String& finalPath, size_t size)
{
    if (directlyIn(finalPath, IMAGE_FOLDER)) {
        return size == 40960 || size == 40964;
    }
    if (directlyIn(finalPath, GIF_FOLDER)) {
        return size >= 40960 && (size % 40960) == 0;
    }
    if (directlyIn(finalPath, AUDIO_FOLDER)) {
        if (size < 48) return false;
        File f = SD.open(finalPath + ".part", FILE_READ);
        if (!f) return false;
        char h[4] = {0, 0, 0, 0};
        f.read((uint8_t*)h, 4);
        f.close();
        return memcmp(h, "RIFF", 4) == 0;
    }
    return false;
}

static void handleUploadChunk(AsyncWebServerRequest* request, String filename,
                              size_t index, uint8_t* data, size_t len, bool final)
{
    if (!index) {
        if (!authorized(request)) { sendError(request, 401, "unauthorized"); return; }
        if (!storage.sdReady())   { sendError(request, 503, "SD card not ready"); return; }

        if (!validName(filename)) {
            sendError(request, 400, "invalid file name (letters, digits, space, _ - . ( ) , max 47)");
            return;
        }

        bool isBin = endsWithNoCase(filename, ".bin");
        bool isWav = endsWithNoCase(filename, ".wav");

        if (!isBin && !isWav) {
            sendError(request, 400, "only .bin (images, GIFs) and .wav (audio) files are accepted");
            return;
        }
        if (isWav && !MAI_ENABLE_AUDIO) {
            sendError(request, 400, "audio is disabled in this firmware");
            return;
        }

        String folder = isWav ? String(AUDIO_FOLDER) : String(IMAGE_FOLDER);
        if (request->hasParam("folder", true)) {
            folder = request->getParam("folder", true)->value();
        }

        if (folder != IMAGE_FOLDER && folder != GIF_FOLDER && folder != AUDIO_FOLDER) {
            sendError(request, 403, "folder must be /media/images, /media/gifs or /media/audio");
            return;
        }
        if ((folder == AUDIO_FOLDER) != isWav) {
            sendError(request, 400, "audio goes in /media/audio, pictures in /media/images or /media/gifs");
            return;
        }

        // enough room? (Content-Length is a little bigger than the file)
        uint64_t total = 0, used = 0;
        storage.getSpace(total, used, true);
        uint64_t freeBytes = total > used ? total - used : 0;
        if ((uint64_t)request->contentLength() > freeBytes) {
            sendError(request, 507, "not enough space on the SD card");
            return;
        }

        if (!SD.exists(MEDIA_FOLDER)) SD.mkdir(MEDIA_FOLDER);
        if (!SD.exists(folder))       SD.mkdir(folder);

        String tmpPath = folder + "/" + filename + ".part";
        if (SD.exists(tmpPath)) SD.remove(tmpPath);

        File f = SD.open(tmpPath, FILE_WRITE);
        if (!f) {
            Serial.printf("UPLOAD: cannot create %s\n", tmpPath.c_str());
            sendError(request, 500, "cannot create file");
            return;
        }

        request->_tempFile = f;
        Serial.printf("UPLOAD start: %s\n", tmpPath.c_str());
    }

    if (!request->_tempFile) return;          // an error was already sent

    if (len > 0) {
        size_t written = request->_tempFile.write(data, len);
        if (written != len) {
            String tmp = request->_tempFile.path();
            request->_tempFile.close();
            request->_tempFile = File();
            SD.remove(tmp);
            storage.invalidateSpace();
            sendError(request, 507, "write failed (SD card full?)");
            return;
        }
    }

    if (final) {
        String tmp = request->_tempFile.path();
        size_t size = index + len;

        request->_tempFile.close();
        request->_tempFile = File();

        String finalPath = tmp.substring(0, tmp.length() - 5);       // strip ".part"

        if (!uploadLooksValid(finalPath, size)) {
            SD.remove(tmp);
            storage.invalidateSpace();
            sendError(request, 422, "file is not valid for that folder (images are 40960/40964 bytes, GIFs a multiple of 40960, audio a WAV)");
            return;
        }

        if (currentlyShown(finalPath) || audioIsUsing(finalPath)) {
            SD.remove(tmp);
            sendError(request, 409, "that file is in use, stop it first");
            return;
        }

        if (SD.exists(finalPath)) SD.remove(finalPath);

        if (!SD.rename(tmp, finalPath)) {
            SD.remove(tmp);
            sendError(request, 500, "could not save the file");
            return;
        }

        storage.invalidateSpace();
        Serial.printf("UPLOAD done: %s (%u bytes)\n", finalPath.c_str(), (unsigned)size);

        sendOk(request, "\"status\":\"success\",\"path\":\"" + jsonEscape(finalPath) + "\",\"size\":" + String((unsigned)size));
    }
}


#if MAI_OTA_ENABLE
// =====================================================
// OTA FIRMWARE UPDATE
// POST /api/ota   multipart upload of a compiled .bin firmware
// Safety check: the ESP32 image magic (0xE9) is verified before writing.
// =====================================================

static void handleOTAUpload(AsyncWebServerRequest* request, String filename,
                            size_t index, uint8_t* data, size_t len, bool final)
{
    if (!index) {
        REQUIRE_AUTH(request);
        if (!endsWithNoCase(filename, ".bin")) {
            sendError(request, 400, "OTA file must be a .bin firmware image");
            return;
        }
        if (len > 0 && data[0] != 0xE9) {
            sendError(request, 422, "not a valid ESP32 firmware image (bad magic byte)");
            return;
        }
        if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
            sendError(request, 500, "cannot start OTA (flash may be locked)");
            return;
        }
        otaActive = true;
        Serial.printf("OTA: start %s\r\n", filename.c_str());
    }

    if (!otaActive) return;

    if (len > 0) {
        size_t written = Update.write(data, len);
        if (written != len) {
            Serial.printf("OTA: write failed at %u\r\n", (unsigned)index);
            otaActive = false;
            Update.abort();
            sendError(request, 500, "OTA write failed");
            return;
        }
    }

    if (final) {
        if (!Update.end(true)) {
            otaActive = false;
            sendError(request, 500, "OTA finalize failed");
            return;
        }
        otaActive = false;
        Serial.println("OTA: done, scheduling restart");
        String jsonResp = "{";
        jsonResp += String('"') + "ok" + String('"') + ":true,";
        jsonResp += String('"') + "status" + String('"') + ":" + String('"') + "success" + String('"') + ",";
        jsonResp += String('"') + "restart" + String('"') + ":true";
        jsonResp += "}";
        AsyncWebServerResponse* res = request->beginResponse(200, "application/json", jsonResp);
        res->addHeader("Cache-Control", "no-store");
        request->send(res);
        rotaryMenu.requestRestart();
    }
}
#endif

#if MAI_LIVE_ENABLE
// =====================================================
// POST /api/live   raw 128x160 RGB565 frame (40960 bytes)
// Drawn to the screen immediately, not saved to SD.
// The Studio sends raw POST body; we read it via onBody callback.
// =====================================================

static size_t liveBodyLen = 0;
static uint8_t liveBodyBuf[40960];

static void handleLiveBody(AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total)
{
    REQUIRE_AUTH(request);

    if (liveBodyLen + len > sizeof(liveBodyBuf))
    {
        liveBodyLen = 0;
        sendError(request, 400, "frame too large");
        return;
    }

    memcpy(liveBodyBuf + liveBodyLen, data, len);
    liveBodyLen += len;

    if (index + len == total)
    {
        if (liveBodyLen >= 40960)
        {
            xSemaphoreTake(mediaMutex, portMAX_DELAY);
            bool ok = media.showLiveFrame(liveBodyBuf, liveBodyLen);
            xSemaphoreGive(mediaMutex);
            liveBodyLen = 0;
            if (ok)
            {
                String jsonResp = "{";
                jsonResp += String('"') + "ok" + String('"') + ":true,";
                jsonResp += String('"') + "status" + String('"') + ":" + String('"') + "framedrawn" + String('"');
                jsonResp += "}";
                AsyncWebServerResponse* res = request->beginResponse(200, "application/json", jsonResp);
                res->addHeader("Cache-Control", "no-store");
                request->send(res);
            }
            else
            {
                sendError(request, 500, "could not draw live frame");
            }
        }
        else
        {
            size_t got = liveBodyLen;
            liveBodyLen = 0;
            sendError(request, 400, ("incomplete frame (need 40960 bytes, got " + String(got) + ")").c_str());
        }
    }
}
#endif
// =====================================================
// THUMBNAIL
// GET /api/thumb?path=/media/images/foo.bin&w=32&h=40
// Downscaled RGB565 thumbnail of an image (first frame for GIFs).
// =====================================================

static void handleThumb(AsyncWebServerRequest* request)
{
    String path = param(request, "path");
    int w = param(request, "w", "32").toInt();
    int h = param(request, "h", "40").toInt();
    if (w < 8 || w > 128) w = 32;
    if (h < 8 || h > 160) h = 40;

    if (!safePath(path) || !isShowable(path)) {
        sendError(request, 400, "invalid image path");
        return;
    }
    if (!SD.exists(path)) {
        sendError(request, 404, "file not found");
        return;
    }

    File file = SD.open(path, FILE_READ);
    if (!file) {
        sendError(request, 500, "cannot open file");
        return;
    }

    size_t fileSize = file.size();
    bool isGif = (fileSize % 40960 == 0 && fileSize >= 40960);
    uint32_t frameSize = isGif ? 40960 : fileSize;
    int srcW = 128, srcH = 160;

    uint8_t* frame = (uint8_t*)malloc(frameSize);
    if (!frame) { file.close(); sendError(request, 500, "oom"); return; }

    size_t got = file.read(frame, frameSize);
    file.close();

    if (got != frameSize) { free(frame); sendError(request, 500, "read failed"); return; }

    size_t outSize = w * h * 2;
    uint8_t* out = (uint8_t*)malloc(outSize);
    if (!out) { free(frame); sendError(request, 500, "oom"); return; }

    for (int y = 0; y < h; y++) {
        int sy = (y * srcH) / h;
        for (int x = 0; x < w; x++) {
            int sx = (x * srcW) / w;
            uint16_t px = ((uint16_t*)frame)[sy * srcW + sx];
            out[(y * w + x) * 2] = px & 0xFF;
            out[(y * w + x) * 2 + 1] = px >> 8;
        }
    }

    free(frame);

    AsyncResponseStream* res = request->beginResponseStream("image/rgb565");
    res->write(out, outSize);
    res->addHeader("Cache-Control", "max-age=3600");
    request->send(res);
    free(out);
}

// =====================================================
// STATIC FILES (the dashboard lives on the SD card root)
// =====================================================

static const char FALLBACK_PAGE[] PROGMEM =
    "<!doctype html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>MAI Core</title></head>"
    "<body style=\"font-family:system-ui,sans-serif;background:#140e24;color:#ece4ff;padding:2rem;line-height:1.5\">"
    "<h1 style=\"color:#b48cff\">MAI Core</h1>"
    "<p>The dashboard files are not on the SD card yet.</p>"
    "<p>Copy <b>index.html</b>, <b>style.css</b> and <b>script.js</b> from the project's "
    "<code>data</code> folder to the <b>root</b> of the SD card, then reload this page.</p>"
    "<p><a style=\"color:#b48cff\" href=\"/api/status\">/api/status</a> works already.</p>"
    "</body></html>";

String MaiAPI::getContentType(const String& path)
{
    if (path.endsWith(".html")) return "text/html";
    if (path.endsWith(".css"))  return "text/css";
    if (path.endsWith(".js"))   return "application/javascript";
    if (path.endsWith(".json")) return "application/json";
    if (path.endsWith(".png"))  return "image/png";
    if (path.endsWith(".jpg") || path.endsWith(".jpeg")) return "image/jpeg";
    if (path.endsWith(".gif"))  return "image/gif";
    if (path.endsWith(".svg"))  return "image/svg+xml";
    if (path.endsWith(".ico"))  return "image/x-icon";
    if (path.endsWith(".txt"))  return "text/plain";
    return "application/octet-stream";
}

void MaiAPI::handleStaticFile(AsyncWebServerRequest* request)
{
    String path = request->url();
    if (path == "/") path = "/index.html";

    if (path.indexOf("..") >= 0 || path.indexOf("/.") >= 0) {
        request->send(403, "text/plain", "Forbidden");
        return;
    }

    if (storage.sdReady() && SD.exists(path)) {
        AsyncWebServerResponse* response = request->beginResponse(SD, path, getContentType(path));
        bool app = path.endsWith(".html") || path.endsWith(".css") || path.endsWith(".js");
        response->addHeader("Cache-Control", app ? "no-cache" : "max-age=60");
        request->send(response);
        return;
    }

    if (path == "/index.html") {
        request->send(200, "text/html", FALLBACK_PAGE);
        return;
    }

    request->send(404, "text/plain", "File Not Found");
}


// =====================================================
// BEGIN
// =====================================================

void MaiAPI::begin()
{
    Serial.println();
    Serial.println("====================");
    Serial.println("WEB API INIT");
    Serial.println("====================");

#if MAI_LED_PIN >= 0
    pinMode(MAI_LED_PIN, OUTPUT);
    digitalWrite(MAI_LED_PIN, LOW);
#endif

    server = new AsyncWebServer(80);

    // ---- status / info ----
    server->on("/api/status",  HTTP_GET, handleStatus);
    server->on("/api/thumb",   HTTP_GET, handleThumb);
    server->on("/api/system",  HTTP_GET, handleSystem);
    server->on("/api/network", HTTP_GET, handleNetwork);
    server->on("/api/storage", HTTP_GET, handleStorage);

    // ---- files ----
    server->on("/api/files",  HTTP_GET, handleFiles);
    server->on("/api/delete", HTTP_GET | HTTP_POST | HTTP_DELETE, handleDelete);
    server->on("/api/rename", HTTP_GET | HTTP_POST, handleRename);

    // ---- screen ----
    server->on("/api/media/play",       HTTP_GET, handleMediaPlay);
    server->on("/api/media/stop",       HTTP_GET, handleMediaStop);
    server->on("/api/media/status",     HTTP_GET, handleMediaStatus);
    server->on("/api/slideshow/start",  HTTP_GET, handleSlideshowStart);
    server->on("/api/slideshow/stop",   HTTP_GET, handleMediaStop);

    // ---- device ----
    server->on("/api/led",     HTTP_GET, handleLed);
    server->on("/api/restart", HTTP_GET | HTTP_POST, handleRestart);

    // ---- audio ----
    server->on("/api/audio/play",   HTTP_GET, handleAudioPlay);
    server->on("/api/audio/stop",   HTTP_GET, handleAudioStop);
    server->on("/api/audio/volume", HTTP_GET, handleAudioVolume);
    server->on("/api/audio/status", HTTP_GET, handleAudioStatus);

    // ---- upload ----
    server->on("/upload", HTTP_GET, [](AsyncWebServerRequest* request) {
        request->redirect("/index.html");
    });

    server->on("/api/upload", HTTP_POST,
        [](AsyncWebServerRequest* request) {},      // answers are sent from the chunk handler
        handleUploadChunk
    );

#if MAI_OTA_ENABLE
    server->on("/api/ota", HTTP_POST,
        [](AsyncWebServerRequest* request) {},
        handleOTAUpload
    );
#endif
#if MAI_LIVE_ENABLE
    server->on("/api/live", HTTP_POST,
        [](AsyncWebServerRequest* request){},
        nullptr,
        handleLiveBody
    );
#endif

    // ---- static files (catch-all) ----
    server->onNotFound([this](AsyncWebServerRequest* request) {
        handleStaticFile(request);
    });

    server->begin();
    Serial.println("API READY");
}

void MaiAPI::handle() {}
