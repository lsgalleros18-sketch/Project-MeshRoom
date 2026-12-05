# MeshRoom

Offline LoRa chat mesh. Each node is an ESP32-S3 (N16R8) with an RA-02/SX1278
radio at 433 MHz; phones join the node's WiFi AP and use the web UI.

The governing plan is `MASTERLIST.md` (v1.8, tracked) — every requirement there
carries a status box.

## Wiring

| Signal | ESP32-S3 GPIO |
|---|---|
| SX1278 SCK / MISO / MOSI | 12 / 13 / 11 |
| SX1278 NSS / RST / DIO0 | 10 / 9 / 4 |
| microSD CS / SCK / MOSI / MISO (SPI3) | 14 / 15 / 16 / 17 |
| Factory-reset button | 0 |
| RGB status LED | 48 |

The radio and the SD card use separate SPI buses. DIO0 is polled, not used as
an interrupt.

## Build and flash

PlatformIO with the ESP-IDF framework:

```sh
pio run                             # build
pio run -t upload                   # flash over USB (does not erase NVS)
pio device monitor                  # serial log, 115200
```

`partitions.csv`: NVS at `0x9000` (24 KiB), app at `0x10000` (4 MiB), 16 MB
flash, QIO. Platform and ESP-IDF versions are not yet pinned (see master list
Phase 0).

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

NVS holds identity. The microSD card (`/sdcard/meshroom/`) holds message
history and diagnostics as CRC32-prefixed JSON Lines, with bounded segment
rotation. A missing or failed card degrades to RAM-only history and sets a
persistence-gap marker; messaging keeps working.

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
