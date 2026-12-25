@echo off
REM Double-click this to flash the T-CAN485 logger firmware to a LILYGO T-CAN485.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0flash_tcan485.ps1"
echo.
pause
