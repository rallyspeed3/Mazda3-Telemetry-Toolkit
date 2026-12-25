# Hardware setup

This toolkit works with any of three boards -- pick whichever you
already have lying around, or whichever fits what you want to build:

| | Arduino Uno + MCP2515 | ESP32-S3-RS485-CAN | LILYGO T-CAN485 |
|---|---|---|---|
| Cost | ~$15 (Uno + MCP2515 module) | ~$25-30 (one board, CAN built in) | ~$20-25 (one board, CAN built in) |
| Extra module needed | Yes (MCP2515) | No -- CAN is built into the board | No -- CAN is built into the board |
| WiFi / standalone logging | No -- needs a laptop tethered the whole time | Yes -- `esp32_web_logger.ino` logs to its own flash and serves a web UI | Yes -- `esp32_tcan485_logger.ino` logs to a microSD card, serves a web UI, and records from a physical switch |
| Good first choice if... | you already have an Uno, or want the simplest possible setup | you want to eventually run this standalone in the car | you want a switch-triggered logger (e.g. synced with a GoPro) and removable SD storage |

The live-streaming and CAN exploration tools have firmware for the
Arduino Uno and the ESP32-S3 -- see the table in the main
[README](../README.md). The T-CAN485 has the standalone logger only.
Jump to whichever option below matches your hardware; the **Software
setup**, **Finding your serial port**, and most of **Troubleshooting**
at the bottom apply to all of them.

## Option A: Arduino Uno + MCP2515

### What you need

- An **Arduino Uno** (or any ATmega328P-based Uno clone)
- An **MCP2515 CAN bus module** (the common cheap breakout board, usually
  sold with a TJA1050 transceiver already on it -- look for "MCP2515 CAN
  Bus Module" on Amazon/AliExpress, a few dollars each)
  - **Check which crystal it uses -- this trips people up.** These boards
    come with either an **8MHz** or a **16MHz** crystal (look for a small
    silver can near the MCP2515 chip, usually printed "8.000" or
    "16.000"). The firmware in this repo is set for **8MHz**, which is
    what most of these boards ship with. If yours is 16MHz and you don't
    change anything, you'll get **no data at all, with no error message**
    -- see Troubleshooting below.
- A way to tap into your car's **OBD2 port**: an OBD2-to-screw-terminal
  breakout cable, or an OBD2 extension cable you don't mind cutting open
  to access CAN-H (pin 6) and CAN-L (pin 14) and ground (pin 4 or 5).
  **Do not splice directly into the OBD2 port's wiring if you want to
  keep using a normal OBD2 scan tool at the same time** -- use a
  breakout/splitter instead.
- Jumper wires, a breadboard (optional, makes prototyping easier)
- A USB cable to connect the Arduino to your computer

### Wiring: Arduino Uno <-> MCP2515

| MCP2515 pin | Arduino Uno pin |
|---|---|
| VCC | 5V |
| GND | GND |
| CS | D10 |
| SO (MISO) | D12 |
| SI (MOSI) | D11 |
| SCK | D13 |
| INT | not connected (unused by this toolkit) |

### Wiring: MCP2515 <-> car

| MCP2515 pin | OBD2 pin |
|---|---|
| CAN-H | pin 6 |
| CAN-L | pin 14 |
| GND | pin 4 or 5 |

Double-check your specific breakout board's silkscreen labels -- some
boards label the car-side terminals differently.

### Arduino-specific software setup

1. Install the [Arduino IDE](https://www.arduino.cc/en/software) (or use
   [`arduino-cli`](https://arduino.github.io/arduino-cli/) if you prefer
   the command line).
2. Install the **`arduino-mcp2515`** library (by autowp) -- in the
   Arduino IDE: Tools -> Manage Libraries -> search "mcp2515" -> install
   the one by autowp.
3. Open the sketch you want (e.g. `firmware/can_live/can_live.ino`),
   select **Tools -> Board -> Arduino Uno** and the correct **Port**,
   then **Upload**. You only have one Arduino, so you'll flash a
   different sketch depending on which tool you're about to run -- see
   the table in the main [README](../README.md).

## Option B: ESP32-S3-RS485-CAN

### What you need

- An **ESP32-S3-RS485-CAN** industrial control board (sold under a few
  brand names -- "UeeKKoo" on Amazon, also branded Waveshare; same
  board). Has CAN built in -- **no MCP2515 module, no SPI wiring at
  all.**
- The same OBD2 tap as Option A, to reach CAN-H (pin 6) and CAN-L (pin
  14).
- A USB-C cable.

### Wiring

CAN-H / CAN-L go straight to the board's onboard CAN screw terminal
(check the board's silkscreen for which terminal is which) -- that's it,
there's no module to wire up. The CAN TX/RX pins (GPIO15/GPIO16) are
fixed by the board's own internal wiring and confirmed from Waveshare's
official demo firmware; you don't need to touch them.

Passive listening only, same as Option A -- nothing in this toolkit
transmits control messages onto the bus (except the UDS exploration
tools, see the README -- same on either board).

### ESP32-specific software setup

1. Install the [Arduino IDE](https://www.arduino.cc/en/software).
2. Add ESP32 board support: File -> Preferences -> Additional Board
   Manager URLs ->
   `https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json`,
   then Tools -> Board -> Boards Manager -> search "esp32" -> install the
   one by Espressif Systems (no other library needed -- the CAN driver
   ships with this board package).
3. Open the sketch you want (e.g.
   `firmware/esp32_can_live/esp32_can_live.ino`), select your ESP32-S3
   board under Tools -> Board.
4. **Tools -> USB CDC On Boot -> set to "Enabled".** This board has
   native USB (no separate USB-serial chip), so the Arduino `Serial`
   object won't work over the USB cable at all unless this is turned on
   -- if you flash a sketch and get nothing on any COM port, this
   setting is almost certainly why (confirmed in Waveshare's own FAQ for
   this board).
5. For `firmware/esp32_web_logger/esp32_web_logger.ino` only: also set
   **Tools -> Partition Scheme -> "16M Flash (3MB APP/9.9MB FATFS)"**
   and **Tools -> Flash Size -> 16MB**. The other ESP32 sketches don't
   need this. (This assumes a 16MB flash chip, confirmed on this exact
   board by flashing a one-line test sketch that prints
   `ESP.getFlashChipSize()` -- if you're using a different ESP32-S3
   board, check yours the same way rather than trusting the Tools menu's
   default, which doesn't measure your actual chip.)
6. Select the correct Port and **Upload**.

See the main [README](../README.md) for `esp32_web_logger.ino`'s
standalone WiFi logging feature -- ESP32-only, no Arduino Uno
equivalent.

## Option C: LILYGO T-CAN485

A plain-ESP32 board with a CAN transceiver, RS485, a microSD slot, a
BOOT button and an RGB LED built in. Its firmware is
`firmware/esp32_tcan485_logger/` -- the same live web UI and CSV format
as `esp32_web_logger`, but it records to the **SD card** and can be
started/stopped by a **physical latching switch**, so you don't need a
phone in the car. Pin assignments are all in that folder's
`board_pins.h` (taken from LilyGo's own
[pin config](https://github.com/Xinyuan-LilyGO/T-CAN485)).

### What you need

- A **LILYGO T-CAN485** board.
- A **microSD card**, formatted FAT32 (32GB or smaller is simplest).
- The same OBD2 tap as Option A, to reach CAN-H (pin 6), CAN-L (pin 14)
  and ground.
- Optional: a GN-880/BN-880 GPS (see the GPS section below) and an SPST
  toggle switch for recording.
- A **12V -> 5V automotive buck converter** if you're powering it from
  the car (see below).

### Power -- don't feed it raw car 12V

The DC screw terminal is rated **5-12V**. A car's "12V" sits at
13.5-14.7V with the engine running, and spikes well beyond that during
cranking and load dump -- so it's over the board's rating before
anything goes wrong. Power it through an automotive-rated 12V -> 5V
step-down (a hardwired USB car charger kit, or a fuse tap + buck
module), into either the DC terminal or the USB-C port. Use a fused,
ignition-switched circuit so it doesn't drain the battery.

If you power it over USB-C, use a **USB-A charger with an A-to-C
cable**. The board may not turn on at all from a C-to-C cable.

### Wiring

| From | T-CAN485 |
|---|---|
| OBD2 pin 6 (CAN-H) | CAN screw terminal, H side |
| OBD2 pin 14 (CAN-L) | CAN screw terminal, L side |
| OBD2 pin 4/5 (ground) | CAN screw terminal, middle (GND) |
| Record switch, one side | Header **GND** |
| Record switch, other side | Header **IO33** |

Check the silkscreen next to the CAN terminal for which outer screw is
H and which is L. Nothing else on the CAN side needs wiring -- the
firmware powers the transceiver itself (IO16 enables its boost
converter).

**Record switch:** closed (connecting IO33 to GND) = recording, open =
stopped. The firmware follows the switch's *position*, not presses: flip
it on and recording starts within ~20ms; leave it on through a reboot or
power blip and the board resumes the same log as soon as it's back up.
Flipping it off keeps recording for another **10 seconds** before
stopping (`SWITCH_OFF_TAIL_MS`), matching a GoPro that keeps rolling
after its trigger releases; flip it back on within those 10 seconds and
the same log just continues.
The BOOT button and the web UI's Start/Stop still work too -- whichever
was used most recently wins. If you don't install a switch, set
`RECORD_SWITCH_INSTALLED` to `false` in `esp32_tcan485_logger.ino`
(otherwise IO33 reads as "off" and stops any resumed recording at boot).

If the same physical switch also triggers your GoPro, use a **DPDT**
switch (two independent poles) so the GoPro trigger's circuit and the
T-CAN485's IO33-to-GND circuit don't share contacts.

**Status LED:** solid blue = idle, waiting for GPS; solid green = idle,
GPS fix; blinking red = recording; blinking yellow = switch off,
finishing the 10-second tail; fast-flashing red = no SD card.

### Software setup

1. Same Arduino IDE + Espressif ESP32 board package as Option B.
2. **Tools -> Board -> "ESP32 Dev Module"** (this is a plain ESP32, not
   an S3), and **Tools -> Partition Scheme -> "Huge APP (3MB No OTA/1MB
   SPIFFS)"**. There's no "USB CDC On Boot" setting to worry about --
   this board has a separate CH9102 USB-serial chip.
3. Open `firmware/esp32_tcan485_logger/esp32_tcan485_logger.ino`, pick
   the port and **Upload**. Or just run `scripts/flash_tcan485.bat`.
4. The WiFi network is **`Mazda3-Telemetry`** (password `mazda3can`),
   web UI at `http://192.168.4.1/` -- the same as the ESP32-S3 logger,
   so only power one of the two boards at a time.

**If the upload can't connect, pull the SD card out while flashing** --
the card's MISO line is on IO2, one of the ESP32's boot strapping pins.
Put it back before powering up to record: the card is only detected at
boot.

## Optional: GPS module (ESP32 only)

Adds `gps_lat`/`gps_lon`/`gps_speed`/`gps_valid` columns to
`esp32_web_logger`'s and `esp32_tcan485_logger`'s recordings (the
T-CAN485 also logs `gps_heading`, `gps_alt_ft`, `gps_sats`, `gps_hdop`
and `utc`), which unlock the renderer's GPS track
map and the `tools/csv_to_vbo.py` lap-analysis export. No Arduino Uno
equivalent -- the Uno has no spare UART for it.

### What you need

- A **Beitian GN-880/BN-880 GPS module** (common, cheap, speaks NMEA
  0183 at 9600 baud by default).

### Wiring

The board's P1 header has two free GPIO pins for this -- GPIO15/GPIO16
are already tied to the onboard CAN transceiver, so they're not
available.

| GN-880/BN-880 pin | ESP32 pin |
|---|---|
| TX | GPIO1 (ESP32 RX) |
| RX | GPIO2 (ESP32 TX) |
| VCC | 3V3 |
| GND | GND |

Cross TX/RX -- the module's TX feeds the chip's RX and vice versa.

**On the LILYGO T-CAN485** instead, use its 2x6 header:

| GN-880/BN-880 pin | T-CAN485 header pin |
|---|---|
| TX | IO34 (ESP32 RX) |
| RX | IO32 (ESP32 TX) -- optional, but needed for 10 updates/sec (see below) |
| VCC | VDD (3.3V -- confirm with a multimeter) |
| GND | GND |

Don't put the GPS's TX on IO12 or IO5 even though they're also on the
header: they're boot strapping pins, and a GPS TX line idles HIGH -- IO12
held HIGH at power-up makes the board fail to boot.

With the RX wire on IO32, the firmware switches the GPS to 115200 baud
and 10 updates per second at every boot (out of the box it's 9600 baud,
1 update per second), and turns off the NMEA messages it doesn't use.
The serial monitor reports the measured rate, e.g. `GPS config: 115200
baud, measured 10.0 updates/sec`. Without the IO32 wire, it says the GPS
didn't respond and carries on at 1 update per second -- everything still
works, just with a coarser GPS track. These commands assume the u-blox
chip the GN-880's output points to; IO35 can't be used for RX because
it's input-only.

### Confirming it works

**T-CAN485:** there's no separate test sketch. Open a serial monitor at
115200 baud on the logger itself; every 10 seconds it reports no data,
data but no fix, or the current fix.

**ESP32-S3:** flash `firmware/esp32_gps_test/esp32_gps_test.ino` and open a serial
monitor at 115200 baud -- it relays the GPS's raw NMEA sentences
straight through, so you can confirm wiring and baud rate before
building anything on top of it. A first fix can take a minute or two
outdoors with a clear view of the sky; if nothing prints, double-check
TX/RX aren't swapped.

Once confirmed, flash `esp32_web_logger.ino` as usual (see Option B
above) -- it picks the GPS up automatically, no extra configuration.

## Software setup (all boards)

1. Install Python 3.9 or newer from
   [python.org](https://www.python.org/downloads/) if you don't already
   have it.
2. From this repo's root folder, install the Python dependencies:
   ```
   pip install -r requirements.txt
   ```
3. For the HUD overlay renderer only, install
   [ffmpeg](https://ffmpeg.org/download.html) and make sure it's on your
   system `PATH` (test with `ffmpeg -version` in a terminal).

The Python tools in `tools/` don't know or care which board they're
talking to -- they just read lines over a serial port, and the Uno and
ESP32-S3 live
firmware speak the identical format. Point `--port` at whichever board
you've got plugged in.

## Finding your serial port

- **Windows**: Device Manager -> Ports (COM & LPT) -> look for something
  like "USB-SERIAL CH340 (COM6)" (Arduino Uno) or "USB Serial Device
  (COM6)" (ESP32-S3's native USB) or "USB-Enhanced-SERIAL CH9102 (COM6)"
  (T-CAN485). That `COM6` (yours may be a different
  number) is what you pass as `--port`.
- **Mac**: run `ls /dev/tty.*` in a terminal -- look for something like
  `/dev/tty.usbserial-1420` or `/dev/tty.usbmodem1420`.
- **Linux**: run `ls /dev/ttyUSB*` or `ls /dev/ttyACM*` in a terminal.

## Troubleshooting

### Arduino Uno + MCP2515

**No data at all -- dashboard/log just sits empty, no errors:**

- **Wrong crystal frequency (most common cause).** This repo's firmware
  assumes an 8MHz crystal on the MCP2515 board (see the note in Option
  A's "What you need" above). If your board is 16MHz, every Arduino
  sketch in `firmware/` will silently receive nothing. Fix: open the
  `.ino` file you flashed, find the line
  `mcp2515.setBitrate(CAN_500KBPS, MCP_8MHZ);`, change `MCP_8MHZ` to
  `MCP_16MHZ`, and re-upload.
- **CAN-H and CAN-L swapped.** Double-check against the wiring table
  above -- an easy mix-up since both wires usually look identical.
- **Loose OBD2 tap.** Reseat the breakout cable in the OBD2 port and
  check your screw terminals are actually clamped on the wire, not just
  resting against it.

**Some data, but it looks like garbage or cuts in and out:**

- **Flaky USB-serial chip at 1,000,000 baud.** `can_live.ino` and
  `esp32_can_live.ino` both intentionally run the serial link at 1Mbaud
  instead of the usual 115200 (see the comment in either sketch for
  why). Most USB-serial chips handle this fine, but some very cheap
  CH340 clones are unreliable at that speed. Try a different USB cable
  first (cheap cables are a common culprit), then a different
  Arduino/USB-serial adapter if that doesn't help.
- **Wrong `--port`.** Re-check with the steps above -- it's easy to pick
  a leftover COM port from a different device.

**Arduino IDE won't compile the sketch:**

- Almost always a missing library. Tools -> Manage Libraries -> search
  "mcp2515" -> install the one **by autowp** (there are a few similarly
  named libraries; this repo's firmware is written against that one
  specifically).

### ESP32-S3-RS485-CAN

**Nothing shows up on any COM port after flashing:**

- Almost always **USB CDC On Boot** not being set to Enabled (see Option
  B's software setup above). This is the single most common ESP32
  gotcha in this repo.

**`esp32_web_logger.ino` won't boot, or logs don't save:**

- Check the Partition Scheme and Flash Size settings (see Option B
  above) -- the default partition scheme only gives the log storage
  ~1.5MB and can behave oddly on a 16MB chip if the Flash Size setting
  doesn't match the real hardware.

**Car isn't actually on (applies to either board):**

- Most signals (and always `steering_deg`) need the engine running, not
  just key-on. Try key-on-engine-running, not just accessory mode.

### LILYGO T-CAN485

- **No lights at all:** try a USB-A to USB-C cable (see Power above).
- **Upload can't connect:** pull the SD card out while flashing.
- **Fast-flashing red LED:** no SD card detected. Insert a FAT32 card
  and power-cycle the board.
- **"GPS config: no response to the speed-up command":** check the wire
  from the GPS's RX to IO32.

### GPS module

**No NMEA output from `esp32_gps_test.ino`:**

- **TX/RX swapped.** Double-check against the wiring table above --
  easy to mix up since the module's TX goes to the board's RX pin, not
  its TX pin.
- **No sky view yet.** A first fix can take a minute or two outdoors;
  it won't print anything useful stuck indoors or in a garage.
- **USB CDC On Boot not enabled** -- same requirement as every other
  ESP32 sketch here, see above.

**`esp32_web_logger` recordings have no `gps_lat`/`gps_lon` columns:**

- The GPS module wasn't wired in (or wasn't confirmed working with
  `esp32_gps_test.ino`) when that recording was made. Older recordings
  made before you added the GPS module will never have these columns;
  that's expected, not a bug.
