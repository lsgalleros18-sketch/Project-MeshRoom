# Flash, PSRAM, and Memory Diagnostics Report

**Scope:** PlatformIO environment `esp32-s3-devkitm-1`; hardware specifications are owner-confirmed ESP32-S3-N16R8, 16 MB QUAD flash and 8 MB OCTAL PSRAM.

Evidence labels: **Implemented**, **Build verified**, **Host tested**, **Hardware tested**, **Not verified**. No device was flashed or erased, and no SD card was formatted.

## Root cause and changes

The 1 MiB image ceiling came from ESP-IDF's default `partitions_singleapp.csv`, not from the physical flash capacity. The generated environment config was stale: 2 MB flash, DIO mode, and PSRAM disabled. The PlatformIO stock board manifest described 8 MB. PSRAM was therefore unavailable to the allocator even though the owner-confirmed module has 8 MB.

| Setting | Before | After | Evidence |
|---|---|---|---|
| PlatformIO board | Stock `esp32-s3-devkitm-1`, 8 MB | Local N16R8 manifest, 16 MB | Build output identifies 16 MB |
| Flash size | SDK 2 MB; stock board 8 MB | 16 MB SDK, upload, and board manifest | Generated `sdkconfig.h`, flash args, board build output |
| Flash mode / frequency | DIO / 80 MHz | QIO / 80 MHz | Generated image mode value is QIO; IDF esptool args intentionally use DIO during bootloader transfer, then bootloader switches to QIO |
| Partition table | IDF `partitions_singleapp.csv`; 1 MiB factory app | Project `partitions.csv`; 4 MiB factory app | Generated `partitions.bin` decoded by IDF `gen_esp32part.py` |
| NVS | `0x9000`, 24 KiB | `0x9000`, 24 KiB | Old default table and decoded new table agree |
| PHY init | `0xf000`, 4 KiB | `0xf000`, 4 KiB | Old default table and decoded new table agree |
| PSRAM | Disabled | OCT mode, 80 MHz, malloc/heap enabled | Generated SDK config; runtime remains **Not verified** |
| OTA / rollback | Not present; single factory table | Remains single factory app, no OTA slots | No OTA update/rollback code or OTA partition table found |
| Core dump | Disabled | No coredump partition added | Generated config selects no coredump output |

The generated `sdkconfig.esp32-s3-devkitm-1` was copied to `%TEMP%\MeshRoom-sdkconfig.esp32-s3-devkitm-1.before-memory-fix` (SHA-256 `8065e5836fff0328b43550148555ecd9ee679dd324c00a7d078763c5f9b049c2`) before regeneration. It was removed so the project-level `sdkconfig.defaults` would apply, then PlatformIO regenerated it. The checked-in source of the new settings is `sdkconfig.defaults`; the generated file is build output and can be regenerated from those defaults.

## Partition layout and migration

| Name | Type | Offset | Size | End |
|---|---|---:|---:|---:|
| `nvs` | data/nvs | `0x9000` | `0x6000` (24 KiB) | `0xf000` |
| `phy_init` | data/phy | `0xf000` | `0x1000` (4 KiB) | `0x10000` |
| `factory` | app/factory | `0x10000` | `0x400000` (4 MiB) | `0x410000` |

IDF's partition generator verified the CSV against 16 MB and decoded the build's generated `partitions.bin` to the same three entries. Offsets are aligned and non-overlapping. There are no other existing data partitions. The image was about 1.0 MB; 4 MiB exceeds the requested 50% growth margin and leaves about 11.94 MiB after the final partition unused/reserved for future decisions. No OTA slots are appropriate because the code and old partition scheme do not implement OTA.

**Migration required before the new firmware can use the expanded app partition.** Manually run from the project directory when ready:

```powershell
& "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe" run -e esp32-s3-devkitm-1 -t upload
```

The generated `flash_args` writes the bootloader at `0x0`, partition table at `0x8000`, and application at `0x10000`. The command is documented only and was not run. It is a normal write of those images, not a full-chip erase. The NVS offset and size are unchanged, so its existing bytes and identity keys are outside the rewritten partition-table range; never use `erase_flash` for this migration. As with every hardware write, preserve a backup of irreplaceable device data first. The new bootloader and partition table must be installed together with the application for the new layout to take effect.

## PSRAM and allocation policy

`sdkconfig.defaults` configures `CONFIG_SPIRAM=y`, `CONFIG_SPIRAM_MODE_OCT=y`, `CONFIG_SPIRAM_SPEED_80M=y`, `CONFIG_SPIRAM_USE_MALLOC=y`, `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384`, `CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL=32768`, and `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y`. `CONFIG_SPIRAM_IGNORE_NOTFOUND=y` makes PSRAM initialization failure non-fatal; IDF then leaves PSRAM unavailable and Wi-Fi/LWIP use their no-PSRAM internal fallback. `CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM=n` keeps static task stacks from being supplied in external memory. The standard `xTaskCreate` stacks remain internal.

No application buffer was moved to PSRAM. **Estimate:** PlatformIO reports 32.7% static internal RAM use after the diagnostics code (107,296 / 327,680 bytes), so the audit found no need to relocate existing queues, radio buffers, or small structures. SD and SX1278 driver buffers remain under their existing driver allocation rules. The IDF Wi-Fi/LWIP fallback option is enabled because the installed IDF supports it; runtime impact is **Not verified**.

No optional PSRAM self-test was added because no application allocation is being migrated. `CONFIG_SPIRAM_MEMTEST=n` disables the IDF startup memory-test loop; hardware verification must confirm the external memory before relying on it. No custom test touches live buffers.

## Runtime diagnostics

Added the additive `memory` object to `/api/state`; existing API fields and the `storage` object remain. It reports:

- `flash.configured_bytes_estimate`, detected flash bytes, running app address/partition size, and verified running image size when IDF can read its metadata.
- Internal 8-bit heap total/free/minimum-ever-free/largest block, clearly distinct from PSRAM.
- `psram.ok`, physical PSRAM bytes, free/minimum-ever-free/largest usable PSRAM heap block. Values are runtime reads, but no board measurements are available yet.
- Stack high-water bytes for main, radio, storage, HTTP server, history store, CLI, and captive DNS tasks. Zero means a task with that name is not running or could not be queried.
- Failed allocation callback count, reset reason, and current message-storage queue depth.

Allocation failures are counted through ESP-IDF's heap failure callback. The UART prints a boot summary and at most one memory line per minute while the CLI is active; it does not log each radio loop. Example format:

```text
I (..) memory: flash=16777216 psram.ok=true psram.bytes=8388608 internal.free=... psram.free=...
```

All `...` values above are placeholders, not measured results. The firmware does not claim a PSRAM measurement until this line/API has been observed on the board.

## Cache, pins, and behavior audit

- LoRa pins: SCK 12, MISO 13, MOSI 11, NSS 10, reset 9, DIO0 4. SD pins: CS 14, SCK 15, MOSI 16, MISO 17. None intersects GPIO 26â€“32 flash pins, GPIO 33â€“37 OPI PSRAM pins, strapping GPIO 0/3/45/46, or USB GPIO 19/20. No pin assignment changed.
- DIO0 is polled by the radio task; source has no GPIO ISR registration. The radio task remains the sole SX1278 owner. SD I/O remains in its lower-priority storage task and queue, outside radio path/shared mutex/ISR.
- NVS setup/name commits execute in the HTTP server task. Storage writes execute in the storage task. Both use `xTaskCreate`, and external stacks are disabled, so these stacks stay in internal RAM while flash cache may be unavailable. No PSRAM-resident buffer is handed to an ISR or driver.
- No application allocations were relocated. Existing SX1278 and SDSPI code does not explicitly allocate application DMA buffers in PSRAM.
- NVS namespace, keys, serialized format, LoRa packet/protocol/ACK behavior, HTTP contracts, SD records/recovery, and hardware wiring were not changed.

## Build and tests

### Build verified

- PlatformIO Core 6.2.0, Espressif32 platform 8.0.0, ESP-IDF 6.1.0, esptool 5.4.0.
- Baseline clean build command: `pio run -e esp32-s3-devkitm-1 -t clean`, then `pio run -e esp32-s3-devkitm-1`. Output: 981,853 / 1,048,576 bytes app (93.6%); 105,872 / 327,680 static RAM (32.3%). It reported board 8 MB / SDK 2 MB mismatch.
- Final build command: `pio run -e esp32-s3-devkitm-1`. Output: 1,000,857 / 4,194,304 bytes app (23.9%); 107,296 / 327,680 static RAM (32.7%). Board output identifies 16 MB. The built image file is 1,001,280 bytes. Build passed.
- App grew by 18,988 bytes (about 1.9% relative to the old image); static RAM grew by 1,424 bytes. These are build measurements, not runtime heap measurements.
- Generated flash args consistently specify 16 MB and 80 MHz; the bootloader/application transfer uses DIO while image mode value is QIO. Partition table is at `0x8000`, app at `0x10000`.
- Linker map reviewed with the Xtensa size tool: `.flash.text` 715,078 bytes, `.flash.rodata` 161,492 bytes, `.iram0.text` 100,555 bytes; embedded gzipped web UI is 5,451 bytes. Linked ESP-IDF Wi-Fi/network/crypto and application code dominate; no features were removed.

### Host tested / not verified

- **Not verified:** `make -C tests/host test` was requested but cannot run because Make and a native C compiler are not installed. Host tests did not execute.
- **Not verified:** No firmware was run on a board. The owner confirmed hardware type, but PSRAM initialization, measured size, heap diagnostics, QIO boot, LoRa, SD, web, and NVS persistence were not observed.
- `.git` metadata is absent, so branch/status and a commit could not be produced. No unrelated files were intentionally modified; the earlier status command confirmed this workspace is not a Git repository.

## Historical claims corrected

- Earlier docs called the board an 8 MB device based on the stock PlatformIO manifest. The owner-confirmed hardware is N16R8 with 16 MB flash; local board manifest now matches.
- Earlier docs cited a 2 MB generated SDK size and 1 MiB default app table. Those were stale build settings, not hardware limits. New defaults and generated config select 16 MB; the project table provides 4 MiB app capacity.
- Earlier 8 MB-only boot-log wording is superseded by the owner-confirmed board configuration for this environment. Other boards outside this env were not changed or verified.

## Hardware test plan â€” all Not verified

1. **Boot:** With the N16R8 attached, expect the memory boot line to report `flash=16777216`, `psram.ok=true`, and approximately `psram.bytes=8388608`; check boot logs for PSRAM errors and decode the flashed table. Fail if PSRAM-enabled build panics/reboot-loops or actual flash/table differs.
2. **Memory:** Query `/api/state` and validate `memory.psram.ok`, heap fields, and stack fields. If using a separate temporary PSRAM self-test, allocate/fill/verify/free a fresh 64 KiB buffer in a debug-only build. Compare free heaps before/after and induce a failed allocation only in a controlled lab; node must remain operational.
3. **Regression:** After the documented bootloader/table/app write, verify NVS identity remains unchanged; test LoRa TX/RX/ACK between nodes, SD history persistence/recovery, web UI, and existing API fields.
4. **Load:** Several clients poll and send for an extended period. Capture minimum-ever internal/PSRAM heap, largest blocks, and task stack high-water values; ensure no declining trend and that storage/allocation faults do not block radio work.
5. **Flash-write safety:** Change display name while traffic is active; verify no crash and radio continues. Do not place flash-writing task stacks or ISR data in PSRAM.
6. **Recovery:** Reboot normally and verify NVS plus SD recovery. Do not erase NVS or format the SD card.

## Remaining risk and next steps

The firmware build and generated partition layout are verified, but PSRAM electrical compatibility, QIO timing, runtime heap values, stack margins, and behavior after migration are **Not verified**. Manually review this report, then when ready run the documented normal PIO upload (no full-chip erase); afterwards execute the hardware plan and capture `/api/state` plus UART memory lines. If QIO or 80 MHz is unstable on the actual module, return to a conservative speed/mode based on observed hardware evidence.
