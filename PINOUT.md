# Pinout (wired breadboard)

ESP32-S3 N16R8. Keep this file as the single source of truth for the wiring.

## Display (ILI9341 2.4", SPI) — SPI3 / HSPI
- VCC -> 3.3V
- GND -> GND
- SCK / CLK -> GPIO 4
- MOSI / SDI / DIN -> GPIO 5
- CS -> GPIO 6
- DC / RS -> GPIO 7
- RST / RESET -> GPIO 15
- LED / BL -> GPIO 16 (or 3.3V)
- MISO -> not connected

## RTC (DS3231, I2C)
- VCC -> 3.3V
- GND -> GND
- SDA -> GPIO 8
- SCL -> GPIO 9
- BAT -> CR2032 coin cell
- SQW / 32K -> not connected

## LoRa (SX1278 RA-02, 433 MHz, SPI) — SPI2 / FSPI
- VCC -> 3.3V
- GND -> GND
- NSS / CS -> GPIO 10
- SCK -> GPIO 12
- MOSI -> GPIO 11
- MISO -> GPIO 13
- RESET / RST -> GPIO 14
- DIO0 -> GPIO 21
- DIO1, DIO2, DIO3 -> not connected

## SD card (SPI, shares display SPI bus)
- VCC -> 5V (if module has regulator) or 3.3V
- GND -> GND
- SCK / CLK -> GPIO 4 (shared with display)
- MOSI / DI / CMD -> GPIO 5 (shared with display)
- MISO / DO -> GPIO 17
- CS -> GPIO 47
- Do not use display and SD card at the same time in code.

## Other
- Console UART (ESP-IDF default) -> GPIO 43 (TX), GPIO 44 (RX), not user assigned
- Touch pins -> not assigned

## Shared bus note
The display and SD card share SCK (GPIO 4) and MOSI (GPIO 5). Each has its own CS pin (display CS = GPIO 6, SD CS = GPIO 47). Do not use both at the same time in code.