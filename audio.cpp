#include "audio.h"
#include "config.h"

#if MAI_ENABLE_AUDIO
#include "storage.h"
#include <SD.h>
#include <SPI.h>
#include "soc/rtc_io_reg.h"

// ---------------------------------------------------------------
// Settings (can be overridden in config.h)
// ---------------------------------------------------------------

#ifndef AUDIO_DAC_PIN
#define AUDIO_DAC_PIN 25
#endif

#ifndef AUDIO_VOLUME_DEFAULT
#define AUDIO_VOLUME_DEFAULT 40
#endif

// 1 = write the DAC1 register directly inside the timer interrupt (fast,
//     DAC1 / GPIO25 only). 0 = call dacWrite() in the interrupt instead.
#ifndef AUDIO_FAST_DAC
#define AUDIO_FAST_DAC 1
#endif

#if AUDIO_FAST_DAC
static_assert(AUDIO_DAC_PIN == 25, "AUDIO_FAST_DAC only supports DAC1 (GPIO25)");
#endif

#define RB_SIZE       8192          // power of two (about 0.5 s at 16 kHz)
#define RB_MASK       (RB_SIZE - 1)
#define CHUNK_FRAMES  512
#define MIN_RATE      4000
#define MAX_RATE      48000
#define PATH_MAX_LEN  96

Audio audio;

// ---------------------------------------------------------------
// Shared state (ring buffer is touched by the ISR and loop())
// ---------------------------------------------------------------

static uint8_t           rb[RB_SIZE];
static volatile uint32_t rbHead = 0;        // written by loop()
static volatile uint32_t rbTail = 0;        // written by ISR
static volatile bool     playing = false;
static volatile uint32_t underrunCount = 0;
static volatile int      volScale = 0;      // 0..256

static hw_timer_t* timer = nullptr;

// ---------------------------------------------------------------
// WAV state (loop() context only)
// ---------------------------------------------------------------

static File     wavFile;
static uint16_t wavChannels = 1;
static uint16_t wavBits = 8;
static uint32_t wavRate = 16000;
static uint32_t dataRemaining = 0;
static uint32_t framesTotal = 0;
static uint32_t framesPushed = 0;
static bool     fileDone = true;
static uint8_t  raw[CHUNK_FRAMES * 4];      // up to 16-bit stereo frames
static char     curPath[PATH_MAX_LEN] = "";
static uint8_t  volumePercent = AUDIO_VOLUME_DEFAULT;

// Requests coming from other tasks
static char          pendingPath[PATH_MAX_LEN] = "";
static volatile bool pendingPlay = false;
static volatile bool pendingStop = false;


// ---------------------------------------------------------------
// ISR
// ---------------------------------------------------------------

static void IRAM_ATTR dacOut(uint8_t v)
{
#if AUDIO_FAST_DAC
    SET_PERI_REG_BITS(RTC_IO_PAD_DAC1_REG, RTC_IO_PDAC1_DAC, v, RTC_IO_PDAC1_DAC_S);
#else
    dacWrite(AUDIO_DAC_PIN, v);
#endif
}

static void IRAM_ATTR onAudioTimer()
{
    if (!playing) return;

    if (rbTail != rbHead)
    {
        int c = (((int)rb[rbTail] - 128) * volScale) >> 8;
        dacOut((uint8_t)(128 + c));
        rbTail = (rbTail + 1) & RB_MASK;
    }
    else
    {
        underrunCount = underrunCount + 1;  // buffer empty: hold last value
    }
}


// ---------------------------------------------------------------
// Timer helpers (arduino-esp32 2.x and 3.x APIs)
// ---------------------------------------------------------------

static void startTimer(uint32_t rate)
{
    const uint32_t tickHz = 8000000UL;
    const uint32_t period = tickHz / rate;

#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    if (!timer)
    {
        timer = timerBegin(tickHz);
        timerAttachInterrupt(timer, &onAudioTimer);
    }
    timerAlarm(timer, period, true, 0);
    timerStart(timer);
#else
    if (!timer)
    {
        timer = timerBegin(0, 10, true);    // 80 MHz / 10 = 8 MHz
        timerAttachInterrupt(timer, &onAudioTimer, true);
    }
    timerAlarmWrite(timer, period, true);
    timerAlarmEnable(timer);
#endif
}

static void stopTimer()
{
    if (!timer) return;

#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    timerStop(timer);
#else
    timerAlarmDisable(timer);
#endif
}


// ---------------------------------------------------------------
// Ring buffer helpers
// ---------------------------------------------------------------

static inline uint32_t rbFree()
{
    return (rbTail - rbHead - 1) & RB_MASK;
}

static inline uint32_t rbUsed()
{
    return (rbHead - rbTail) & RB_MASK;
}

static inline void rbPush(uint8_t v)
{
    rb[rbHead] = v;
    rbHead = (rbHead + 1) & RB_MASK;
}


// ---------------------------------------------------------------
// WAV parsing
// ---------------------------------------------------------------

static uint32_t readLE32(File &f)
{
    uint8_t b[4];
    if (f.read(b, 4) != 4) return 0;
    return b[0] | (b[1] << 8) | (b[2] << 16) | ((uint32_t)b[3] << 24);
}

static uint16_t readLE16(File &f)
{
    uint8_t b[2];
    if (f.read(b, 2) != 2) return 0;
    return b[0] | (b[1] << 8);
}

// Parses the header and leaves the file positioned at the first audio byte.
static bool openWav(const char* path)
{
    wavFile = SD.open(path, FILE_READ);
    if (!wavFile)
    {
        Serial.print("AUDIO: cannot open ");
        Serial.println(path);
        return false;
    }

    char id[4];

    if (wavFile.read((uint8_t*)id, 4) != 4 || memcmp(id, "RIFF", 4) != 0)
    {
        Serial.println("AUDIO: not a RIFF file");
        wavFile.close();
        return false;
    }

    readLE32(wavFile);                                  // riff size

    if (wavFile.read((uint8_t*)id, 4) != 4 || memcmp(id, "WAVE", 4) != 0)
    {
        Serial.println("AUDIO: not a WAVE file");
        wavFile.close();
        return false;
    }

    bool gotFmt = false;

    while (wavFile.available())
    {
        if (wavFile.read((uint8_t*)id, 4) != 4) break;

        uint32_t size = readLE32(wavFile);
        uint32_t next = wavFile.position() + size + (size & 1);  // word-aligned

        if (memcmp(id, "fmt ", 4) == 0)
        {
            uint16_t format = readLE16(wavFile);
            wavChannels     = readLE16(wavFile);
            wavRate         = readLE32(wavFile);
            readLE32(wavFile);                          // byte rate
            readLE16(wavFile);                          // block align
            wavBits         = readLE16(wavFile);

            if (format != 1 || (wavBits != 8 && wavBits != 16) ||
                wavChannels < 1 || wavChannels > 2)
            {
                Serial.println("AUDIO: need PCM, 8/16-bit, mono/stereo");
                wavFile.close();
                return false;
            }

            if (wavRate < MIN_RATE || wavRate > MAX_RATE)
            {
                Serial.println("AUDIO: sample rate out of range");
                wavFile.close();
                return false;
            }

            gotFmt = true;
        }
        else if (memcmp(id, "data", 4) == 0)
        {
            if (!gotFmt)
            {
                Serial.println("AUDIO: data chunk before fmt chunk");
                wavFile.close();
                return false;
            }

            uint32_t left = wavFile.size() - wavFile.position();
            dataRemaining = (size == 0 || size > left) ? left : size;
            return true;
        }

        wavFile.seek(next);
    }

    Serial.println("AUDIO: no data chunk found");
    wavFile.close();
    return false;
}


// Convert raw frames to 8-bit mono and push them into the ring buffer.
static void refill()
{
    const uint8_t bytesPerFrame = wavChannels * (wavBits / 8);

    while (!fileDone && rbFree() >= CHUNK_FRAMES)
    {
        uint32_t want = CHUNK_FRAMES * bytesPerFrame;
        if (want > dataRemaining) want = dataRemaining;
        want -= want % bytesPerFrame;

        if (want == 0) { fileDone = true; break; }

        int n = wavFile.read(raw, want);
        if (n < bytesPerFrame) { fileDone = true; break; }

        int frames = n / bytesPerFrame;

        for (int i = 0; i < frames; i++)
        {
            const uint8_t* p = raw + i * bytesPerFrame;
            int u8;

            if (wavBits == 8)
            {
                u8 = (wavChannels == 1) ? p[0] : (p[0] + p[1]) / 2;
            }
            else
            {
                int32_t s = (int16_t)(p[0] | (p[1] << 8));

                if (wavChannels == 2)
                {
                    int32_t r = (int16_t)(p[2] | (p[3] << 8));
                    s = (s + r) / 2;
                }

                u8 = (s >> 8) + 128;
            }

            rbPush((uint8_t)u8);
        }

        framesPushed  += frames;
        dataRemaining -= n;

        if (dataRemaining < bytesPerFrame) fileDone = true;
    }
}


// ---------------------------------------------------------------
// Public API
// ---------------------------------------------------------------

Audio::Audio() {}

void Audio::begin()
{
    Serial.println();
    Serial.println("====================");
    Serial.println("AUDIO");
    Serial.println("====================");

    dacWrite(AUDIO_DAC_PIN, 128);               // enables the DAC pad, silence
    setVolume(volumePercent);

    Serial.print("DAC pin: ");
    Serial.println(AUDIO_DAC_PIN);
    Serial.println("AUDIO READY");
}

void Audio::setVolume(uint8_t percent)
{
    if (percent > 100) percent = 100;
    volumePercent = percent;
    volScale = (percent * 256) / 100;
}

uint8_t Audio::volume()
{
    return volumePercent;
}

bool Audio::isPlaying()
{
    return playing;
}

uint32_t Audio::underruns()
{
    return underrunCount;
}

uint32_t Audio::sampleRate()
{
    return playing ? wavRate : 0;
}

const char* Audio::currentPath()
{
    return curPath;
}

const char* Audio::currentName()
{
    const char* slash = strrchr(curPath, '/');
    return slash ? slash + 1 : curPath;
}

uint8_t Audio::progress()
{
    if (!playing || framesTotal == 0) return 0;

    uint32_t played = framesPushed;
    uint32_t buffered = rbUsed();
    played = (played > buffered) ? (played - buffered) : 0;

    uint64_t pct = (uint64_t)played * 100 / framesTotal;
    return (pct > 100) ? 100 : (uint8_t)pct;
}

bool Audio::play(const char* path)
{
    if (!storage.sdReady())
    {
        Serial.println("AUDIO: SD not ready");
        return false;
    }

    if (playing) stop();

    if (!openWav(path)) return false;

    strncpy(curPath, path, PATH_MAX_LEN - 1);
    curPath[PATH_MAX_LEN - 1] = '\0';

    const uint8_t bytesPerFrame = wavChannels * (wavBits / 8);
    framesTotal  = dataRemaining / bytesPerFrame;
    framesPushed = 0;

    rbHead = 0;
    rbTail = 0;
    underrunCount = 0;
    fileDone = false;

    Serial.print("AUDIO PLAY: ");
    Serial.println(curPath);
    Serial.print("  rate=");     Serial.print(wavRate);
    Serial.print(" bits=");      Serial.print(wavBits);
    Serial.print(" channels="); Serial.print(wavChannels);
    Serial.print(" bytes=");     Serial.println(dataRemaining);

    refill();                                   // prefill before the timer starts
    startTimer(wavRate);
    playing = true;
    return true;
}

void Audio::stop()
{
    if (!playing && !wavFile) return;

    playing = false;
    stopTimer();
    dacWrite(AUDIO_DAC_PIN, 128);               // silence

    if (wavFile) wavFile.close();
    fileDone = true;

    Serial.print("AUDIO STOP, underruns=");
    Serial.println((unsigned long)underrunCount);
}

void Audio::requestPlay(const char* path)
{
    strncpy(pendingPath, path, PATH_MAX_LEN - 1);
    pendingPath[PATH_MAX_LEN - 1] = '\0';
    pendingStop = false;
    pendingPlay = true;
}

void Audio::requestStop()
{
    pendingPlay = false;
    pendingStop = true;
}

void Audio::update()
{
    if (pendingStop)
    {
        pendingStop = false;
        stop();
    }

    if (pendingPlay)
    {
        pendingPlay = false;
        play(pendingPath);
    }

    if (!playing) return;

    refill();

    if (fileDone && rbTail == rbHead)
    {
        stop();                                 // track finished
    }
}

#endif  // MAI_ENABLE_AUDIO
