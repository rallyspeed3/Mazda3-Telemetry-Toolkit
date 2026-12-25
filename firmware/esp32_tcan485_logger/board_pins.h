#pragma once

// LILYGO T-CAN485 (plain ESP32, CH9102 USB-serial, 4MB flash, no PSRAM).
// Pin numbers from LilyGo's own pin_config.h and pinout diagram:
// https://github.com/Xinyuan-LilyGO/T-CAN485

// CAN (TWAI) -> onboard SN65HVD231 transceiver -> CAN_H/CAN_L screw terminal
#define PIN_CAN_TX 27
#define PIN_CAN_RX 26
#define PIN_CAN_SE 23        // transceiver slope/standby pin: LOW = high-speed mode

// The CAN and RS485 transceivers are powered from an onboard boost
// converter that's OFF until this pin is driven HIGH. Forget it and the
// CAN bus reads nothing at all, with no error.
#define PIN_BOOST_EN 16

// microSD slot on the back, SPI mode
#define PIN_SD_SCLK 14
#define PIN_SD_MISO 2
#define PIN_SD_MOSI 15
#define PIN_SD_CS   13

// GPS on the 2x6 header. The GPS's TX goes to input-only IO34 (all the
// position data arrives there). Its RX goes to IO32 so the board can switch
// the GPS to 115200 baud / 10 updates per second at boot -- without that
// wire it still works, just at the GPS's default 1 update per second.
// IO35 can't be used for this: it's input-only and can't transmit.
// Do NOT use IO12 or IO5 for the GPS's TX: they're boot strapping pins, and
// a GPS TX line idles HIGH -- IO12 held HIGH at power-up switches the flash
// to 1.8V and the board won't boot.
#define PIN_GPS_RX 34        // ESP32 RX <- GPS TX
#define PIN_GPS_TX 32        // ESP32 TX -> GPS RX

// Record control:
//   - A latching switch wired between IO33 and GND: closed = recording,
//     open = stopped. The switch position is the source of truth -- it's
//     followed at boot too, so a reboot with the switch on keeps recording.
//   - The onboard BOOT button toggles recording (handy on the bench).
#define PIN_REC_SWITCH 33
#define PIN_BTN_BOOT   0

// Onboard WS2812 RGB LED -- recording/GPS/SD status
#define PIN_RGB_LED 4
