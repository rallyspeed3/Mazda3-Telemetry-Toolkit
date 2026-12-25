#pragma once
#include <Arduino.h>

// Latest decoded fix from the GN-880/BN-880 GPS module, wired to the
// T-CAN485 header -- see PIN_GPS_RX / PIN_GPS_TX in board_pins.h.
struct GpsFix {
    bool valid = false;      // NMEA status field was 'A' (active/valid) on the last RMC sentence
    double lat = 0;          // decimal degrees, +N / -S
    double lon = 0;          // decimal degrees, +E / -W
    float speed_mph = 0;
    float heading_deg = 0;   // course over ground, degrees true; held at the last value when the GPS
                             // blanks it (it does below walking speed, where heading is meaningless)
    float altitude_ft = 0;   // above mean sea level, from $G?GGA
    int sats = 0;            // satellites used in the fix, from $G?GGA
    float hdop = 0;          // horizontal dilution of precision: lower = more accurate, <~1.5 is good
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;   // UTC, from the fix itself
    uint32_t updates = 0;    // total valid RMC sentences decoded, for a simple "is the GPS alive" check
    uint32_t sentences = 0;  // checksum-valid NMEA sentences of any kind, fix or not -- nonzero means the
                             // wiring works even when there's no sky view (indoors, under a roof)
};

// Call once from setup(). Starts a background task (pinned to core 0,
// alongside the CAN task) that reads NMEA sentences from the GPS and keeps
// a running decode of the latest fix. Also feeds the board's wall clock
// (CANTask_SetWallClock()) from the GPS's own UTC time the first time it
// gets a valid fix -- this works even with zero WiFi clients ever
// connecting, unlike the browser-clock-sync fallback.
void GpsTask_Init();

// Thread-safe snapshot of the latest decoded fix.
GpsFix GpsTask_GetFix();

// Current UTC time in epoch milliseconds, derived from the GPS: each valid
// RMC sentence re-anchors it to the fix's own timestamp (fractional seconds
// included), and millis() carries it forward between fixes -- so it has
// ms resolution, doesn't drift, and keeps counting through a brief loss of
// fix. Returns false until the first valid fix this boot.
bool GpsTask_UtcNowMs(int64_t* utcMs);
