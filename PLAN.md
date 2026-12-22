# Plan: Port MeshRoom to this board and use all modules

## Goal
Run the MeshRoom firmware (ESP-IDF, LoRa mesh chat) on this wired board and use
every module on it: ESP32-S3, ILI9341 display, SX1278 radio, microSD card, and
DS3231 RTC. Today MeshRoom uses different pins and has no display code.

## Source project
- MeshRoom firmware: `C:/Users/ODLLY/Documents/PlatformIO/Projects/Project-MeshRoom-codex-chat-scroll-fix`
- Framework: ESP-IDF (PlatformIO). Board: ESP32-S3 N16R8.

## Hardware differences (pin map)

| Module | MeshRoom now | This board | Action |
|---|---|---|---|
| LoRa SCK/MISO/MOSI | 12 / 13 / 11 | 12 / 13 / 11 | no change |
| LoRa NSS | 10 | 10 | no change |
| LoRa RST | 9 | 14 | change to 14 |
| LoRa DIO0 | 4 | 21 | change to 21 (polled) |
| SD CS/SCK/MOSI/MISO | 14 / 15 / 16 / 17 | 47 / 4 / 5 / 17 (shared with display) | change pins; share SPI bus |
| RTC SDA/SCL | 8 / 7 | 8 / 9 | change SCL to 9 |
| Display | none | SCK4 MOSI5 CS6 DC7 RST15 BL16 | add new driver |
| Reset button | 0 | not wired | keep optional / disable |
| RGB LED | 48 | not wired | keep optional / disable |

## Conflicts to solve
1. Display and SD card share SCK (GPIO 4) and MOSI (GPIO 5). They must never be
   used at the same time. Need a shared SPI bus with per-device CS and a lock.
   Only needed when the debug display is enabled.
2. MeshRoom SD code assumes its own SPI3 bus. It must be retargeted to the shared
   bus and must take the lock when the display is enabled.
3. LoRa RST moves from 9 to 14. GPIO 14 was MeshRoom SD CS; now free.
4. RTC SCL moves from 7 to 9. GPIO 7 becomes display DC.
5. Display backlight on GPIO 16; MeshRoom used GPIO 16 for SD MOSI. Now free.

## Plan (phases)

Phase 0 - Copy and baseline
- Copy MeshRoom project into this project folder.
- Set the pin defines to this board's pins.
- Build with `pio run` to confirm a clean firmware build.

Phase 1 - Pin remap (no new features)
- Edit `mesh_radio_sx1278.c`: RST 14, DIO0 21.
- Edit `mesh_rtc.c`: SCL 9.
- Edit `mesh_storage.c`: SD CS 47, SCK 4, MOSI 5, MISO 17 (shared bus).
- Remove/disable reset button and RGB LED code or guard with `#if`.
- Build and fix compile errors.

Phase 2 - Shared SPI bus lock
- Make display and SD use one SPI bus (only when display is enabled).
- Add a mutex so only one device uses the bus at a time.
- Test SD mount/unmount without bus errors.

Phase 3 - Optional debug display (new, compile-time flag)
- Add an ILI9341 driver behind `CONFIG_MESH_DEBUG_DISPLAY` (or a pin define).
- If the flag is off or init fails, firmware runs normally with no display.
- Show status for debugging: node id, AP IP, RTC time, radio/SD status,
  peer count, last RX/TX message and RSSI.
- Refresh on a timer task; never block the radio task.
- Purpose: validate RX/TX on one node without a second node or browser.

Phase 4 - RTC integration
- Use DS3231 time for message timestamps when available.
- Show RTC time on the debug display when enabled.

Phase 5 - Hardware validation
- Flash to board. Check serial log: radio OK, SD mounted, RTC found.
- With display enabled: check it shows boot and status.
- Check LoRa send/receive between two nodes.

Phase 6 - Enhancements (after validation)
- Show incoming messages on the debug display.
- Show signal bars per peer.
- Low-power backlight control.

## Display policy
- The display is optional. MeshRoom works without it.
- It is a debug/status tool, not part of the chat UI.
- Guard all display code with a compile-time flag so a board without a display
  builds and runs the same firmware.

## Risks
- Shared SPI bus can corrupt data if both devices are used together. Lock is
  required.
- ESP-IDF pin changes may need sdkconfig or bus host changes.
- Display driver adds flash/RAM; check limits (currently ~34% RAM, ~25% flash).
- No hardware test is available here; build success is not proof.

## Open questions
- Should the display stay on always, or sleep after idle?
- Should messages show on display, or only status?
- Keep factory-reset button disabled, or wire to BOOT (GPIO 0) later?

## Next step
Approve this plan. Then Phase 0 begins (copy + pin remap + build).