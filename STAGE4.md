# Stage 4 implementation notes

## Setup and identity

On first boot the node starts the open `Project Meshroom - Setup` AP at `192.168.4.1`. The wizard chooses numeric Node ID 1–9999 and a non-empty Display Name of at most 24 UTF-8 bytes. Setup stores `node_id`, `display_name`, and `setup_complete` in namespace `meshroom`, commits identity before the setup flag, returns success only after both commits succeed, and schedules restart after the HTTP response. Name changes persist before replacing the runtime value. The radio task starts only for a valid configured identity.

Missing setup data is `UNCONFIGURED`; valid complete data is `CONFIGURED`; NVS access errors or invalid completed identity is `STORAGE_ERROR`. Storage errors keep the radio disabled and do not erase NVS. Recovery from an NVS error still requires an intentional full-flash erase and reflash. A normal firmware upload does not erase NVS. From Settings, an explicit typed confirmation clears the NVS partition and, when mounted, the app's message/log files and persistence-gap marker on SD, then restarts in setup mode. This reset is exposed on the open AP with no authentication; anyone connected to the AP can issue it. If SD is unavailable, NVS is reset but data on the card remains. A partial first setup commit leaves setup incomplete and the wizard available.

## Access point and web API

After setup the node advertises `Project Meshroom - [Node ID]`; the AP remains open and allows four stations. Direct access is `http://192.168.4.1`. In setup/error state, the AP offers itself as DNS and a bounded UDP responder answers valid A/IN questions with `192.168.4.1`; unsupported query types receive an empty answer. The server redirects common Android (`/generate_204`), Apple (`/hotspot-detect.html`), and Windows (`/connecttest.txt`, `/ncsi.txt`) HTTP checks to the local UI. Captive portal pop-up behavior has not been tested on devices; HTTPS interception is not supported.

The firmware serves a gzip HTML page at `/` (`Content-Type: text/html; charset=utf-8`, `Content-Encoding: gzip`). JSON endpoints are `/api/state`, `/api/messages?since=<sequence>`, `/api/send`, `/api/name`, and `/api/factory-reset`; `/api/setup` is accepted only while unconfigured. Bodies are limited to 512 bytes, with factory-reset confirmation capped at 64 bytes. Send rejects malformed IDs, self-send, empty/whitespace-only messages, invalid UTF-8, and text above the firmware-computed byte limit. The page uses text nodes for all received user content.

Polling is stateless per client, returns batches of up to eight records, and includes boot ID and reset/current sequence fields. Live history is bounded to 100 records; browser memory is capped at 100 records per page session. When the microSD is available, recent validated records are restored after a reboot. Storage status and persistence gaps are exposed additively from `/api/state`.

## Conversations and delivery

The responsive desktop page has a near-full-width conversation panel and sidebar with Broadcast, private Node IDs and Settings. The character/UTF-8 counter sits at the composer’s lower-right inside the text area. On narrow screens it uses a separate conversation-list screen and a return button. Conversation drafts survive switching. Incoming updates preserve the reader’s scroll position when they have scrolled above the newest message; otherwise the conversation follows new messages. Broadcast and private histories are separate; the received packet destination is retained in RAM history to make that distinction. Message content is rendered with `textContent`, and line breaks are preserved.

Protocol version 2 retains the existing 37-byte header, little-endian fields and CRC16, while DATA payloads include the sender Display Name and text. Version 1 is rejected; update all nodes together. ACKs remain payload-free. A unicast message is shown as awaiting confirmation until a matching ACK arrives; there is no ACK timeout or automatic retry, so it may remain pending indefinitely and consume one of eight manager entries. Broadcast status becomes Sent after local radio TX completion; that is not an individual delivery confirmation. An immediate radio TX failure is shown as Failed and releases the manager queue entry.

Outgoing messages reserve history and status capacity before the existing manager/queue submission path. Active records are not evicted; completed history may be evicted oldest-first when capacity is needed. The outbound status table has 16 entries. Incoming/store events use a 16-entry non-blocking queue; dropped incoming events may be lost after duplicate acceptance and retransmissions can then be suppressed. Drop counters are available from `/api/state`. Status reconciliation reads the authoritative status table so dropped notification events do not lose eventual status changes.

## Persistent storage

NVS remains authoritative for `meshroom/node_id`, `meshroom/display_name`, and `meshroom/setup_complete`. NVS initialization errors, including no-free-pages and new-version conditions, keep the node unconfigured or in storage error; firmware does not erase NVS automatically. A normal PlatformIO firmware upload writes the application at `0x10000`; a full flash erase is a separate destructive operation.

The SD card uses SPI3, separate from the SX1278 SPI2 bus. Wiring is CS GPIO14, SCK GPIO15, MOSI GPIO16 and MISO GPIO17. Confirm that the breakout accepts 3.3 V logic and power before connecting it; this cannot be established from firmware. The card mounts at `/sdcard` with formatting disabled. A missing or failed card does not disable the web interface or LoRa.

Message events and diagnostics use independent 16-item zero-timeout queues; message events have priority. Records are bounded CRC32-prefixed JSON Lines (`8 uppercase hex CRC`, space, JSON, newline), format version 1. The CRC uses reflected IEEE CRC32 (polynomial `0xEDB88320`, initial/final XOR `0xFFFFFFFF`) over JSON bytes only. Message records are flushed and `fsync()`ed before the storage task counts them persisted. ESP-IDF 6.1.0 FAT VFS implements `fsync()` with FatFs `f_sync()`; this does not guarantee survival of every card/controller power-loss scenario.

Message segments target 256 KiB with at most eight files; diagnostic segments target 256 KiB with at most four files. Oldest message segments are eligible for rotation only after bounded recovery has been acknowledged by RAM history. Recovery scans at most 2 MiB and retains up to 100 latest unique message states. Recovered outgoing messages are never added to the pending ACK table or retransmitted; an outgoing message without a persisted `Delivered` state is labeled unconfirmed after restart. Record identity is scoped by boot ID, message ID, source, destination and direction; random 32-bit boot IDs and protocol message IDs are not globally collision-proof. A power loss after radio transmission but before the matching record sync can leave history missing or at an earlier status; radio transmission and SD persistence are not atomic.

Queue drops and write failures set a sticky persistence gap. When possible, `/sdcard/meshroom/persistence_gap` preserves that evidence across reboot. Clear it only after handling the gap, using the physical serial command `storage clear-gap`; the command syncs queued diagnostics and open files first. A write failure disables further SD writes until reboot to avoid appending after a partial record. Storage task stack is 9,216 bytes at priority 3. The firmware does not claim transactional atomicity between radio transmission and SD writes.

### SD self-test

Settings provides Quick (64 KiB) and Full (1 MiB) SD checks through `POST /api/storage/test` (`{"mode":"quick"}` or `{"mode":"full"}`) and `GET /api/storage/test`. The test runs only on the storage task, uses a 4 KiB internal buffer, yields between I/O slices, and is limited to 10 seconds (Quick) or 30 seconds (Full), with a 10-second cooldown. It checks fixed pins/clock, card information, FAT geometry/free space, self-test directory, deterministic write/readback, throughput, Full-only file operations, live counters, and scratch cleanup. Test files are confined to `/sdcard/meshroom/selftest/`; only four fixed names are removed. The test never opens message/log files, formats, or accepts a path. Low space and slow throughput are warnings and do not degrade storage; an I/O failure follows the existing degraded-state policy.

If the production mount is unavailable, one probe mount is attempted with formatting disabled. A successful probe is cleaned up, unmounted and SPI-freed without starting persistence or recovery; Settings tells the user to reboot to resume persistence. Storage is not started in unconfigured or NVS error state. While already mounted, the current production mount is tested. Result data is bounded RAM-only; diagnostics use the normal best-effort diagnostics queue. Product name is sanitized and card serial is omitted. See `SD_SELFTEST_REPORT.md` for API results, hint behavior, measured build/asset sizes, and the remaining hardware checks.

`POST /api/storage/test` accepts only the `mode` whitelist with a 64-byte body cap: `202` accepted, `400` invalid input, `409` busy/recovering, `429` cooldown with `Retry-After`, or `503` unavailable. The GET result is bounded and escaped. Quick mode skips Full-only file operations by design. Hints are likely causes, not automatic remediation; unsupported FAT/exFAT advice is conditional on the current FatFs configuration.

## Asset generation and verification

After editing `src/web/index.html`, regenerate committed assets with:

```powershell
& 'C:\Users\ODLLY\.platformio\penv\Scripts\python.exe' src/web/build_asset.py
```

The script uses deterministic gzip (`mtime=0`) and writes `src/web/app_gz` and `src/web_assets.c`; the C array is the firmware input. `src/web/index.html.gz` is not used by the build. The last generated sizes and byte-for-byte decompression check are recorded in `STAGE4_REPORT.md`.

Run native tests on a host with a C compiler and Make:

```sh
make -C tests/host test
```

This environment currently lacks both. JavaScript syntax can be checked with Node by extracting the `<script>` content and piping it to `node --check -`.

## Build configuration and resources

**Updated 2026-10-30:** The owner confirmed ESP32-S3-N16R8 hardware (16 MB QUAD flash + 8 MB OCTAL PSRAM). The earlier 8 MB PlatformIO board, 2 MB SDK setting, and default 1 MB app table descriptions below are historical and superseded. The project now uses a local N16R8 board manifest, 16 MB build/upload flash setting, QIO application mode at 80 MHz, and `partitions.csv` with a 4 MiB factory app. The bootloader flash transfer arguments use DIO as required by ESP-IDF's QIO bootloader flow; the application image header selects QIO. PSRAM is octal/80 MHz, exposed through `malloc`/heap capabilities, with 16 KiB small-allocation internal preference, 32 KiB internal reserve, absent-PSRAM boot fallback, and external task stacks disabled. See `MEMORY_CONFIGURATION_REPORT.md` for generated values and migration steps.

The UART radio DIO0 line is polled by the radio task; the firmware does not install a GPIO ISR. LoRa uses GPIO 9–13 and 4; microSD uses GPIO 14–17. These avoid the reserved GPIO 26–37 and the specified strapping, USB, and boot pins (0, 3, 19, 20, 45, 46). No wiring was changed. Runtime PSRAM operation and board behavior remain unverified until tested on hardware.

The web server has ten URI handlers (configured from the URI table), a 9,216-byte handler stack, seven sockets and LRU purge enabled. Radio task priority is 6; RAM history task priority 5 with a 4,096-byte stack; SD task priority 3 with a 9,216-byte stack; captive DNS task priority 4 with a 3,072-byte stack. Firmware size, static history/status array sizes, queue and storage estimates, and asset sizes are reported in `STORAGE_IMPLEMENTATION_REPORT.md`. Runtime free heap, task stack high-water values, card operation, AP behavior, LoRa operation and captive portal behavior require hardware and remain unverified. Host test sources cannot be executed in this development environment because a native C compiler and Make are absent; a firmware build is not a host-test pass.
