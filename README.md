# MeshRoom

Offline LoRa chat mesh. Each node is an ESP32-S3 (N16R8) with an RA-02/SX1278
radio at 433 MHz; phones join the node's WiFi AP and use the web UI.

The governing plan is `MASTERLIST.md` (v1.8, tracked) — every requirement there
carries a status box.

## Wiring

| Signal | ESP32-S3 GPIO |
|---|---|
| SX1278 SCK / MISO / MOSI | 12 / 13 / 11 |
| SX1278 NSS / RST / DIO0 | 10 / 14 / 21 |
| microSD CS / SCK / MOSI / MISO (SPI3) | 47 / 4 / 5 / 17 |
| ILI9341 display SCK / MOSI / CS / DC / RST / BL | 4 / 5 / 6 / 7 / 15 / 16 |
| DS3231 RTC SDA / SCL (address 0x68) | 8 / 9 |
| Factory-reset button | not wired |
| RGB status LED | not wired |

The radio and the SD card use separate SPI buses. DIO0 is polled, not used as
an interrupt.

## Build and flash

PlatformIO with the ESP-IDF framework:

```sh
pio run                             # build
pio run -t upload                   # flash over USB (does not erase NVS)
pio device monitor                  # serial log, 115200
```

`partitions.csv` on the 16 MB QIO flash:

| Partition | Type / subtype | Offset | Size |
|---|---|---|---|
| `nvs` | data / nvs | `0x9000` | 24 KiB |
| `phy_init` | data / phy | `0xf000` | 4 KiB |
| `factory` | app / factory | `0x10000` | 4 MiB |
| `littlefs` | data / littlefs | `0x410000` | 2 MiB |

Platform and ESP-IDF versions are not yet pinned (see master list Phase 0).

After editing `src/web/index.html`, regenerate the embedded UI:

```sh
python src/web/build_asset.py
```

## First boot

The node starts the `MeshRoom` AP at `192.168.4.1`. On first boot it shows a
dedicated setup screen that stores the unique Node ID (1-9999) and Display Name
in NVS, then reboots. A configured node continues advertising the same
`MeshRoom` AP name: no
passphrase, so anyone in range can join and use the chat.

To factory reset, hold BOOT (GPIO0) for 5 seconds: the RGB LED starts its
red/yellow/green warning at 3 seconds and the node erases NVS and SD history
on release, then returns to the setup wizard. There is no reset action over
the network.

If NVS is unreadable the node stays in storage error and the radio stays off;
it never erases NVS by itself. Recovery from that state needs a deliberate
full-flash erase and reflash.

## HTTP API

`GET /api/state`, `GET /api/messages?since=`, `GET /api/logs`,
`GET /api/storage/test`, `POST /api/send`, `POST /api/name`,
`POST /api/setup` (unconfigured only), `POST /api/storage/test`.

## Storage

NVS holds identity, accounts, pins, queues and radio settings. The internal
LittleFS partition (`/littlefs/meshroom/`) holds the flash broadcast ring:
six JSONL segment files of up to 100 records each (`broadcasts_00000000.jsonl`
and so on), rotated so the newest 500 broadcast messages are kept. On boot the
node recovers unread broadcast records from the newest segment first, up to
100 into the RAM history, and skips duplicates already restored from SD.

A microSD card (`/sdcard/meshroom/`) is optional. When present it holds the
full message archive and diagnostics as CRC32-prefixed JSON Lines with bounded
segment rotation. The flash broadcast ring works without a card: the node
stays `mounted` and `writable` and broadcasts still recover after a restart.
With no card, private messages and diagnostics are not archived to SD and no
persistence-gap marker is needed; messaging keeps working. A missing or failed
card is logged as a warning.

Factory reset clears NVS and the LittleFS broadcast ring, and also erases SD
history when a card is mounted.

## Tests

```sh
make -C tests/host test
```

Host tests cover protocol, manager, DNS, storage format, the SD self-test
helpers, packet acceptance, crypto, the radio transport table and a six-node
network simulation (flood, relay, hop limit, loss, duplication, tamper, replay).
A firmware build is not a test pass.

On Windows use a MinGW toolchain (`make CC=gcc`). If the build succeeds but the
test binary is refused with "blocked by your organization's Device Guard
policy" (CodeIntegrity event 3077), the Application Control policy is rejecting
that file, not the code; `tests/host/run_suites.sh` runs the same suites anyway.
CI runs the same suite on Linux.

## Known gaps

Carried over from the retired plans, mapped to where the master list handles
them:

- Frames are encrypted with a build-time development key unless a key is stored
  in NVS; per-mesh key provisioning and rotation are not implemented.
- The outbox and the recipient mailbox are NVS blobs with fixed slot counts, so
  both are bounded rather than RAM-only; a queue that overflows drops its oldest
  entry, and mail expiry is measured against uptime, so it is re-armed on boot
  until a wall clock exists (V2 Phase 7 lists the remaining queue items).
- Recovered history is stamped with the current uptime, so its timestamps read
  as boot time; per-node arrival order is preserved.
- `spi_device_transmit` has no timeout, so a stuck bus stalls the radio task.
  Transient errors are logged and counted instead of aborting the node.
- Platform and ESP-IDF versions are pinned in `platformio.ini`; a clean
  checkout build has not been re-proven since.
