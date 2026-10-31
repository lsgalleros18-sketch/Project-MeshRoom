# microSD self-test implementation report

## Result

**Implemented:** Settings now offers Quick (64 KiB) and Full (1 MiB) tests through the existing storage worker. Results are RAM-only and expose per-step results, metrics, likely-cause hints, and the production storage status. No flash, NVS, radio, LoRa queue, or existing message/log file is accessed by the self-test.

The test uses four fixed scratch filenames under `/sdcard/meshroom/selftest/`, a single 4 KiB internal buffer, 4 KiB write/read slices, 10/30-second total limits, and a 10-second cooldown. Formatting remains disabled. When production storage is unavailable, the worker makes one probe mount attempt; a successful probe cleans the scratch files, unmounts and frees SPI, and tells the user to reboot to resume persistence. Probe mode does not run message recovery or change production storage status.

## Files changed

- `src/mesh_storage.c`, `src/mesh_storage.h`: test status/start API, storage-queue event, worker state machine, fixed scratch operations, bounded probe, cleanup, diagnostics, cooldown, and failure/warning handling.
- `src/mesh_sdtest_core.c`, `src/mesh_sdtest_core.h`: deterministic pattern, mismatch reporting, throughput math, and hint text.
- `src/mesh_web.c`: additive GET/POST endpoints, strict mode-only body parser, bounded JSON output and HTTP result codes.
- `src/web/index.html`, `src/web/app_gz`, `src/web_assets.c`: Settings UI and regenerated embedded page.
- `src/CMakeLists.txt`, `tests/host/Makefile`, `tests/host/test_sdtest.c`: build registration and pure-helper host test source.
- `STAGE4.md`, `STORAGE_IMPLEMENTATION_REPORT.md`: storage behavior and API notes.
- `SD_SELFTEST_REPORT.md`: this report and hardware checklist.

## API and UI behavior

- `POST /api/storage/test` accepts only `{"mode":"quick"}` or `{"mode":"full"}` in a request of at most 64 bytes. It responds immediately with `202 {"test_id":N}`. Invalid input is `400`, busy/recovery/queue-full is `409`, cooldown is `429` with `Retry-After`, and a stopped/unavailable storage task is `503`.
- `GET /api/storage/test` returns bounded, escaped status, progress, all 12 steps, card and filesystem metrics, summary, result, and hint. Product names are sanitized; card serials are omitted.
- Settings displays current `/api/state.storage`, pin/clock/mount details from the API config step, Quick and Full buttons, rates, card/filesystem details, progress and step descriptions. User-visible firmware strings are assigned through `textContent`.
- A reboot during a test returns the endpoint to `idle` or `unavailable`; the user can start a new test. The result is not persisted across reboot.
- Expected Quick-mode `fileops` skip does not turn a passing quick test into a warning. Low free space and slow throughput warn without degrading storage. Actual test I/O and cleanup failures follow the storage failure policy.

## Build and test evidence

### Passed

- **Build verified:** baseline command `& 'C:\Users\ODLLY\.platformio\penv\Scripts\pio.exe' run -e esp32-s3-devkitm-1` succeeded before this feature. Baseline app usage was 1,000,857 / 4,194,304 bytes and static RAM was 107,296 / 327,680 bytes.
- **Build verified:** final command `& 'C:\Users\ODLLY\.platformio\penv\Scripts\pio.exe' run -e esp32-s3-devkitm-1` succeeded with no source warnings. Final app usage is 1,019,377 / 4,194,304 bytes (24.3%); static RAM is 109,376 / 327,680 bytes (33.4%).
- **Implemented:** pure helper tests cover deterministic output and pattern blocks, clean compare, two bit flips and mismatch offset/count, throughput math, zero elapsed time, and a hint string.
- **Build verified:** embedded assets were regenerated with `& 'C:\Users\ODLLY\.platformio\penv\Scripts\python.exe' src/web/build_asset.py`.
- **Build verified:** Python `gzip.decompress(src/web/app_gz) == src/web/index.html` round-trip check passed. Raw HTML is 20,860 bytes; gzip asset is 6,674 bytes. Compared with the pre-change asset (20,261 raw / 6,540 compressed), the delta is +599 raw and +134 compressed bytes.
- **Implemented:** inspected the installed ESP-IDF SDSPI FAT mount failure path: format-on-failure is false; failed mount cleanup deinitializes the host/card path, and this component frees the SPI bus before returning. Successful probe cleanup explicitly unmounts and frees SPI.

### Could not run / Not verified

- **Not verified:** `make -C tests/host test` could not run because `make` is not installed. No native `cc`, GCC, Clang, or MSVC compiler was available, so the host test executable did not run. The helper test is not reported as Host tested.
- **Baseline:** the same exact host command, `make -C tests/host test`, was attempted before implementation and failed for the same missing-`make` reason; it did not produce a baseline host-test result.
- **Not verified:** No native fake-backend runner was added for card removal, read-only/full media, short writes, timeout, stale-file cleanup, cleanup failure, or queue-load scenarios. No host HTTP handler tests were added.
- **Not verified:** No browser/headless browser was available. UI interactions, mobile layout, polling through reboot, offline states, and the mocked XSS rendering check were not exercised. Strings are rendered with `textContent` by code inspection only.
- **Not verified:** No physical ESP32, card, power, wiring, LoRa traffic, or persistent message test was performed. The 10/30-second limit cannot bound a synchronous driver call that itself stalls; actual card behavior must be checked.
- **Not verified:** UI manual checks to perform: open Settings on desktop and mobile; inject `<img src=x onerror=alert(1)>` through a mocked GET response and confirm it appears literally; confirm buttons disable during running/cooldown; disconnect/reconnect Wi-Fi; reboot mid-test and confirm the page offers a fresh run.
- **Not verified:** Runtime stack high-water and heap measurements were not taken. **Estimate:** the sole test data buffer is 4,096 bytes from internal heap; the static result struct is approximately 1,976 bytes (12 step entries included), excluding HTTP stack and allocator overhead.
- **Not verified:** `git status --short --branch` reports this directory is not a Git repository. No baseline diff could be preserved and no milestone commits could be made.

## Hardware procedure (all Not verified)

1. With a known-good FAT32 card, run Quick and Full; check readback, plausible throughput, and absence of scratch files.
2. Exchange LoRa messages during Full; confirm messaging remains responsive, persists, and reports no queue drops.
3. Boot without a card, insert one, run the test; verify successful probe, unchanged production storage state, SPI cleanup, and reboot-to-resume guidance.
4. Run with no card inserted; verify a clear no-card/wiring/power likely hint and no crash or hang.
5. Pull the card mid-test; verify a failure result, responsive node, and responsive web page.
6. Try unformatted, exFAT, and NTFS media; verify no format or other card mutation and a likely filesystem hint.
7. With board power off, disconnect CS or MISO; verify sensible failure classification.
8. Repeat on both nodes; verify each card, Node ID, Display Name, NVS identity, and messaging history remain independent and intact.

## Remaining verification and risks

- Run the host suite and add/run the fake-backend worker and HTTP tests on a machine with a native C compiler and Make.
- Exercise the Settings page in a browser, including mobile sizing, literal HTML injection strings, offline/reconnect, cooldown, busy state, and reboot mid-test.
- Perform the hardware procedure above. Confirm module supply and logic requirements from the actual SD breakout documentation; firmware cannot identify those electrically.
- The probe intentionally does not enable persistence after it succeeds. A reboot is required to start normal mount/recovery.
- Storage self-test is unavailable before `mesh_storage_init`, including unconfigured/NVS-error startup, by design; startup ordering is unchanged.
- No format, NVS erase, card flash, or firmware flash was performed.

## Settings factory-reset addendum (2026-10-30)

Settings now has a separately confirmed factory reset. `POST /api/factory-reset` accepts only a small `{"confirm":"RESET"}` body and returns `202` immediately; a background task asks the storage worker to close files and delete app-owned message/log files plus the persistence-gap marker and fixed self-test files, then erases the NVS partition and reboots into setup mode. Other SD-card folders/files and firmware partitions are preserved. If SD is unavailable, NVS still resets and the UI/serial log says SD contents remain on the card. A storage cleanup error prevents NVS erasure and reports a failed reset. Power loss between SD cleanup and NVS erase can leave history cleared while identity remains; retry the reset after reboot.

The AP is open and this route has no authentication. The typed confirmation prevents accidental presses but does not prevent another connected user from calling the endpoint.

- **Build verified:** `pio run -e esp32-s3-devkitm-1` passed after adding the reset path. App usage is 1,023,445 / 4,194,304 bytes; static RAM is 109,392 / 327,680 bytes.
- **Asset verified:** gzip round-trip passed; Settings page is 22,590 bytes raw / 7,118 bytes compressed.
- **Not verified:** `make -C tests/host test` remains unavailable because `make` and a native C compiler are absent. An assert-based test was added for safe SD directory-entry names but was not executed.
- **Not verified:** No browser or hardware reset test was performed. Confirm that an available SD loses only the app-owned message/log files, an unavailable SD is clearly reported, NVS identity is erased, and the setup AP returns after restart.
