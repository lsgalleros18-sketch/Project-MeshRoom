# MeshRoom hardware validation

This runbook records checks that host tests cannot prove. Keep each result as
**Pending** until it has been observed on physical hardware; attach the serial
log and firmware revision to each completed run.

## Run record

- Date / operator:
- Firmware commit / build:
- Board and radio module per node:
- Antenna and power supply:
- Test location and approximate separation:
- Result: Pending / Pass / Fail
- Evidence location:

## Checks

### 1. Internal LittleFS partition and flash broadcast ring

The partition table uses a 2 MiB `littlefs` data partition at `0x410000`
(subtype `littlefs`), after the 4 MiB app at `0x10000`; verify the flashed
image matches `partitions.csv` before running these checks.

1. Boot the node and record the storage state and free bytes from `/api/state`.
   A healthy mount reports `mounted`, `mounted=true`, and `writable=true`.
2. Over USB serial, run `storage flash-test`. It writes a temporary 512-byte
   pattern to LittleFS, syncs it, reads and compares it, removes the file, and
   confirms the file is gone. Record the full `[STORAGE]` result line.
3. Send one private message and one broadcast, then reboot normally. Confirm
   recovered messages appear in the browser and record `recovered_count` and
   `recovered_skipped` from `/api/state`.
4. Check the flash broadcast ring: the newest broadcast records are stored in
   `/littlefs/meshroom/broadcasts_NNNNNNNN.jsonl` (six segments of up to 100
   records each, rotated so the newest 500 broadcasts are kept). Send enough
   broadcasts to cross a segment boundary, reboot, and confirm the newest
   broadcasts recover and older ones beyond 500 are gone.
5. Boot with no microSD card inserted. Confirm `/api/state` still reports
   `mounted=true` and `writable=true`, send broadcasts, reboot, and confirm
   they recover from LittleFS. Insert a card and confirm SD archiving resumes;
   a missing card must only log a warning and never stop messaging or flash
   history.
6. To exercise first-format behavior on a disposable device, erase only the
   `littlefs` partition listed in `partitions.csv`, reboot, and verify the node
   mounts and creates a fresh filesystem. This erases all stored history on
   that device; never erase a partition based on a stale offset.
7. Power-cut during an archive append only on a disposable device. Reboot and
   verify recovery skips/truncates the torn tail and later messages persist.

### 2. Two-node radio and operator settings

1. Set both nodes to the same frequency and transmit power using `radio freq`
   and `radio power`; reboot each and confirm the applied values with `radio`
   and `/api/radio`.
2. Confirm the boot log reports `self-test ... ready=1 settings_ok=1` on both.
   Exchange broadcasts and private messages in both directions; record ACKs,
   delivery status, RSSI, and any drops. Repeat at the intended operating
   distance and with one node rebooted.
3. Keep SF7/BW125/CR4/5 fixed. Do not change frequency or power on only one
   node during the exchange.

### 3. Physical reset and LED

1. Hold BOOT for about 4 seconds. Observe that the LED stays off, release
   before 5 seconds, and confirm the node does not factory-reset. A 3-second
   hold opens the first-admin claim window for 2 minutes after release.
2. Hold BOOT for at least 5 seconds. Observe the LED turn green at 5 seconds,
   then release. Confirm reset starts on release, the device restarts in setup
   mode, and LittleFS history is cleared.

### 4. Flash and memory stability

1. Capture `/api/state` before sustained traffic and note internal heap,
   PSRAM, largest free blocks, allocation failures, storage write errors,
   queue drops, and reset reason.
2. Run normal two-node traffic for at least 30 minutes, polling `/api/state`
   periodically. Reboot and repeat the captures.
3. Pass when allocation failures, unexplained resets, storage write errors,
   and queue drops do not increase; free memory remains stable after traffic
   settles and persisted history still recovers.

## Current limits

`storage flash-test` checks LittleFS write/read/delete on the mounted partition;
it does not prove power-cut recovery, ring rotation past 500 broadcasts, SD-less
recovery or first-format behavior. Those checks, two-node RF operation, physical
button/LED behavior, and long-run stability remain hardware-only observations.
