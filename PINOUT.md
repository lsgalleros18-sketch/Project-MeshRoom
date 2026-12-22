# Pinout (wired breadboard)

ESP32-S3 N16R8 (ESP32-S3-DevKitM-1). Keep this file as the single source of
truth for the wiring. Every pin below matches the firmware defines.

## Bus map

| Bus / signal | ESP32-S3 GPIO | Used by |
|---|---|---|
| SPI2 (radio) | SCK 12, MISO 13, MOSI 11, NSS 10 | SX1278 only |
| SPI3 (shared) | SCK 4, MOSI 5, MISO 17 | ILI9341 display and microSD card |
| I2C0 | SDA 8, SCL 9 | DS3231 RTC (0x68) |
| BOOT button | GPIO 0 (active low, onboard) | First-admin claim, factory reset |
| RGB LED | GPIO 48 (onboard WS2812) | Green reset signal |
| UART0 console | TX 43, RX 44 | USB-UART port, 115200 baud |

The display and the SD card share SPI3 and have separate chip selects (display
CS 6, SD CS 47). The firmware holds one bus lock, so the display and the SD
card take turns on the bus. Do not change these pins while both are enabled.

## Display (ILI9341 2.4", SPI) - SPI3

| Module pin | ESP32-S3 GPIO | Note |
|---|---|---|
| VCC | 3.3V | |
| GND | GND | |
| SCK / CLK | GPIO 4 | Shared with SD card |
| MOSI / SDI / DIN | GPIO 5 | Shared with SD card |
| CS | GPIO 6 | Display chip select |
| DC / RS | GPIO 7 | |
| RST / RESET | GPIO 15 | |
| LED / BL | GPIO 16 | Backlight, driven high by firmware (or tie to 3.3V) |
| MISO | not connected | Bus MISO is GPIO 17 from the SD card |

## microSD card (SPI) - SPI3, shared with display

| Module pin | ESP32-S3 GPIO | Note |
|---|---|---|
| VCC | 5V (if module has a regulator) or 3.3V | |
| GND | GND | |
| SCK / CLK | GPIO 4 | Shared with display |
| MOSI / DI / CMD | GPIO 5 | Shared with display |
| MISO / DO | GPIO 17 | Shared bus MISO |
| CS | GPIO 47 | SD card chip select |

The firmware runs the SD card at 400 kHz on SPI3.

## LoRa (SX1278 RA-02, 433 MHz, SPI) - SPI2

| Module pin | ESP32-S3 GPIO | Note |
|---|---|---|
| VCC | 3.3V | |
| GND | GND | |
| NSS / CS | GPIO 10 | Radio chip select |
| SCK | GPIO 12 | |
| MOSI | GPIO 11 | |
| MISO | GPIO 13 | |
| RESET / RST | GPIO 14 | |
| DIO0 | GPIO 21 | Polled by firmware, not an interrupt |
| DIO1, DIO2, DIO3 | not connected | |

## RTC (DS3231, I2C)

| Module pin | ESP32-S3 GPIO | Note |
|---|---|---|
| VCC | 3.3V | |
| GND | GND | |
| SDA | GPIO 8 | I2C data |
| SCL | GPIO 9 | I2C clock |
| BAT | CR2032 coin cell | Backup power |
| SQW / 32K | not connected | |

## Onboard items (no external wiring)

| Item | GPIO | Note |
|---|---|---|
| BOOT button | GPIO 0 | Hold 3 s for first-admin claim, 5 s then release for factory reset |
| RGB status LED | GPIO 48 | Onboard WS2812; turns green at 5 s hold, off until then |
| USB-UART console | TX GPIO 43, RX GPIO 44 | Serial log and command line, 115200 baud |

## Not used

- Display touch pins (if the module has them): not connected.
- DIO1, DIO2, DIO3 on the SX1278: not connected.
- DS3231 SQW / 32K: not connected.
