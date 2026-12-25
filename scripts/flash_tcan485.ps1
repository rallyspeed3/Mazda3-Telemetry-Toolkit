<#
Compiles and uploads firmware/esp32_tcan485_logger to a LILYGO T-CAN485
with the right board settings (ESP32 Dev Module, Huge APP partition).

Needs arduino-cli with the Espressif ESP32 board package installed --
see docs/HARDWARE_SETUP.md, Option C. If the upload can't connect, take
the SD card out while flashing and try again.
#>

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot "common.ps1")

if (-not (Get-Command arduino-cli -ErrorAction SilentlyContinue)) {
    Write-Host "arduino-cli wasn't found on your PATH." -ForegroundColor Red
    Write-Host "Install it from https://arduino.github.io/arduino-cli/ or flash from the" -ForegroundColor Red
    Write-Host "Arduino IDE instead (board: ESP32 Dev Module, Partition: Huge APP)." -ForegroundColor Red
    exit 1
}

$port = Resolve-BoardPort
$sketch = Join-Path $RepoRoot "firmware\esp32_tcan485_logger"

Write-Host ""
Write-Host "Flashing $sketch to $port ..." -ForegroundColor Cyan
Write-Host "(The first build compiles the whole ESP32 core and can take several minutes.)" -ForegroundColor DarkGray
arduino-cli compile --fqbn esp32:esp32:esp32:PartitionScheme=huge_app --upload -p $port "$sketch"
if ($LASTEXITCODE -ne 0) {
    Write-Host ""
    Write-Host "Flash failed. If it couldn't connect: unplug, remove the SD card, plug back in, retry." -ForegroundColor Red
    exit $LASTEXITCODE
}

Write-Host ""
Write-Host "Done. Put the SD card back in (if you took it out) and power-cycle the board." -ForegroundColor Green
