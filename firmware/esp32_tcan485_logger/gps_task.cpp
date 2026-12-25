#include "gps_task.h"
#include "can_task.h"
#include "board_pins.h"

static const uint32_t GPS_BAUD = 9600;
static const float KNOTS_TO_MPH = 1.15078f;
static const float METERS_TO_FEET = 3.28084f;

static HardwareSerial GpsSerial(2);   // UART2 -- UART0 is the USB console (CH9102)

static portMUX_TYPE gpsMux = portMUX_INITIALIZER_UNLOCKED;
static GpsFix g_fix;

// UTC anchor: the latest fix's UTC (epoch ms) and millis() when it arrived.
static bool g_haveUtcAnchor = false;
static int64_t g_anchorUtcMs = 0;
static uint32_t g_anchorMillis = 0;

bool GpsTask_UtcNowMs(int64_t* utcMs) {
    portENTER_CRITICAL(&gpsMux);
    bool have = g_haveUtcAnchor;
    int64_t base = g_anchorUtcMs;
    uint32_t at = g_anchorMillis;
    portEXIT_CRITICAL(&gpsMux);
    if (!have) return false;
    *utcMs = base + (int64_t)(uint32_t)(millis() - at);
    return true;
}

GpsFix GpsTask_GetFix() {
    GpsFix copy;
    portENTER_CRITICAL(&gpsMux);
    copy = g_fix;
    portEXIT_CRITICAL(&gpsMux);
    return copy;
}

// NMEA sentences are comma-separated; this pulls out field `idx` (0 = the
// "$GNRMC" header itself). Fine for every field we read here even with the
// trailing "*checksum" still attached, since none of them are the last field.
static String nmeaField(const String& line, int idx) {
    int start = 0;
    int field = 0;
    while (field < idx) {
        int comma = line.indexOf(',', start);
        if (comma < 0) return "";
        start = comma + 1;
        field++;
    }
    int end = line.indexOf(',', start);
    if (end < 0) end = line.length();
    return line.substring(start, end);
}

// "ddmm.mmmm" (lat) or "dddmm.mmmm" (lon) -> unsigned decimal degrees.
// Sign (N/S, E/W) is applied by the caller.
static double nmeaToDecimalDegrees(const String& raw, bool isLon) {
    if (raw.length() == 0) return 0;
    int degDigits = isLon ? 3 : 2;
    double deg = raw.substring(0, degDigits).toDouble();
    double minutes = raw.substring(degDigits).toDouble();
    return deg + minutes / 60.0;
}

static bool checksumOk(const String& line) {
    int star = line.lastIndexOf('*');
    if (star < 1 || line.charAt(0) != '$' || star + 2 >= (int)line.length()) return false;
    uint8_t sum = 0;
    for (int i = 1; i < star; i++) sum ^= (uint8_t)line.charAt(i);
    uint8_t expected = (uint8_t)strtol(line.substring(star + 1, star + 3).c_str(), nullptr, 16);
    return sum == expected;
}

// $G?RMC,hhmmss.ss,A,ddmm.mmmm,N,dddmm.mmmm,W,speed_kt,course,ddmmyy,...*CS
// The talker ID varies (GN/GP/GL/...) depending on which constellations the
// fix is using, so the caller matches on the trailing "RMC" rather than a
// fixed 5-character header.
static void parseRMC(const String& line) {
    String status = nmeaField(line, 2);
    if (status != "A") {
        portENTER_CRITICAL(&gpsMux);
        g_fix.valid = false;
        portEXIT_CRITICAL(&gpsMux);
        return;
    }

    String timeStr = nmeaField(line, 1);
    String latStr = nmeaField(line, 3);
    String nsStr = nmeaField(line, 4);
    String lonStr = nmeaField(line, 5);
    String ewStr = nmeaField(line, 6);
    String speedStr = nmeaField(line, 7);
    String courseStr = nmeaField(line, 8);
    String dateStr = nmeaField(line, 9);

    if (timeStr.length() < 6 || dateStr.length() < 6) return;   // malformed -- skip rather than log garbage

    double lat = nmeaToDecimalDegrees(latStr, false);
    if (nsStr == "S") lat = -lat;
    double lon = nmeaToDecimalDegrees(lonStr, true);
    if (ewStr == "W") lon = -lon;

    // Fix time as epoch ms. mktime() treats struct tm as UTC here because the
    // ESP32's TZ is never set (same assumption as CANTask_SetWallClock()).
    struct tm ft = {};
    ft.tm_year = 2000 + dateStr.substring(4, 6).toInt() - 1900;
    ft.tm_mon  = dateStr.substring(2, 4).toInt() - 1;
    ft.tm_mday = dateStr.substring(0, 2).toInt();
    ft.tm_hour = timeStr.substring(0, 2).toInt();
    ft.tm_min  = timeStr.substring(2, 4).toInt();
    ft.tm_sec  = timeStr.substring(4, 6).toInt();
    int fracMs = 0;
    int dot = timeStr.indexOf('.');
    if (dot >= 0) fracMs = (int)lround(("0" + timeStr.substring(dot)).toDouble() * 1000.0);
    int64_t fixUtcMs = (int64_t)mktime(&ft) * 1000 + fracMs;
    uint32_t arrivedMs = millis();

    portENTER_CRITICAL(&gpsMux);
    g_haveUtcAnchor = true;
    g_anchorUtcMs = fixUtcMs;
    g_anchorMillis = arrivedMs;
    g_fix.valid = true;
    g_fix.lat = lat;
    g_fix.lon = lon;
    g_fix.speed_mph = speedStr.toFloat() * KNOTS_TO_MPH;
    if (courseStr.length() > 0) g_fix.heading_deg = courseStr.toFloat();
    g_fix.hour   = timeStr.substring(0, 2).toInt();
    g_fix.minute = timeStr.substring(2, 4).toInt();
    g_fix.second = timeStr.substring(4, 6).toInt();
    g_fix.day   = dateStr.substring(0, 2).toInt();
    g_fix.month = dateStr.substring(2, 4).toInt();
    g_fix.year  = 2000 + dateStr.substring(4, 6).toInt();   // NMEA only gives a 2-digit year
    g_fix.updates++;
    portEXIT_CRITICAL(&gpsMux);

    // First valid fix of the boot sets the board's wall clock, same as a
    // browser loading the web UI would -- except this needs no client
    // connected at all. CANTask_SetWallClock() itself is a no-op once
    // something has already set it, so calling it on every fix is harmless.
    CANTask_SetWallClock(g_fix.year, g_fix.month, g_fix.day, g_fix.hour, g_fix.minute, g_fix.second);
}

// $G?GGA,hhmmss.ss,lat,N,lon,W,quality,numSats,HDOP,altitude,M,geoidSep,M,...*CS
// Satellite count and HDOP are reported even before a fix (they show how
// close it is to getting one); altitude only means something once quality > 0.
static void parseGGA(const String& line) {
    int quality = nmeaField(line, 6).toInt();
    int sats = nmeaField(line, 7).toInt();
    float hdop = nmeaField(line, 8).toFloat();
    String altStr = nmeaField(line, 9);

    portENTER_CRITICAL(&gpsMux);
    g_fix.sats = sats;
    g_fix.hdop = hdop;
    if (quality > 0 && altStr.length() > 0) g_fix.altitude_ft = altStr.toFloat() * METERS_TO_FEET;
    portEXIT_CRITICAL(&gpsMux);
}

// ---- reading: every byte from the GPS goes through pumpGps() ----

static String g_line;
static uint32_t g_validSinceMark = 0;   // checksum-valid sentences since listenFor() last reset it
static uint32_t g_rmcSinceMark = 0;

static void handleLine(String& line) {
    line.trim();
    if (line.length() <= 6 || line.charAt(0) != '$' || !checksumOk(line)) return;

    portENTER_CRITICAL(&gpsMux);
    g_fix.sentences++;
    portEXIT_CRITICAL(&gpsMux);
    g_validSinceMark++;

    String type = line.substring(3, 6);
    if (type == "RMC") {
        g_rmcSinceMark++;
        parseRMC(line);
    } else if (type == "GGA") {
        parseGGA(line);
    }
}

static void pumpGps() {
    while (GpsSerial.available()) {
        char c = (char)GpsSerial.read();
        if (c == '\n') {
            handleLine(g_line);
            g_line = "";
        } else if (c != '\r') {
            if (g_line.length() < 90) g_line += c;   // drop absurdly long garbage instead of growing forever
        }
    }
}

// Reads (and decodes) GPS data for windowMs; returns how many valid NMEA
// sentences arrived. At the wrong baud rate everything fails its checksum,
// so a nonzero count means this baud rate is the GPS's.
static uint32_t listenFor(uint32_t windowMs, uint32_t* rmcCount = nullptr) {
    g_validSinceMark = 0;
    g_rmcSinceMark = 0;
    g_line = "";
    uint32_t start = millis();
    while (millis() - start < windowMs) {
        pumpGps();
        vTaskDelay(1);
    }
    if (rmcCount) *rmcCount = g_rmcSinceMark;
    return g_validSinceMark;
}

// ---- configuration: u-blox UBX commands over the board's TX -> GPS RX ----
//
// The GN-880's NMEA output (GN-talker RMC/GGA plus GP/GL GSV) matches a
// u-blox M8, which takes these UBX binary commands. Settings live in the
// GPS's RAM (kept briefly by its backup cap) and are re-sent every boot.

static const uint32_t GPS_FAST_BAUD = 115200;   // 9600 can't carry 10 updates/sec
static const uint16_t GPS_RATE_HZ = 10;         // u-blox M8: up to 10Hz with GPS+GLONASS combined

static void sendUbx(uint8_t cls, uint8_t id, const uint8_t* payload, uint16_t len) {
    uint8_t ckA = 0, ckB = 0;
    uint8_t head[4] = {cls, id, (uint8_t)(len & 0xFF), (uint8_t)(len >> 8)};
    for (uint8_t b : head) { ckA += b; ckB += ckA; }
    for (uint16_t i = 0; i < len; i++) { ckA += payload[i]; ckB += ckA; }

    GpsSerial.write(0xB5);
    GpsSerial.write(0x62);
    GpsSerial.write(head, 4);
    GpsSerial.write(payload, len);
    GpsSerial.write(ckA);
    GpsSerial.write(ckB);
    GpsSerial.flush();
}

static void ubxSetBaud(uint32_t baud) {
    // CFG-PRT for UART1: 8N1, in = UBX+NMEA, out = NMEA only (no UBX ACKs
    // mixed into the NMEA stream -- success is checked by measuring instead).
    uint8_t p[20] = {
        0x01, 0x00, 0x00, 0x00,                       // portID 1, reserved, txReady off
        0xD0, 0x08, 0x00, 0x00,                       // mode: 8 bits, no parity, 1 stop
        (uint8_t)baud, (uint8_t)(baud >> 8), (uint8_t)(baud >> 16), (uint8_t)(baud >> 24),
        0x03, 0x00,                                   // inProtoMask: UBX + NMEA
        0x02, 0x00,                                   // outProtoMask: NMEA
        0x00, 0x00, 0x00, 0x00,                       // flags, reserved
    };
    sendUbx(0x06, 0x00, p, sizeof(p));
}

static void ubxSetRate(uint16_t hz) {
    uint16_t measMs = 1000 / hz;
    uint8_t p[6] = {(uint8_t)measMs, (uint8_t)(measMs >> 8), 0x01, 0x00, 0x01, 0x00};   // navRate 1, GPS time ref
    sendUbx(0x06, 0x08, p, sizeof(p));   // CFG-RATE
}

static void ubxSetNmeaRate(uint8_t nmeaId, uint8_t rate) {
    uint8_t p[3] = {0xF0, nmeaId, rate};   // CFG-MSG, standard NMEA class, rate on this port
    sendUbx(0x06, 0x01, p, sizeof(p));
}

// Finds the GPS's current baud rate, then switches it to GPS_FAST_BAUD /
// GPS_RATE_HZ with only RMC + GGA enabled. Falls back to 9600 @ 1Hz (what
// the GPS does out of the box) if it doesn't respond -- e.g. its RX wire
// isn't connected to IO32.
static void configureGps() {
    GpsSerial.updateBaudRate(GPS_FAST_BAUD);
    if (listenFor(2000) == 0) {
        GpsSerial.updateBaudRate(GPS_BAUD);
        if (listenFor(2000) == 0) {
            Serial.println("GPS config: no data at 9600 or 115200 -- skipping (check GPS TX -> IO34 and power)");
            return;
        }
        ubxSetBaud(GPS_FAST_BAUD);
        delay(100);
        GpsSerial.updateBaudRate(GPS_FAST_BAUD);
        if (listenFor(2000) == 0) {
            GpsSerial.updateBaudRate(GPS_BAUD);
            Serial.println("GPS config: no response to the speed-up command -- is the GPS's RX wire "
                           "soldered to IO32? Staying at 9600 baud, 1 update/sec.");
            return;
        }
    }

    ubxSetRate(GPS_RATE_HZ);
    ubxSetNmeaRate(0x01, 0);   // GLL off
    ubxSetNmeaRate(0x02, 0);   // GSA off
    ubxSetNmeaRate(0x03, 0);   // GSV off
    ubxSetNmeaRate(0x05, 0);   // VTG off
    ubxSetNmeaRate(0x00, 1);   // GGA on
    ubxSetNmeaRate(0x04, 1);   // RMC on

    listenFor(300);            // let the new settings take effect
    uint32_t rmc = 0;
    listenFor(2000, &rmc);
    Serial.printf("GPS config: %u baud, measured %.1f updates/sec (target %u)\n",
                  (unsigned)GPS_FAST_BAUD, rmc / 2.0f, (unsigned)GPS_RATE_HZ);
}

static void gpsTaskLoop(void* pvParameters) {
    g_line.reserve(96);
    configureGps();
    while (true) {
        pumpGps();
        vTaskDelay(1);
    }
}

void GpsTask_Init() {
    // IO34 is input-only and has no internal pull-up to enable; asking for
    // one just logs an error at boot. The GPS drives the line itself.
    GpsSerial.enableRxInternalPull(false);
    GpsSerial.setRxBufferSize(1024);   // 115200 baud fills the default 256 bytes in ~20ms
    GpsSerial.begin(GPS_BAUD, SERIAL_8N1, PIN_GPS_RX, PIN_GPS_TX);
    xTaskCreatePinnedToCore(gpsTaskLoop, "GpsTask", 4096, NULL, 1, NULL, 0);
}
