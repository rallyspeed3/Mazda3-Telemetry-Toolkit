// esp32_tcan485_logger.ino -- the esp32_web_logger feature set ported to
// the LILYGO T-CAN485: CAN + GPS logging to a microSD card, with a WiFi
// web UI for live telemetry and log management, plus a physical
// start/stop button and an RGB status LED so you don't need a phone in the
// car to record.
//
// Board settings (Arduino IDE / arduino-cli):
//   Board: "ESP32 Dev Module" (esp32:esp32:esp32)
//   Partition Scheme: "Huge APP (3MB No OTA/1MB SPIFFS)"
// No "USB CDC On Boot" setting here -- unlike the ESP32-S3 boards, this
// one has a separate CH9102 USB-serial chip.
//
// If an upload fails to connect, pull the SD card out while flashing: the
// card's MISO line is on IO2, a boot strapping pin.
//
// Wiring: see board_pins.h and docs/HARDWARE_SETUP.md.
//
// Recording:
//   - Latching switch between IO33 and GND: flip it on to record, off to
//     stop. Its position wins at boot too, so a power blip mid-drive with
//     the switch on resumes the same log. Set RECORD_SWITCH_INSTALLED to
//     false if you don't wire one (IO33 would otherwise read as "off").
//   - BOOT button toggles recording, and the web UI at http://192.168.4.1/
//     (on the WiFi network below) has start/stop too. Whichever control
//     changed most recently wins.
//   - Switch off keeps recording 10 more seconds (like a GoPro's trigger
//     tail); flipping back on within that keeps the same log going.
//   - LED: solid blue = idle, no GPS fix; solid green = idle, GPS fix;
//     blinking red = recording; blinking yellow = switch off, finishing the
//     10s tail; fast-flashing red = no SD card.
#include <WiFi.h>
#include <WebServer.h>
#include <SD.h>
#include <time.h>
#include "board_pins.h"
#include "can_task.h"
#include "gps_task.h"
#include "web_ui.h"

// Same network as the ESP32-S3 logger -- only power one of the two boards
// at a time. WPA2 passwords need 8+ chars.
static const char* AP_SSID = "Mazda3-Telemetry";
static const char* AP_PASS = "mazda3can";

static const uint8_t LED_BRIGHTNESS = 40;   // 0-255; kept low so it isn't blinding in the car at night

static const bool RECORD_SWITCH_INSTALLED = true;
static const uint32_t SWITCH_DEBOUNCE_MS = 20;   // must read steady this long before it counts
static const uint32_t BUTTON_DEBOUNCE_MS = 50;

// After the switch turns off, keep recording this long before stopping --
// matches a GoPro that keeps rolling ~10s after its trigger releases, so
// the log covers the whole clip. Flipping back on within it continues the
// same log.
static const uint32_t SWITCH_OFF_TAIL_MS = 10000;

static bool stopPending = false;
static uint32_t stopAtMs = 0;

WebServer server(80);

// ---- small helpers ----

// Keeps filenames sane: no path traversal, always ends in .csv, always has
// the leading '/'. Returns "" if the input can't be made safe.
static String sanitizeLogName(String name) {
    name.trim();
    if (!name.startsWith("/")) name = "/" + name;
    if (name.indexOf("..") >= 0) return "";
    if (name.lastIndexOf('/') != 0) return "";
    if (!name.endsWith(".csv")) name += ".csv";
    if (name.length() <= 5) return "";
    return name;
}

static void sendJsonError(const char* msg) {
    server.send(400, "application/json", String("{\"ok\":false,\"error\":\"") + msg + "\"}");
}

static void toggleRecording(const char* source) {
    stopPending = false;   // an explicit start/stop overrides a switch-off countdown
    if (CANTask_IsRecording()) {
        CANTask_StopRecording();
        Serial.printf("Recording stopped (%s)\n", source);
    } else {
        String name = CANTask_StartRecording();
        if (name == "") Serial.printf("Couldn't start recording (%s) -- no SD card?\n", source);
        else Serial.printf("Recording started (%s): %s\n", source, name.c_str());
    }
}

// ---- route handlers ----

void handleRoot() {
    server.send_P(200, "text/html", INDEX_HTML);
}

void handleLive() {
    Telemetry t = CANTask_GetTelemetry();
    GpsFix gps = GpsTask_GetFix();
    bool recording = CANTask_IsRecording();
    String logName = CANTask_CurrentLogName();
    logName.replace("/", "");

    char buf[640];
    snprintf(buf, sizeof(buf),
        "{\"recording\":%s,\"log_name\":\"%s\",\"log_rows\":%u,\"sd_ok\":%s,"
        "\"rpm\":%u,\"throttle\":%.1f,\"brake\":%u,\"speed\":%.1f,"
        "\"steering\":%.1f,\"gear\":%d,\"reverse\":%s,\"handbrake\":%s,"
        "\"wheel_fl\":%.1f,\"wheel_fr\":%.1f,\"wheel_rl\":%.1f,\"wheel_rr\":%.1f,"
        "\"gps_valid\":%s,\"gps_lat\":%.6f,\"gps_lon\":%.6f,\"gps_speed\":%.1f,"
        "\"gps_heading\":%.1f,\"gps_alt_ft\":%.1f,\"gps_sats\":%d,\"gps_hdop\":%.2f,"
        "\"gps_sentences\":%u,\"updates\":%u}",
        recording ? "true" : "false", logName.c_str(), (unsigned)CANTask_CurrentLogRows(),
        CANTask_StorageOk() ? "true" : "false",
        (unsigned)t.rpm, t.throttle, (unsigned)t.brake, t.speed,
        t.steering_deg, t.gear, t.reverse ? "true" : "false", t.handbrake ? "true" : "false",
        t.wheel_fl, t.wheel_fr, t.wheel_rl, t.wheel_rr,
        gps.valid ? "true" : "false", gps.lat, gps.lon, gps.speed_mph,
        gps.heading_deg, gps.altitude_ft, gps.sats, gps.hdop,
        (unsigned)gps.sentences, (unsigned)t.updates);

    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", buf);
}

void handleLogsList() {
    String json = "[";
    File root = SD.open("/");
    if (root) {
        File f = root.openNextFile();
        bool first = true;
        while (f) {
            String name = f.name();
            if (!f.isDirectory() && name.endsWith(".csv")) {
                if (!first) json += ",";
                first = false;
                json += "{\"name\":\"" + name + "\",\"size\":" + String(f.size()) + "}";
            }
            f = root.openNextFile();
        }
    }
    json += "]";
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", json);
}

void handleRecordStart() {
    stopPending = false;
    if (!CANTask_StorageOk()) {
        sendJsonError("no SD card -- insert one and power-cycle the board");
        return;
    }
    String name = CANTask_StartRecording();
    if (name == "") {
        sendJsonError("couldn't open a new log file on the SD card (full or write-protected?)");
        return;
    }
    name.replace("/", "");
    server.send(200, "application/json", "{\"ok\":true,\"name\":\"" + name + "\"}");
}

void handleRecordStop() {
    stopPending = false;
    CANTask_StopRecording();
    server.send(200, "application/json", "{\"ok\":true}");
}

// The web page sends the browser's clock as epoch milliseconds (always UTC).
// First caller this boot (GPS or browser) wins.
void handleSetTime() {
    if (!server.hasArg("epoch_ms")) {
        sendJsonError("missing epoch_ms");
        return;
    }
    time_t epochSec = (time_t)(server.arg("epoch_ms").toDouble() / 1000.0);
    struct tm t;
    gmtime_r(&epochSec, &t);
    bool applied = CANTask_SetWallClock(
        t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
    server.send(200, "application/json",
                String("{\"ok\":true,\"applied\":") + (applied ? "true" : "false") + "}");
}

void handleLogsRename() {
    if (!server.hasArg("name") || !server.hasArg("new")) {
        sendJsonError("missing name or new");
        return;
    }
    String oldName = sanitizeLogName(server.arg("name"));
    String newName = sanitizeLogName(server.arg("new"));
    if (oldName == "" || newName == "") {
        sendJsonError("invalid filename");
        return;
    }
    if (CANTask_IsRecording() && oldName == CANTask_CurrentLogName()) {
        sendJsonError("can't rename the log that's currently recording -- stop first");
        return;
    }
    if (!SD.exists(oldName)) {
        sendJsonError("file not found");
        return;
    }
    if (SD.exists(newName)) {
        sendJsonError("a file with that name already exists");
        return;
    }
    if (!SD.rename(oldName, newName)) {
        sendJsonError("rename failed");
        return;
    }
    server.send(200, "application/json", "{\"ok\":true}");
}

void handleLogsDelete() {
    if (!server.hasArg("name")) {
        sendJsonError("missing name");
        return;
    }
    String name = sanitizeLogName(server.arg("name"));
    if (name == "") {
        sendJsonError("invalid filename");
        return;
    }
    if (CANTask_IsRecording() && name == CANTask_CurrentLogName()) {
        sendJsonError("can't delete the log that's currently recording -- stop first");
        return;
    }
    if (!SD.exists(name)) {
        sendJsonError("file not found");
        return;
    }
    if (!SD.remove(name)) {
        sendJsonError("delete failed");
        return;
    }
    server.send(200, "application/json", "{\"ok\":true}");
}

void handleLogsDownload() {
    if (!server.hasArg("name")) {
        server.send(400, "text/plain", "missing name");
        return;
    }
    String name = sanitizeLogName(server.arg("name"));
    if (name == "" || !SD.exists(name)) {
        server.send(404, "text/plain", "not found");
        return;
    }
    File f = SD.open(name, FILE_READ);
    String downloadName = name.substring(1);
    server.sendHeader("Content-Disposition", "attachment; filename=\"" + downloadName + "\"");
    server.streamFile(f, "text/csv");
    f.close();
}

void handleNotFound() {
    server.send(404, "text/plain", "not found");
}

// ---- record switch, BOOT button, status LED ----

// A pin only counts as having changed once it has read the same level for
// settleMs straight -- contact bounce never holds a level that long, on
// press or release. `stable` starts unknown (-1), so the first settled
// reading after boot reports as a change.
struct Debounced {
    uint8_t pin;
    uint32_t settleMs;
    int stable = -1;
    int last = -1;
    uint32_t edgeMs = 0;

    Debounced(uint8_t p, uint32_t ms) : pin(p), settleMs(ms) {}

    bool update() {   // true when `stable` just changed
        int reading = digitalRead(pin);
        uint32_t now = millis();
        if (reading != last) {
            last = reading;
            edgeMs = now;
            return false;
        }
        if (now - edgeMs < settleMs || reading == stable) return false;
        stable = reading;
        return true;
    }
};

static Debounced recSwitch(PIN_REC_SWITCH, SWITCH_DEBOUNCE_MS);
static Debounced bootButton(PIN_BTN_BOOT, BUTTON_DEBOUNCE_MS);

// Level-following: recording is made to match the switch whenever its
// settled position changes -- including the first settled reading after
// boot. Turning off starts a SWITCH_OFF_TAIL_MS countdown instead of an
// immediate stop, except at boot (that's syncing to a switch that was
// already off, e.g. closing a log resumed after a power loss). The web UI
// or BOOT can still override until it's next flipped.
static void pollRecordSwitch() {
    if (!RECORD_SWITCH_INSTALLED) return;

    if (stopPending && (int32_t)(millis() - stopAtMs) >= 0) {
        stopPending = false;
        CANTask_StopRecording();
        Serial.println("Recording stopped (switch, after tail)");
    }

    bool atBoot = (recSwitch.stable == -1);
    if (!recSwitch.update()) return;
    bool switchOn = (recSwitch.stable == LOW);

    if (switchOn) {
        if (stopPending) {
            stopPending = false;
            Serial.println("Switch back on -- continuing the same log");
        } else if (!CANTask_IsRecording()) {
            toggleRecording("switch");
        }
    } else if (CANTask_IsRecording()) {
        if (atBoot) {
            toggleRecording("switch");
        } else {
            stopPending = true;
            stopAtMs = millis() + SWITCH_OFF_TAIL_MS;
            Serial.printf("Switch off -- recording %u more seconds\n",
                          (unsigned)(SWITCH_OFF_TAIL_MS / 1000));
        }
    }
}

// BOOT (IO0) pulls to GND when pressed; toggles on each settled press.
static void pollBootButton() {
    if (bootButton.update() && bootButton.stable == LOW) toggleRecording("button");
}

static void updateLed() {
    static uint32_t lastColor = 0xFFFFFFFF;
    const uint8_t b = LED_BRIGHTNESS;
    uint32_t now = millis();
    uint8_t r = 0, g = 0, bl = 0;

    if (!CANTask_StorageOk()) {
        if ((now / 150) % 2) r = b;                  // fast red flash: no SD card
    } else if (stopPending) {
        if ((now / 250) % 2) { r = b; g = b; }       // yellow blink: switch off, finishing the tail
    } else if (CANTask_IsRecording()) {
        if ((now / 500) % 2) r = b;                  // 1Hz red blink: recording
    } else if (GpsTask_GetFix().valid) {
        g = b;                                       // green: idle, GPS fix
    } else {
        bl = b;                                      // blue: idle, waiting for GPS
    }

    uint32_t color = ((uint32_t)r << 16) | ((uint32_t)g << 8) | bl;
    if (color != lastColor) {                        // only touch the LED when it changes
        rgbLedWrite(PIN_RGB_LED, r, g, bl);
        lastColor = color;
    }
}

void setup() {
    Serial.begin(115200);
    delay(300);

    pinMode(PIN_BTN_BOOT, INPUT_PULLUP);
    pinMode(PIN_REC_SWITCH, INPUT_PULLUP);

    CANTask_Init();
    GpsTask_Init();

    WiFi.mode(WIFI_AP);
    WiFi.setSleep(false);
    if (!WiFi.softAP(AP_SSID, AP_PASS)) {
        Serial.println("ERROR: WiFi.softAP() failed -- the AP won't be visible. "
                        "Try a power cycle (not just the reset button).");
    }
    Serial.print("AP started. Connect to WiFi \"");
    Serial.print(AP_SSID);
    Serial.print("\", then open http://");
    Serial.println(WiFi.softAPIP());

    server.on("/", handleRoot);
    server.on("/api/live", handleLive);
    server.on("/api/logs", handleLogsList);
    server.on("/api/record/start", HTTP_POST, handleRecordStart);
    server.on("/api/record/stop", HTTP_POST, handleRecordStop);
    server.on("/api/set_time", HTTP_POST, handleSetTime);
    server.on("/api/logs/rename", HTTP_POST, handleLogsRename);
    server.on("/api/logs/delete", HTTP_POST, handleLogsDelete);
    server.on("/api/logs/download", HTTP_GET, handleLogsDownload);
    server.onNotFound(handleNotFound);
    server.begin();

    Serial.println("Web server ready. Flip the record switch (IO33) or press BOOT to record.");
}

// Every 10s on USB serial: whether GPS data is arriving at all, separately
// from whether it has a fix -- "no data" is a wiring problem, "no fix" just
// means it can't see the sky yet.
static void printGpsStatus() {
    static uint32_t lastPrintMs = 0;
    static uint32_t lastSentences = 0;
    uint32_t now = millis();
    if (now - lastPrintMs < 10000) return;
    lastPrintMs = now;

    GpsFix gps = GpsTask_GetFix();
    uint32_t fresh = gps.sentences - lastSentences;
    lastSentences = gps.sentences;
    if (fresh == 0) {
        Serial.println("GPS: no data -- check the GPS TX -> IO34 wire and power");
    } else if (!gps.valid) {
        Serial.printf("GPS: receiving (%u messages in 10s), no fix yet, %d sats -- needs a view of the sky\n",
                      (unsigned)fresh, gps.sats);
    } else {
        Serial.printf("GPS: fix %.6f, %.6f, heading %.1f, alt %.0f ft, %d sats, HDOP %.2f, UTC %02d:%02d:%02d\n",
                      gps.lat, gps.lon, gps.heading_deg, gps.altitude_ft, gps.sats, gps.hdop,
                      gps.hour, gps.minute, gps.second);
    }
}

void loop() {
    server.handleClient();
    pollRecordSwitch();
    pollBootButton();
    updateLed();
    printGpsStatus();
}
