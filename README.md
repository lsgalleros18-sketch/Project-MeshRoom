# MeshRoom

Offline LoRa chat mesh. Each node is an ESP32-S3 (N16R8) with an RA-02/SX1278
radio at 433 MHz. Phones join the node's Wi-Fi AP and use the web UI. Nodes
relay messages for each other, so no internet or router is needed.

The governing plan is `MASTERLIST.md` (v1.9, tracked) — every requirement there
carries a status box. `PINOUT.md` is the full wiring sheet.

## Features

### Mesh chat

- **Broadcast**: send one message to every node in range.
- **Direct messages**: send to a node ID (`2345`) or to an account on a node
  (`alice@2345`).
- **Multi-hop relay**: nodes re-broadcast messages for each other with a hop
  limit, so messages move past direct radio range.
- **Delivery receipts**: the receiver sends an ACK. The sender retries un-ACKed
  messages from an outbox queue and shows the delivery status.
- **Duplicate filter**: a repeated frame is dropped once.
- **Rate limit**: limits how many frames one node can send in a window.
- **Signed identity**: each node makes an ECDSA P-256 signing key and pins the
  keys of peers it hears. The console can forget a peer pin.
- **Encryption**: frames are encrypted with a shared key. Without a stored key,
  the build-time development key is used.
- **Neighbours and routes**: the node tracks nodes it hears (RSSI, two-way) and
  builds route records for them.

### Web UI (`http://192.168.4.1`)

- **Setup page** on an unconfigured node: set the Node ID and node name. The
  chat UI is hidden until setup completes.
- **Chat list**: `MeshRoom` (all broadcasts), `Local Room` (notes kept in the
  browser only), and one row for each node or account in the history.
- **Search**: filter conversations by name.
- **Messages**: timestamps, sender name and node ID, outgoing marker, ACK
  status, private recipient, and sealed status.
- **Composer**: per-conversation drafts, character and UTF-8 byte counter, and
  a 120-byte message limit.
- **Node drawer**: node ID, editable display name, radio state, storage state,
  mailbox count, neighbour list with RSSI bars, and route list.
- **Settings**: opens the node drawer with editable display name, radio
  frequency, power, key fingerprint, and admin controls.
- **Admin sign-in** (optional; chat stays open to everyone on the AP): the first
  admin account is created after a 3-second BOOT hold. After that, an admin can
  add and remove users, change passwords, roles, enabled state and display
  names, open self-registration, set the session cap (4-8), and clear chat
  history. Passwords are salted and hashed in the browser; only the verifier is
  sent. Sessions get a waiting page when the cap is reached.
- **Captive DNS**: an unconfigured node answers captive-portal probes and sends
  the browser to the setup page.

### Display (ILI9341, 320x240)

The display is on by default (`MESH_DEBUG_DISPLAY` defaults to 1 in
`src/mesh_display.h`). Build with `-DMESH_DEBUG_DISPLAY=0` to turn it off.

**Setup screen** (unconfigured node): black screen with large white centered
text:

```
CONFIGURE
THE NODE
```

**Status screen** (configured node, redrawn every 2 seconds):

```
NODE 4875 8:50 PM
AP 192.168.4.1 PEERS 1
RADIO READY 0x12 RSSI -87
SD FREE 14.83 GB
RX Node 2345: Hello | TX *: Broadcast test
```

- Line 1: node ID and RTC time in 12-hour AM/PM form, or `RTC N/A` when the
  RTC is absent.
- Line 2: AP address and number of connected Wi-Fi clients.
- Line 3: radio task state (`READY`, `INIT`, or `NOT READY`), radio chip
  version, and last RSSI.
- Line 4: free SD card space, or `SD NOT MOUNTED` when no card is present.
- Bottom line: last received and last sent message summary.

### Other hardware

- **BOOT button (GPIO 0, onboard)**:
  - Hold 5 seconds: the onboard RGB LED stays off until 5 seconds, then turns
    green only. Release at or after 5 seconds to factory-reset the node.
  - Release before 5 seconds: no factory reset.
  - Hold 3 seconds and release before 5: opens the first-admin claim window for
    2 minutes. The LED stays off during this hold.
- **RGB status LED (GPIO 48, onboard WS2812)**: used only for the green reset
  signal.
- **DS3231 RTC (I2C, 0x68)**: wall-clock time for the display and message
  timestamps; set with `POST /api/time`.

### Storage

- **NVS**: node identity, display name, accounts, pins, signing key, radio
  settings, queues, and counters.
- **LittleFS flash ring**: six JSONL segment files of up to 100 broadcast
  records each, keeping the newest 500 broadcasts. On boot the node recovers
  up to 100 broadcast records into RAM history.
- **microSD card (optional)**: CRC32-prefixed JSONL archive of all messages and
  diagnostics. Without a card, messaging and the flash ring still work; the
  node logs a warning.
- **Serial history backup/restore**: copy history to and from the SD card.
- **Factory reset**: clears NVS, the LittleFS broadcast ring, and SD history.

### Serial console (115200 baud)

| Command | What it does |
|---|---|
| `help` | List commands |
| `status` | Show node/radio status |
| `neighbours` | List heard nodes and RSSI |
| `radio` | Show frequency and TX power |
| `radio freq <hz>` | Store a frequency (433000000-434790000), then reboot |
| `radio power <dbm>` | Store a TX power (2-17), then reboot |
| `identity` | Show the signing key in use |
| `identity forget <node>` | Drop a peer pin so it re-pins |
| `key set <64 hex>` | Store a shared encryption key, then reboot |
| `storage clear-gap` | Clear a handled persistence-gap marker |
| `history backup` | Copy history to the SD card |
| `history restore` | Restore history from the SD card |
| `send <node> <text>` | Send a direct message |
| `send * <text>` | Send a broadcast |

## Wiring

`PINOUT.md` has the complete per-module wiring. Summary:

| Module | Pins (ESP32-S3 GPIO) |
|---|---|
| SX1278 radio (SPI2) | SCK 12, MISO 13, MOSI 11, NSS 10, RST 14, DIO0 21 |
| ILI9341 display (SPI3, shared) | SCK 4, MOSI 5, CS 6, DC 7, RST 15, BL 16, MISO not connected |
| microSD card (SPI3, shared) | SCK 4, MOSI 5, MISO 17, CS 47 |
| DS3231 RTC (I2C) | SDA 8, SCL 9 (address 0x68) |
| BOOT button (onboard) | GPIO 0 |
| RGB LED (onboard) | GPIO 48 |
| Console UART0 | TX 43, RX 44 (USB-UART port) |

The radio uses SPI2. The display and the SD card share SPI3 (SCK 4, MOSI 5,
MISO 17) with separate chip selects and one bus lock, so the firmware uses them
one at a time. DIO0 is polled, not used as an interrupt.

## Build and flash

PlatformIO with the ESP-IDF framework. Versions are pinned in
`platformio.ini` (`espressif32@8.0.0`, ESP-IDF 6.1.0):

```sh
pio run                             # build
pio run -t upload                   # flash over USB (does not erase NVS)
pio device monitor                  # serial log, 115200
```

After editing files in `src/web/`, regenerate the embedded web UI:

```sh
python src/web/build_asset.py
```

`partitions.csv` on the 16 MB QIO flash:

| Partition | Type / subtype | Offset | Size |
|---|---|---|---|
| `nvs` | data / nvs | `0x9000` | 24 KiB |
| `phy_init` | data / phy | `0xf000` | 4 KiB |
| `factory` | app / factory | `0x10000` | 4 MiB |
| `littlefs` | data / littlefs | `0x410000` | 2 MiB |

## First boot

The node starts the open `MeshRoom` AP at `192.168.4.1`. While unconfigured,
the radio stays off, the LCD shows the setup screen, and the browser opens the
setup page. Setup stores the Node ID (1-9999, numeric, no leading zeros, unique
in the mesh) and the node name (1-20 UTF-8 bytes after trimming; reserved names
`admin`, `administrator`, `system`, `meshroom`, `moderator` are rejected) in
NVS, then reboots.

A configured node keeps the same `MeshRoom` AP name, with no passphrase, so
anyone in range can join and use the chat.

If NVS is unreadable, the node stays in storage error and the radio stays off.
It never erases NVS by itself; recovery needs a deliberate full-flash erase and
reflash.

## Factory reset

Hold BOOT (GPIO 0) for 5 seconds. The LED stays off until 5 seconds, then turns
green. Release at or after 5 seconds to start a factory reset: the node clears
NVS, the LittleFS broadcast ring, and SD history, then reboots into setup mode.
Releasing before 5 seconds does not reset the node.

There is no factory reset over the network. An admin can clear chat history
from the web UI, but that keeps node identity and accounts.

## HTTP API

- **State and history**: `GET /api/state`, `GET /api/messages?since=`,
  `POST /api/read`, `POST /api/receipts`, `GET /api/logs`, `GET /api/time`,
  `POST /api/time`.
- **Messaging**: `POST /api/send`, `POST /api/name`.
- **Setup**: `POST /api/setup` (unconfigured node only).
- **Mesh view**: `GET /api/neighbours`, `GET /api/routes`, `GET /api/radio`.
- **Storage**: `GET /api/storage/test`, `POST /api/storage/test`,
  `POST /api/history/clear` (admin).
- **Accounts**: `GET /api/auth`, `GET /api/login/challenge`, `POST /api/login`,
  `POST /api/logout`, `POST /api/auth/register`, `POST /api/auth/cap`,
  `GET /api/users`, `POST /api/users`, `POST /api/users/remove`,
  `POST /api/users/password`, `POST /api/users/enable`,
  `POST /api/users/role`, `POST /api/users/display`,
  `POST /api/users/registration`.
- **Captive portal**: `GET /generate_204`, `/hotspot-detect.html`,
  `/connecttest.txt`, `/ncsi.txt`.

## Tests

```sh
make -C tests/host test
```

Host tests cover protocol, manager, DNS, storage and archive format, SD
self-test helpers, packet acceptance, crypto, rate limits, auth, the radio
transport table, RTOS-free state machines (BOOT hold/reset, schedule, RTC,
neighbour cache, outbox), and a six-node network simulation (flood, relay, hop
limit, loss, duplication, tamper, replay). A firmware build is not a test pass.

On Windows use a MinGW toolchain (`make CC=gcc`). If the build succeeds but the
test binary is refused with "blocked by your organization's Device Guard
policy" (CodeIntegrity event 3077), the Application Control policy is rejecting
that file, not the code; `tests/host/run_suites.sh` runs the same suites anyway.
CI runs the same suite on Linux and a fresh firmware build on every push.

## Known gaps

- Frames are encrypted with a build-time development key unless a key is stored
  in NVS; per-mesh key provisioning and rotation are not implemented.
- The outbox and the recipient mailbox are NVS blobs with fixed slot counts, so
  both are bounded rather than RAM-only; a queue that overflows drops its oldest
  entry, and mail expiry is measured against uptime, so it is re-armed on boot
  until a wall clock exists.
- Recovered history is stamped with the current uptime, so its timestamps read
  as boot time; per-node arrival order is preserved.
- `spi_device_transmit` has no timeout, so a stuck bus stalls the radio task.
  Transient errors are logged and counted instead of aborting the node.
- Platform and ESP-IDF versions are pinned in `platformio.ini`, but a clean
  checkout build has not been re-proven since.
