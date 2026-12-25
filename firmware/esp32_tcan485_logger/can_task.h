#pragma once
#include <Arduino.h>

// Snapshot of the latest decoded values -- read by the web server to
// answer /api/live, written continuously by the CAN task on core 0.
struct Telemetry {
    uint32_t rpm = 0;
    float throttle = 0;       // %
    uint32_t brake = 0;       // raw units, same as the original toolkit
    float speed = 0;          // mph
    float steering_deg = 0;
    int gear = 0;              // -1 = reverse, 0 = neutral, 1-6 = gear
    uint8_t gear_raw = 0x01;
    bool reverse = false;
    bool handbrake = false;
    float wheel_fl = 0, wheel_fr = 0, wheel_rl = 0, wheel_rr = 0;
    uint32_t updates = 0;      // total decoded frames seen, for a simple "is data flowing" check
};

// Call once from setup(). Powers up the CAN transceiver, mounts the SD
// card, starts the TWAI (CAN) controller, and launches the background task
// that drains CAN frames and (when recording) appends CSV rows -- pinned to
// core 0 so it never competes with the web server for CPU time.
void CANTask_Init();

// False if no SD card was found (or it failed to mount) at boot. The card
// isn't hot-pluggable: insert it before powering the board.
bool CANTask_StorageOk();

// Thread-safe snapshot of the latest decoded values.
Telemetry CANTask_GetTelemetry();

// Recording control. Returns the log filename on start ("" on failure).
String CANTask_StartRecording();
void CANTask_StopRecording();
bool CANTask_IsRecording();
String CANTask_CurrentLogName();   // "" when not recording
uint32_t CANTask_CurrentLogRows();

// The ESP32 has no RTC, so it boots not knowing the date or time. The GPS
// (on its first valid fix) or a browser loading the web page sets it --
// whichever comes first wins for this boot. Until then, new logs are named
// "log_00007.csv"; after, "12-21-2026-05.42PM.csv" in local time.
bool CANTask_SetWallClock(int year, int month, int day, int hour, int minute, int second);
bool CANTask_HasWallClock();

// A marker file on the SD card records which log is open while recording.
// If the board resets mid-drive (power blip, crash), CANTask_Init() finds
// it and resumes appending to the same file automatically. Recording only
// stops on an explicit stop (web UI or button).
