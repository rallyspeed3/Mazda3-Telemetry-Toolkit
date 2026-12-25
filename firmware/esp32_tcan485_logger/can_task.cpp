#include "can_task.h"
#include "gps_task.h"
#include "board_pins.h"
#include "driver/twai.h"
#include <SPI.h>
#include <SD.h>
#include <time.h>
#include <sys/time.h>

// Same 6 IDs as esp32_can_live.ino -- see docs/FINDINGS.md.
static const uint32_t TARGET_IDS[] = {0x201, 0x20F, 0x4B0, 0x231, 0x433, 0x082};
static const int NUM_IDS = sizeof(TARGET_IDS) / sizeof(TARGET_IDS[0]);
static const float KMH_TO_MPH = 0.621371f;
static const float LOG_RATE_HZ = 20.0f;   // matches tools/record_drive.py's default --rate

// Offset from UTC used ONLY for naming log files (the board's clock itself
// stays true UTC internally). Fixed, no DST auto-adjustment -- edit this if
// you're not in Central Standard Time, or flip it when CDT is in effect.
static const long LOCAL_TZ_OFFSET_SEC = -6 * 3600;   // CST (UTC-6)

static SPIClass sdSpi(HSPI);
static fs::FS& LogFS = SD;
static bool g_storageOk = false;

static bool is_target_id(uint32_t id) {
    for (int i = 0; i < NUM_IDS; i++) {
        if (TARGET_IDS[i] == id) return true;
    }
    return false;
}

// gear_raw -> gear lookup, same table as the original toolkit.
static int gear_from_raw(uint8_t raw, bool* known) {
    *known = true;
    switch (raw) {
        case 0x00: case 0x01: return 0;
        case 0x11: return 1;
        case 0x20: return 2;
        case 0x30: return 3;
        case 0x40: return 4;
        case 0x50: return 5;
        case 0x60: return 6;
        default: *known = false; return 0;
    }
}

// ---- shared state (written by the CAN task, read by the web server) ----
static portMUX_TYPE telemetryMux = portMUX_INITIALIZER_UNLOCKED;
static Telemetry g_telemetry;

static volatile bool g_recording = false;
static File g_logFile;
static String g_logName = "";
static volatile uint32_t g_logRows = 0;
static uint32_t g_nextLogId = 1;
static bool g_wallClockSet = false;

static const char* ACTIVE_MARKER_PATH = "/.active_log";

bool CANTask_StorageOk() { return g_storageOk; }

// ---- wall clock (set once per boot, by the GPS or a browser) ----
bool CANTask_SetWallClock(int year, int month, int day, int hour, int minute, int second) {
    if (g_wallClockSet) return false;   // first one wins for this boot
    if (year < 2000 || year > 2100) return false;

    struct tm t = {};
    t.tm_year = year - 1900;
    t.tm_mon = month - 1;
    t.tm_mday = day;
    t.tm_hour = hour;
    t.tm_min = minute;
    t.tm_sec = second;
    t.tm_isdst = -1;

    time_t epoch = mktime(&t);
    struct timeval tv = {epoch, 0};
    settimeofday(&tv, nullptr);

    g_wallClockSet = true;
    return true;
}

bool CANTask_HasWallClock() { return g_wallClockSet; }

// ---- filename handling ----
static bool isAllDigits(const String& s) {
    if (s.length() == 0) return false;
    for (size_t i = 0; i < s.length(); i++) {
        if (!isDigit(s[i])) return false;
    }
    return true;
}

static String makeLogName(uint32_t fallbackId) {
    if (g_wallClockSet) {
        time_t localNow = time(nullptr) + LOCAL_TZ_OFFSET_SEC;
        struct tm t;
        gmtime_r(&localNow, &t);   // offset already applied by hand above

        char base[40];
        // FAT doesn't allow ':' in filenames, so "HH:MM" is "HH.MM" here.
        strftime(base, sizeof(base), "/%m-%d-%Y-%I.%M%p", &t);

        char buf[48];
        snprintf(buf, sizeof(buf), "%s.csv", base);
        if (!LogFS.exists(buf)) return String(buf);

        // Same minute already taken (start/stop/start) -- "(2)", "(3)", ...
        for (int n = 2; n <= 99; n++) {
            snprintf(buf, sizeof(buf), "%s (%d).csv", base, n);
            if (!LogFS.exists(buf)) return String(buf);
        }
    }
    char buf[24];
    snprintf(buf, sizeof(buf), "/log_%05u.csv", (unsigned)fallbackId);
    return String(buf);
}

static void scanNextLogId() {
    uint32_t maxId = 0;
    File root = LogFS.open("/");
    if (!root) return;
    File f = root.openNextFile();
    while (f) {
        String name = f.name();
        if (name.startsWith("log_") && name.endsWith(".csv")) {
            String mid = name.substring(4, name.length() - 4);
            if (mid.length() == 5 && isAllDigits(mid)) {
                uint32_t id = (uint32_t)mid.toInt();
                if (id > maxId) maxId = id;
            }
        }
        f = root.openNextFile();
    }
    g_nextLogId = maxId + 1;
}

// ---- recording control (called from loop() -- web server + buttons) ----
String CANTask_StartRecording() {
    if (g_recording) return g_logName;
    if (!g_storageOk) return "";

    String name = makeLogName(g_nextLogId);
    File f = LogFS.open(name, FILE_WRITE);
    if (!f) return "";

    f.print("time,throttle,brake,steering_deg,speed,rpm,gear,gear_raw,"
            "wheel_fl,wheel_fr,wheel_rl,wheel_rr,gps_lat,gps_lon,gps_speed,gps_valid,"
            "gps_heading,gps_alt_ft,gps_sats,gps_hdop,utc\n");

    File marker = LogFS.open(ACTIVE_MARKER_PATH, FILE_WRITE);
    if (marker) {
        marker.print(name);
        marker.close();
    }

    g_logFile = f;
    g_logName = name;
    g_logRows = 0;
    g_nextLogId++;
    g_recording = true;
    return name;
}

void CANTask_StopRecording() {
    if (!g_recording) return;
    g_recording = false;
    g_logFile.flush();
    g_logFile.close();
    g_logName = "";
    LogFS.remove(ACTIVE_MARKER_PATH);
}

static void resumeRecordingIfAny() {
    if (!LogFS.exists(ACTIVE_MARKER_PATH)) return;

    File marker = LogFS.open(ACTIVE_MARKER_PATH, FILE_READ);
    if (!marker) return;
    String name = marker.readString();
    marker.close();
    name.trim();

    if (name.length() == 0 || !LogFS.exists(name)) {
        LogFS.remove(ACTIVE_MARKER_PATH);   // stale marker, nothing to resume
        return;
    }

    File f = LogFS.open(name, FILE_APPEND);
    if (!f) {
        LogFS.remove(ACTIVE_MARKER_PATH);
        return;
    }

    g_logFile = f;
    g_logName = name;
    g_logRows = 0;   // exact count unknown after resume -- only affects flush cadence and the UI's row counter
    g_recording = true;
    Serial.print("Resumed recording after reset: ");
    Serial.println(name);
}

bool CANTask_IsRecording() { return g_recording; }
String CANTask_CurrentLogName() { return g_recording ? g_logName : ""; }
uint32_t CANTask_CurrentLogRows() { return g_logRows; }

Telemetry CANTask_GetTelemetry() {
    Telemetry copy;
    portENTER_CRITICAL(&telemetryMux);
    copy = g_telemetry;
    portEXIT_CRITICAL(&telemetryMux);
    return copy;
}

// ---- the task itself ----
static void canTaskLoop(void* pvParameters) {
    int last_gear = 0;
    uint64_t t0_ms = 0;
    uint64_t next_tick_ms = 0;
    const uint32_t period_ms = (uint32_t)(1000.0f / LOG_RATE_HZ);
    bool was_recording = false;

    while (true) {
        twai_message_t msg;
        while (twai_receive(&msg, 0) == ESP_OK) {
            if (!is_target_id(msg.identifier)) continue;
            uint8_t* d = msg.data;

            portENTER_CRITICAL(&telemetryMux);
            switch (msg.identifier) {
                case 0x201:
                    if (msg.data_length_code >= 7) {
                        g_telemetry.rpm = (d[0] << 8) | d[1];
                        g_telemetry.throttle = d[6] / 255.0f * 100.0f;
                    }
                    break;
                case 0x20F:
                    if (msg.data_length_code >= 4) {
                        int32_t rawf = (d[0] << 8) | d[1];
                        g_telemetry.brake = rawf > 30000 ? (rawf - 30000) : 0;
                        int32_t raws = (d[2] << 8) | d[3];
                        g_telemetry.speed = (raws - 10000) / 100.0f * KMH_TO_MPH;
                    }
                    break;
                case 0x082:
                    if (msg.data_length_code >= 4) {
                        int16_t raw = (int16_t)((d[2] << 8) | d[3]);
                        g_telemetry.steering_deg = raw / 10.0f;
                    }
                    break;
                case 0x231:
                    if (msg.data_length_code >= 1) {
                        g_telemetry.gear_raw = d[0];
                        bool known;
                        int g = gear_from_raw(d[0], &known);
                        if (known) {
                            g_telemetry.gear = g;
                            last_gear = g;
                        } else {
                            g_telemetry.gear = last_gear;
                        }
                    }
                    break;
                case 0x433:
                    if (msg.data_length_code >= 4) {
                        g_telemetry.handbrake = d[3] & 0x01;
                        g_telemetry.reverse = d[3] & 0x02;
                    }
                    break;
                case 0x4B0:
                    if (msg.data_length_code >= 8) {
                        g_telemetry.wheel_fl = (((d[0] << 8) | d[1]) - 10000) / 100.0f * KMH_TO_MPH;
                        g_telemetry.wheel_fr = (((d[2] << 8) | d[3]) - 10000) / 100.0f * KMH_TO_MPH;
                        g_telemetry.wheel_rl = (((d[4] << 8) | d[5]) - 10000) / 100.0f * KMH_TO_MPH;
                        g_telemetry.wheel_rr = (((d[6] << 8) | d[7]) - 10000) / 100.0f * KMH_TO_MPH;
                    }
                    break;
            }
            g_telemetry.updates++;
            portEXIT_CRITICAL(&telemetryMux);
        }

        if (g_recording && !was_recording) {
            t0_ms = millis();
            next_tick_ms = t0_ms;
        }
        was_recording = g_recording;

        if (g_recording && millis() >= next_tick_ms) {
            Telemetry t = CANTask_GetTelemetry();
            GpsFix gps = GpsTask_GetFix();
            int display_gear = t.reverse ? -1 : t.gear;
            float row_time = (next_tick_ms - t0_ms) / 1000.0f;

            // ISO-8601 UTC with ms, e.g. 2026-12-21T19:05:03.250Z; blank until the GPS's first fix.
            char utc[32] = "";
            int64_t utcMs;
            if (GpsTask_UtcNowMs(&utcMs)) {
                time_t secs = (time_t)(utcMs / 1000);
                struct tm ut;
                gmtime_r(&secs, &ut);
                snprintf(utc, sizeof(utc), "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
                         ut.tm_year + 1900, ut.tm_mon + 1, ut.tm_mday,
                         ut.tm_hour, ut.tm_min, ut.tm_sec, (int)(utcMs % 1000));
            }

            char line[340];
            snprintf(line, sizeof(line),
                      "%.3f,%.1f,%u,%.1f,%.1f,%u,%d,0x%02X,%.1f,%.1f,%.1f,%.1f,%.6f,%.6f,%.1f,%d,"
                      "%.1f,%.1f,%d,%.2f,%s\n",
                      row_time, t.throttle, (unsigned)t.brake, t.steering_deg,
                      t.speed, (unsigned)t.rpm, display_gear, t.gear_raw,
                      t.wheel_fl, t.wheel_fr, t.wheel_rl, t.wheel_rr,
                      gps.lat, gps.lon, gps.speed_mph, gps.valid ? 1 : 0,
                      gps.heading_deg, gps.altitude_ft, gps.sats, gps.hdop, utc);
            g_logFile.print(line);
            g_logRows++;
            if (g_logRows % (uint32_t)LOG_RATE_HZ == 0) {
                g_logFile.flush();   // once a second -- bounds data loss on power loss
            }
            next_tick_ms += period_ms;
        }

        vTaskDelay(1);
    }
}

void CANTask_Init() {
    pinMode(PIN_BOOST_EN, OUTPUT);
    digitalWrite(PIN_BOOST_EN, HIGH);
    pinMode(PIN_CAN_SE, OUTPUT);
    digitalWrite(PIN_CAN_SE, LOW);

    sdSpi.begin(PIN_SD_SCLK, PIN_SD_MISO, PIN_SD_MOSI, PIN_SD_CS);
    g_storageOk = SD.begin(PIN_SD_CS, sdSpi);
    if (g_storageOk) {
        Serial.printf("SD card mounted: %llu MB\n", SD.cardSize() / (1024ULL * 1024ULL));
        scanNextLogId();
        resumeRecordingIfAny();
    } else {
        Serial.println("ERROR: no SD card (or it failed to mount) -- recording disabled. "
                       "Insert a FAT32 card and power-cycle.");
    }

    twai_general_config_t g_config =
        TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)PIN_CAN_TX, (gpio_num_t)PIN_CAN_RX, TWAI_MODE_NORMAL);
    twai_timing_config_t t_config = TWAI_TIMING_CONFIG_500KBITS();
    twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    if (twai_driver_install(&g_config, &t_config, &f_config) != ESP_OK) {
        Serial.println("ERROR: twai_driver_install failed");
        return;
    }
    if (twai_start() != ESP_OK) {
        Serial.println("ERROR: twai_start failed");
        return;
    }

    // 6KB stack: each CSV row is ~20 float-formatted fields plus a UTC timestamp.
    xTaskCreatePinnedToCore(canTaskLoop, "CANTask", 6144, NULL, 2, NULL, 0);
}
