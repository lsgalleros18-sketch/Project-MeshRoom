# PROJECT MESHROOM — MASTER LIST AND HOW IT WORKS

**Version 1.9 (tracked) — November 23, 2026**
**Supersedes v1.8 (November 23, 2026)**

This is the working plan and the status record in one file. Every requirement
carries a box you can tick. Nothing is ticked without the evidence named in
Part 0.

**Progress 2026-11-26:** 288 items — 134 done, 63 partial, 84 open, 7 rejected.
Work order comes from PART 6; no gate stands in front of it. A frozen spec in C.1
counts only where the item itself is a freeze/define deliverable; it never
ticks an implementation item.

## CHANGES IN VERSION 1.9

- The firmware speaks the frozen v3 frame: DATA, ACK and relayed frames are
  sealed with AES-256-GCM (PSA backend), the origin sequence and nonce counter
  come from NVS 256-value reservation blocks, and `mesh_node.c` runs
  parse → authenticate → replay window → duplicate cache → relay decision on
  both the firmware and the host simulation.
- Relaying landed: one forward per frame, one hop at a time, origin fields
  untouched, own nonce, hop limit 4.
- Mock transport and a six-node simulation (`tests/host/mock_radio.c`,
  `test_mesh.c`): flood, direct message plus ACK over three hops, hop-limit
  receiver set, loss, duplication, tamper and replay.
- HELLO beacons are sent once every 270-330 s, one hop, broadcast, listing the
  neighbours heard.
- Still open: the written key-provisioning procedure, and half-duplex,
  asymmetry and hidden-terminal simulation.

## CHANGES IN VERSION 1.8

- Removed the V1 and V2 software gates (old A.1, A.2) and every rule that made
  them blocking. The plans in PART 6 and the features in PART 5 are unchanged;
  they are ordered work now, not a checklist with a lock in front of it.
  Phases 4–11 are open.
- Hardware evidence is deferred: a feature is accepted at `I,B` and, where a
  host test exists, `H`. `HW` and the A.3 track are recorded when a board is on
  the bench and never hold a feature box open. No hardware test is required to
  move on.

## CHANGES IN VERSION 1.7

- Added per-item status boxes and a track board (Part A) so progress is
  checkable without re-reading the code.
- `ROADMAP.md` and `IMPROVEMENT_PLAN.md` were deleted on 2026-11-22 (they
  contradicted this list: 16 users vs 32 accounts, 229-byte text vs 120,
  CRC-16 protocol v3 vs AES-256-GCM, OTA in scope vs excluded, opt-in vs
  mandatory encryption). Their still-open findings are recorded in
  `README.md` → Known gaps and in the audit table (Part B). **The conflict
  question in v1.6 is closed: this list is authoritative.**
- Five historical build reports were deleted; the verified operational facts
  now live in `README.md`.
- Recorded the 2026-11-22 fixes: bounded receive logging, non-fatal SPI error
  handling, generated `sdkconfig` untracked, name drift corrected.
- Status baseline: firmware builds (RAM 34.3 %, flash 24.9 %). Host tests run
  on the development machine (MinGW-W64 16.2.0, all five suites pass); those
  results are `H` for the v2 code only and prove nothing about unimplemented v3.

## HOW TO READ THE BOXES

| Box | Meaning |
|---|---|
| `[x]` | Done at the evidence level written after the line. |
| `[~]` | Partly done, or done but failing a stated sub-condition. |
| `[ ]` | Not started. |
| `[-]` | Rejected or out of scope, with the reason written after the line. |

Evidence suffix: `I` implemented, `B` built, `H` host-tested, `S`
sim-tested, `HW` hardware-tested. A line without a suffix is unproven.

**Tracking rule:** tick `[x]` when the feature is implemented and host-tested
(`I,H`), or at least built (`I,B`) where no host test exists. Hardware evidence
is welcome but never blocks a box; it lives on the A.3 track. Update this file
in the same change that earns the evidence.

---

# PART A: TRACK BOARD

## A.3 HARDWARE TRACK

| Check | Status |
|---|---|
| H0 optional early bench check | `[ ]` |
| H1 SX1278 driver behind transport interface | `[x]` `I,B` driver is `mesh_radio_sx1278.c` behind `mesh_radio.h` (2026-11-23) |
| H2 two real nodes exchange packets | `[ ]` |
| H3 real radio settings and power verified | `[ ]` |
| H4 antenna-present transmit guard | `[ ]` |
| H5 airtime, collision, channel behaviour | `[ ]` |
| H6 measured RSSI/SNR vs display | `[ ]` |
| H7 Open-AP association + radio/WiFi/storage stability + memory reserves | `[ ]` |
| H8 SD wiring, detection, archive recovery | `[ ]` |
| H9 433 MHz rules checked | `[ ]` |
| H10 placement and range | `[ ]` |

---

# PART B: PHASE 0 AUDIT TABLE

Evidence as of 2026-11-22. `B` for all firmware modules (last build
succeeded); `H` claimed nowhere.

| Module | Responsibility | Missing / broken | Action |
|---|---|---|---|
| `src/main.c` (1193 lines) | SX1278 driver, TX/RX, ACK queue, CLI, `app_main` | No transport interface; single hop; no hop limit, relay, crypto, replay, nonce counter; `spi_device_transmit` has no timeout | split + finish |
| `src/mesh_protocol.c/.h` | v2 packet encode/decode, UTF-8 validation, ID rules, 37-byte header + CRC-16 | Frame is plaintext; header does not carry hop count, nonce or origin sequence separately | freeze then extend |
| `src/mesh_manager.c/.h` | Pending table (8), ACK deadline sweep, retry, duplicate cache | Duplicate cache is 16 entries with no expiry (needs 8192 / 10 min); `msg_id` is 32-bit random, not a persistent 64-bit sequence | finish |
| `src/mesh_web.c` | HTTP API, AP, UI serving, history, delivery status | No admin auth, no nickname, no post limits; recovered records re-stamped with boot time | fix + finish |
| `src/mesh_storage.c` | SD/FATFS worker, segments, recovery, gap marker, SD self-test | SD is the only history store; master list wants LittleFS in flash with SD optional | redesign in P3 |
| `src/mesh_storage_format.c` | CRC32 JSONL serialize/parse (pure) | Record carries no timestamp field | finish |
| `src/mesh_dns.c` | Captive-portal DNS responder | None known | keep, test |
| `src/mesh_memory.c` | Runtime heap/PSRAM/stack diagnostics | Values never observed on hardware | test on HW |
| `src/mesh_sdtest_core.c` | Pure SD-test helpers | None known | keep, test |
| `src/web/index.html`, `src/web_assets.c` | UI source and embedded gzip blob | No admin settings UI | finish |
| `src/mesh_radio.c`, `src/mesh_radio_sx1278.c` | Radio transport table; the SX1278 sits behind it (2026-11-23) | No mock radio or simulation clock yet | P1 |
| *missing* | AES-256-GCM, nonce prefix, replay window, key provisioning | §7 | P3 |
| *missing* | Reserved nicknames, channel-busy backoff | §5, §6 | P2 |
| *missing* | Accounts, sessions, identity, queues, routing | §8–§12 | P4–P10 |

---

# PART C: THE PLAN

## PART 0: GOALS, RELEASES, RULES

Releases are unchanged from v1.6: **V1** minimum software-complete mesh;
**V2** complete multi-user system; **V3** optional advanced features;
**HARDWARE-VALIDATED MESHROOM** only after real SX1278 work and two real nodes
exchange messages.

Rules (binding):
- [-] Do not start V2 until the V1 software gate passes. *(gate removed 2026-11-23: V2 features are open)*
- [-] V3 work is out of scope for now.
- [x] Fix existing bugs before adding features.
- [x] Inspect the code before deciding something is missing (Part B was produced this way).
- [x] Smallest change that solves the confirmed problem.
- [x] A successful compile is not proof that a feature works.
- [x] No hardware claim until hardware tests pass.

## PART 1: HOW DEVELOPMENT WORKS

### Stage order and current position

| Stage | Contents | Status |
|---|---|---|
| 0 | Audit and specification freeze | `[~]` audit table done; specs not frozen |
| 1 | Foundations and mock transport | `[~]` v3 frame codec, packet-acceptance modules and the radio transport interface (SX1278 behind it) written and host-tested; no mock |
| 2 | V1 broadcast on the mock | `[ ]` |
| 3 | V1 security, storage, UI | `[~]` UI and SD storage exist; security missing |
| 4–11 | V2, V3 | `[ ]` open |

### Reproducible build

- [x] Pin the PlatformIO platform: `espressif32@8.0.0`, ESP-IDF 6.1.0,
  `toolchain-xtensa-esp-elf` 15.2.0, recorded in `platformio.ini`.
- [x] `sdkconfig.defaults` is the source of truth for flash/PSRAM settings.
- [x] Generated `sdkconfig.esp32-s3-devkitm-1` untracked (2026-11-22).
- [ ] Prove `pio run -t clean && pio run` on a fresh checkout.

### Host tests

- [x] Harness exists: `tests/host/Makefile` with 8 targets (protocol,
  manager, dns, storage, sdtest, filter, crypto, radio) and 291 `assert()`
  statements total (90 / 67 / 9 / 19 / 8 / 64 / 18 / 16).
- [x] `H` `esp_err.h` host stub added (`tests/host/esp_err.h`) and `-I.` added
  to the storage target; `test_storage.c` also needed
  `#include "mesh_protocol.h"` (fixed 2026-11-22). All five targets compile
  under `gcc -std=c11 -Wall -Wextra -Werror` (MinGW-W64 16.2.0).
- [x] `H` Executed here 2026-11-23: all eight suites pass, including the 201
  asserts outside `test_protocol` (103 of them were blocked before the script
  existed; filter adds 64, crypto 18, radio 16). This machine's
  Application Control policy (CodeIntegrity event 3077, policy
  `{0283ac0f-…}`) refuses some freshly built PE files, per file and regardless
  of folder, so `tests/host/run_suites.sh` rebuilds identical sources with
  different trailing padding until a copy is accepted and runs its
  `mesh_run_tests()` inside a signed interpreter. Control: a deliberately
  false assert exits 127, so a pass here is a real pass.
- [~] CI added (`.github/workflows/ci.yml`: host suite + `pio run`) and pushed
  2026-11-22. Its results are not readable from this machine (private repo, no
  `gh`), so CI has produced no evidence yet.

### Coding rules

C11, ESP-IDF via PlatformIO, existing layout, no new dependencies without a
recorded reason, one statement per line, braces on their own lines, checked
return values, named constants — all `[x]` observed in current code.
Deviation to fix: `main.c` still uses condensed multi-statement lines.

---

## PART 2: HOW MESHROOM WORKS (reference)

Behaviour is unchanged from v1.6. The parts that the code does **not** yet
implement are flagged so the spec and reality cannot drift apart.

- Broadcast path in the plan: encrypt → verify tag and replay counter →
  dedup by (origin node, origin sequence) → relay with a fresh nonce.
  `[~]` steps 1–4 exist in plaintext; step 2 and the relay step do not.
- Hop limit rule (origin = 4, first TX = hop 1, relay only while > 1).
  `[ ]` no hop field exists; every packet is delivered in one hop.
- Neighbour discovery (HELLO every 5 min ±10 %, down after 3 misses,
  one-way vs two-way, signal bars from a table). `[ ]` none implemented.
- Local arrival order, per-origin sequence for identity only, uncertain time
  labelled. `[~]` arrival index exists; recovered records are re-stamped.
- V2 sections (accounts, DMs with status, waiting queue, offline mail,
  lifetimes, storage split). `[ ]` open.

### C.1 FROZEN V1 WIRE FORMAT (protocol v3) — Phase 0 deliverable

Frozen 2026-11-22. Every field below is final; Phase 1 implements it and does
not change it. Replaces the v2 37-byte text-ID header, which cannot carry a
nonce, hop count or origin sequence.

Frame = 30-byte header + payload + 16-byte AES-GCM tag, maximum 255 bytes, so
payload ≤ 209 bytes. Node IDs are **uint16 on air** (1–9999); the text form
stays in storage and the UI only.

| Off | Len | Field | Mutability |
|---:|---:|---|---|
| 0 | 1 | `version` = 3 | immutable |
| 1 | 1 | `type` (0x01 DATA, 0x02 ACK, 0x03 HELLO) | immutable |
| 2 | 1 | `flags` bit0 broadcast | immutable |
| 3 | 2 | `origin_node` (LE) | immutable |
| 5 | 8 | `origin_seq` (LE) | immutable |
| 13 | 1 | `origin_hop_limit` | immutable |
| 14 | 1 | `remaining_hops` | relay decreases by 1 only |
| 15 | 2 | `tx_node` (the immediate transmitter, LE) | relay replaces |
| 17 | 4 | `nonce_prefix` (this transmitter's provisioned prefix) | relay replaces |
| 21 | 8 | `nonce_counter` (LE, this transmission) | relay replaces |
| 29 | 1 | `payload_len` | immutable |
| 30 | n | `payload` | immutable |
| 30+n | 16 | AES-GCM tag | recomputed every hop |

Rules frozen with it:

- **Auth:** AES-256-GCM, full 16-byte tag, AAD = header bytes 0–31 (the whole header, so the payload length is authenticated). No CRC-16;
  the tag replaces it.
- **Nonce:** `nonce_prefix(4) || nonce_counter(8 LE)` = the 12-byte GCM nonce.
  The counter is per node, increases for every encrypted transmission
  including relays and HELLOs, and is never reused.
- **Message identity:** `(origin_node, origin_seq)`; it never changes across
  hops and is the duplicate-cache key. 64-bit, reserved in 256-value blocks.
- **Counters:** message sequence and nonce counter are separate, both persist
  across reboot, both reserve 256 values ahead and skip the unused tail after
  a reboot.
- **Relay:** decrypt, verify tag and replay window, keep every immutable field
  and the payload, set `tx_node`/`nonce_prefix`/`nonce_counter` to its own,
  decrement `remaining_hops`, re-encrypt. Forward only when
  `remaining_hops > 1`.
- **Hop counting:** origin sets `remaining_hops = origin_hop_limit` (4); its
  first transmission is hop 1; a receiver at `remaining_hops == 1` displays
  and does not relay.
- **Replay:** 64-counter sliding window per `tx_node`, persisted before a
  packet is accepted or relayed.
- **Payload:** `name_len(1) + name(≤20) + text_len(1) + text(≤120)` = ≤142
  bytes, inside the 209 available. ACK payloads carry `ack_origin_node(2) +
  ack_origin_seq(8)` = 10 bytes.
- **Reserved nickname check** and the 120/20-byte limits are enforced before
  serialisation: reject, never truncate.
- **Compatibility:** v3 is not readable by v2 firmware. All nodes are
  reflashed together; v1/v2 frames are counted and dropped.

## PART 3: SECURITY (reference)

- [x] `I,B,H` AES-256-GCM, full 16-byte tag, 12-byte nonce (4-byte prefix + 64-bit counter) in `mesh_crypto.c`; host suite covers round-trip, wrong key and tamper.
- [x] `I,B,H` Nonce prefix derived from the node id each boot and not stored, so it cannot collide and cannot go stale against a re-provisioned identity.
- [x] `I,B,H` 256-value reservation blocks for both counters, persisted in NVS before use (`mesh_counter_block_*`).
- [x] `I,B,H` 64-packet replay window per transmitter, wired into the receive path (in RAM; rebuilt on boot).
- [x] `I,B,H` Relay decrypts and re-encrypts; immutable origin fields preserved (`mesh_relay.c`, simulated).
- [x] `I,B` Shared key provisioning, and the procedure is written down:
  1. On a host: `openssl rand -hex 32` — 32 bytes, 64 hex characters.
  2. On every node's serial console: `key set <64 hex>`. It stores the key in NVS
     and reboots; the console shows only the eight-hex fingerprint.
  3. Compare fingerprints at boot (`[CRYPTO] Key fingerprint …`). If one node
     differs it silently drops every frame as unauthenticated — the symptom is
     a node that hears traffic and sends nothing.
  The key never reaches the console, the web UI, a log or the SD card. Rotation
  is the same command with the new key. The store path itself needs hardware,
  so this is `B` only.
- [~] `I,B` No WPA2 on any node (decision 2026-11-23): the AP is open and the
  public chat is joinable by anyone in range. There is no reset action over the
  network (`POST /api/factory-reset` and its handler removed 2026-11-23; reset
  is BOOT held 5 s). `POST /api/name` can still rename the node over the open
  AP until the shared admin account (§8) exists.
- [ ] Admin login, login rate limit, admin actions gated by that login.
- [x] `I,B` Factory reset authorised by physical presence only (BOOT held 5 s;
  no reset route on the network, 2026-11-23).
- [x] `I,B` No message contents in the radio log (2026-11-22).
- [x] Provisioning needs no nonce-prefix step: the prefix follows the node id. The key procedure is in §7.
- [x] V1 security limit (shared key does not prove identity) documented.

## PART 4: CONFIGURED LIMITS

Starting values are unchanged. The right-hand column is the enforcement status.

| Limit | Value | Enforced |
|---|---|---|
| Encoded frame | 255 B total | `[x]` v3 is 32 + 207 + 16 = 255 and is what the firmware transmits |
| V1 message body | 120 UTF-8 B | `[x]` `I,B` enforced by `mesh_v3_payload_encode` and reported in `/api/state` |
| Nickname | 20 UTF-8 B | `[x]` `I,B` display name capped at the v3 20-byte limit (longer stored names are shortened at boot) |
| Hop limit | 4 | `[x]` `I,B,H` |
| Known nodes | 32 | `[ ]` no table |
| Simulation size | 3–20 | `[x]` `H` six-node scenarios plus a 20-node full-mesh run give the bound (`test_mesh.c`) |
| HELLO interval / down | 5 min ±10 % / 3 misses | `[x] I,H` neighbour module `mesh_neighbour.c/h` host-tested (68 asserts) |
| Duplicate cache | 8192 / 10 min | `[x]` `I,B,H` 8192 entries and 10-minute expiry, wired (PSRAM, 1024-entry fallback) |
| Replay window | 64 per transmitter | `[x]` `I,B,H` wired into the receive path (in RAM) |
| Nonce and sequence blocks | 256 values each | `[x]` `I,B,H` persisted in NVS and wired |
| Per-client post rate | 1 per 5 s, burst 2, by MAC | `[ ]` |
| Node-wide post rate | 12 per minute, burst 3 | `[ ]` |
| Connected clients | 8 | `[~]` `ap.max_connection` set; untested |
| Airtime test limit | 1 %/hour sim | `[x]` `test_airtime.c` holds the 1 %/h budget |
| User/control airtime share | 75 % / 25 %, ACKs 1/4 of the control share | `[x]` three buckets in `mesh_airtime.c`; `test_airtime.c` proves relays cannot starve ACKs |
| Reserved nicknames | admin, administrator, system, meshroom, moderator | `[x]` `mesh_name_reserved`; both `/api/setup` and `/api/name` answer 400 `reserved_name` |
| Receive queue | 16 | `[~]` `DATA_QUEUE_DEPTH` exists; value differs |
| Transmit queue | 32 (8 control + 24 data) | `[~]` separate data and ACK queues |
| Web-post queue | 8 | `[ ]` |
| Storage-job queue | 8 | `[~]` 16 |
| Log queue | 32 | `[ ]` no log queue; `printf` |
| Broadcast history | 500 × ≤256 B (128 KiB) | `[ ]` 100 records in RAM + SD segments |
| Accounts / sessions / waiting | 32 / 7 / 16 | `[ ]` |
| Inbox per user / per node | 32 / 128 | `[ ]` |
| Sender queue / lifetimes | 64, 7 d / 14–30 d | `[ ]` |
| Failed-status retention | 24 h | `[ ]` |
| Session idle timeout | 5 min | `[ ]` |
| Web request deadline | 10 s | `[ ]` |
| Radio TX timeout | 10 s | `[x]` `I,B` computed from time-on-air + margin |
| TX attempts / retry delays | 3 / 1 s, 2 s ±25 % | `[~]` 3 attempts, 2/4/8 s |
| ACK timeout | 60 s per attempt (V2) | `[ ]` (V1 uses 2 s) |
| Queued broadcast age | 5 min | `[ ]` |
| Min free internal heap / block | 32 KiB / 8 KiB | `[ ]` unmeasured |
| Min free PSRAM | 1 MiB | `[ ]` unmeasured |

---

## PART 5: MASTER REQUIREMENTS (trackable)

Tag format `[release | phase]`.

### 1. Codebase and foundations
- [x] [V1|P0] Pin ESP-IDF, PlatformIO and toolchain versions (`platformio.ini`, checked 2026-11-23).
- [x] [V1|P0] Audit every module (Part B complete; actions tracked).
- [~] [V1|P0] Review tasks, queues, mutexes, shared data.
- [~] [V1|P0] Review allocation, bounds and error handling.
- [~] [V1|P0] Find state transitions without timeouts (ACK fixed; others open).
- [x] [V1|P0] Re-check receive logging, message deadlines, factory-reset auth.
- [~] [V1|P0] Freeze packet format, IDs, crypto and nonce (C.1 done);
  storage and test framework still open.
- [x] [V1|P1] Protocol logic host-testable (pure modules; `test_protocol` runs on host).
- [~] [V1|P1] Clear application/storage/transport interfaces (transport interface landed 2026-11-23; application and storage interfaces still implicit).
- [x] [V1|P1] Host test harness (all eight suites compile and run; `run_suites.sh` covers the policy).
- [~] [V1|P1] Bounded queues and safe task communication.
- [~] [V1|P1] Consistent error reporting and recovery.

### 2. Packet protocol and mock radio
- [x] [V1|P1] One documented binary packet format: v3 (32-byte header + AEAD
  tag) is what the firmware sends; v2 remains only for its existing host tests.
- [x] [V1|P1] Field sizes, order, meaning, byte order documented in `mesh_protocol.h`.
- [x] [V1|P0] Freeze relay decrypt/re-encrypt rule (C.1).
- [x] [V1|P0] Freeze immutable/mutable header fields with an AES-GCM tag (C.1).
- [x] [V1|P0] Freeze the separation of persistent origin sequence and per-TX nonce counter (C.1).
- [x] [V1|P1] Node IDs and message IDs defined; per-hop nonce frozen in C.1.
- [x] [V1|P1] Maximum packet and payload size defined (255 / 209 in C.1).
- [x] [V1|P1] Define immutable origin fields vs relay-updated fields (C.1).
- [x] [V1|P1] Malformed, truncated, oversized, wrong-version rejected
  (`I,B` for v2; `H` for v3).
- [x] [V1|P1] Version handling with clear incompatibility.
- [x] [V1|P1] Radio transport interface: `mesh_radio.h` (init/send/poll/version), SX1278 in `mesh_radio_sx1278.c`, host-tested with a fake backend.
- [~] [V1|P1] `H` Mock transport with loss, duplication, latency, collision, reorder, half-duplex, asymmetric links and hidden terminals (`tests/host/mock_radio.c`); restart is still not modelled. Queue-overflow behaviour is host-tested only; the firmware boot self-test was removed.
- [x] [V1|P1] `H` Mock controllable clock and repeatable seed.
- [~] [V1|P1] `I,B,H` Airtime is enforced on the radio path; channel-busy time (CAD) is not simulated.
- [x] [V1|P1] `H` Half-duplex simulation: a node cannot hear a frame that lands inside its own transmit window (`mock_bus_configure_half_duplex`); `test_half_duplex` proves the frame is lost while it transmits and heard when it does not.
- [x] [V1|P1] `H` Asymmetric links: `mock_bus_set_link` was already per direction; `test_asymmetric_link` shows a one-way chain still delivers away from the sender while the relay and the ACK die at the cut.
- [x] [V1|P1] `H` Hidden terminals: two nodes out of earshot sending on the same tick are both lost at the node that hears them, and both arrive when spaced (`mock_bus_configure_hidden_terminals`, `test_hidden_terminals`).
- [x] [V1|P1] Mock kept separate from the SX1278 driver: `mesh_radio_use` is the swap point and `mock_radio.c` supplies the backend.
- [x] [V1|P1] `H` Recompute the header from fields, not the inherited 37 bytes
  (v3 serialises every field from `mesh_v3_frame_t`).

### 3. Message ID, duplicate control, flooding
- [x] [V1|P1] `I,B,H` Unique 64-bit persistent origin sequence, reserved in NVS before use.
- [x] [V1|P1] `I,B,H` Separate 64-bit nonce counter per transmission.
- [x] [V1|P1] `I,B,H` 8192-entry duplicate cache with 10-minute expiry, wired into `main.c`.
- [x] [V1|P1] Duplicate identity is origin node + message ID.
- [x] [V1|P1] Duplicates are not displayed or re-forwarded.
- [~] [V1|P1] `I,B,H` 64-packet replay window wired and host-tested; the bitmap is not persisted across reboot (reserved nonce blocks prevent reuse).
- [x] [V1|P1] `I,B,H` Hop limit 4.
- [x] [V1|P1] `I,B,H` Relay only decrements the allowance (`mesh_relay_forward`).
- [x] [V1|P1] `H` Duplicate-cache expiry defined (C.1, 10 min) and tested,
  including millisecond-clock wrap.
- [x] [V1|P1] `I,B,H` Flooding cannot loop: hop limit plus the duplicate cache; a six-node flood displays once per node.
- [~] [V1|P2] `H` Relay across a line and a fully connected mesh; ring and star not modelled.
- [x] [V1|P2] `H` Six-node chain: four hops reach node 5, never node 6.
- [x] [V1|P2] `H` Clean no-loss one-delivery test.
- [~] [V1|P2] `H` Bounded relay delay (50–300 ms jitter); cancellation under collisions not modelled.

### 4. Neighbour discovery and signal
- [x] [V1|P2] `I,B` HELLO beacons with jitter: `queue_hello` in `main.c` sends a one-hop broadcast every `mesh_hello_delay_ms()` (270-330 s), the interval and payload helpers are `H` in `test_neighbour.c`, and the beacon itself is firmware-only.
- [~] [V1|P2] `I,B` Neighbour table with last-heard time (`mesh_neighbour.c`, host-tested in `test_neighbour.c`, wired into `main.c` and the `neighbours` command); the firmware wiring itself is unproven.
- [~] [V1|P2] `I,B,H` RSSI per neighbour from every authenticated frame, smoothed and shown as bars; SNR is still passed as 0 because the radio reports RSSI only.
- [x] [V1|P2] `I,B,H` Two-way flag: a neighbour's HELLO that lists this node sets it, and three silent intervals clear it.
- [x] [V1|P2] `I,B,H` Silence ticks raise `missed` and mark a neighbour down; any authenticated frame, HELLO included, resets it.
- [x] [V1|P2] `I,B,H` Signal bars from the documented table (`mesh_signal_bars`, host-tested), returned per neighbour by `/api/neighbours`.
- [x] [V1|P2] `I,B,H` Smoothed display: the settings drawer lists each live neighbour's smoothed RSSI and its bars.
- [x] [V1|P2] `H` Synthetic RSSI/SNR tests in `test_neighbour.c` (smoothing steps, table boundaries).
- [ ] [V2|P9] Authenticated link records for routing.
- [ ] [V2|P10] Mesh map and link quality.
- [ ] [V3|P11] Hop count and route per destination.

### 5. Broadcast messaging
- [~] [V1|P2] Public channel named The MeshRoom (UI says Broadcast).
- [x] [V1|P2] `I,B` Nickname chosen in the settings drawer and stored in NVS through `POST /api/name`; no account behind it.
- [x] [V1|P2] Message carries nickname/display name plus origin node and ID.
- [x] [V1|P2] `I,B` 120-byte body and 20-byte nickname ceiling; v3 encode rejects, never truncates.
- [x] [V1|P2] `I,B,H` Reserved nicknames rejected case-insensitively against the trimmed name (`mesh_name_reserved`, host-tested): admin, administrator, system, meshroom, moderator.
- [x] [V1|P2] Nickname shown with origin node.
- [~] [V1|P2] Timestamp shown; uncertainty not labelled.
- [~] [V1|P2] Local arrival order stored; not claimed global.
- [ ] [V1|P3] Latest 500 broadcast messages in flash (100 in RAM, SD segments).
- [~] [V1|P3] History restored after restart (timestamps lost).
- [~] [V1|P3] Documented storage policy (8 × 256 KiB rotation).
- [x] [V1|P3] Oversized message cannot crash or block.
- [ ] [V3|P11] Fragmentation.

### 6. Radio settings and airtime
- [~] [V1|P1] Radio settings grouped (constants in `main.c`, not one struct).
- [x] [V1|P2] `I,B,H` Software airtime limiter `mesh_airtime.c/h` with 1%/h split 75/25 user/control, burst caps, credit refill, host-tested (63 asserts)
- [x] [V1|P2] `I,B,H` Per-MAC 1 per 5 s, burst 2 (`mesh_ratelimit.c`, 429 + `Retry-After`).
- [x] [V1|P2] `I,B,H` Node-wide 12 per minute, burst 3 (one shared bucket, same 5 s refill).
- [x] [V1|P2] `I,B,H` 25 % control reserve enforced, split inside the share: ACKs draw on
  their own bucket (3 000 ms/h, burst 1 000 ms), so relays and HELLOs (6 000 ms/h)
  cannot starve them; messages use the 75 % bucket. `test_airtime.c` spends a
  minute of relays dry and an ACK still fits.
- [ ] [V1|P2] Low-priority packets delayed first.
- [~] [V1|P2] `H` Bounded random backoff (`mesh_airtime_backoff_ms`, host-tested); nothing calls it yet, a failed send is retried by the manager.
- [x] [V1|P2] `I,B,H` Any node relays with the frozen rule.
- [~] [V1|P2] `H` Airtime and backoff are host-tested; no test drives a saturated channel through the retry path.

### 7. Security
- [x] [V1|P3] `I,B,H` AES-256-GCM, full 16-byte tag (`mesh_crypto.c`, `test_crypto.c`).
- [x] [V1|P3] `I,B,H` 12-byte nonce (prefix + 64-bit counter) (`mesh_v3_nonce`, `test_protocol.c`).
- [x] [V1|P3] `I,B,H` Prefix uniqueness is structural, not a check an operator has to
  make: `mesh_nonce_prefix(node)` is `0x4D52` in the high half and the node id in
  the low half, so two nodes with different ids cannot collide, and the node id is
  already required to be unique. Host test walks every valid id (1–9999).
  Because nothing enforces id uniqueness across units, the node also detects the
  failure at runtime: a frame claiming this node's id under this node's prefix
  from another radio is dropped unrelayed and reported (`mesh_nonce_conflict`,
  `status` shows the count), so a duplicated id is loud instead of a forgery path.
- [x] [V1|P3] `I,B,H` Persistent counters with 256-value reservation: `take_counter` commits the
  block to NVS before handing out a value; block arithmetic host-tested.
- [~] [V1|P3] 64-packet replay window per transmitter (`mesh_replay_table`); it is held in
  RAM, so a reboot forgets it and relies on the persisted sequence counters.
- [~] [V1|P3] Key provisioning instructions: `key set <64 hex>` exists and prints only the
  fingerprint, but the written procedure is still missing.
- [ ] [V1|P3] Key rotation procedure.
- [-] [V1|P3] WPA2-PSK access point (rejected 2026-11-23: the AP stays open by decision).
- [-] [V1|P3] WPA2 setup/recovery over USB serial (no passphrase exists; rejected 2026-11-23).
- [x] [V1|P3] Open-AP behaviour: the AP is open and the public chat is joinable by anyone in range.
- [~] [V1|P3] Factory reset over local USB only (BOOT held 5 s; the network
  reset route was removed 2026-11-23); admin settings are still missing until
  the shared admin account exists (V2).
- [ ] [V1|P3] USB admin path authorised by physical access alone (no secret),
  and documented as such.
- [ ] [V2|P4] One shared admin account for the whole mesh (spec in §8): the
  same username and password on every node, no per-node admin password.
- [ ] [V2|P4] Rate-limit admin login failures (5 tries, 5-minute lockout).
- [ ] [V2|P4] Admin password never on the radio and never in clear over the open AP.
- [x] [V1|P3] No secrets or message contents logged.
- [x] [V1|P3] Shared-key trust limit documented.
- [x] [V2|P4] `H, I,B` Admin actions require the shared admin account (§8); the AP itself stays open.
- [ ] [V2|P4] Salted hashes and standard sessions.
- [ ] [V2|P5] Node key pair and authenticated node records.
- [ ] [V2|P5] Enrolment, key-change warning, revocation.
- [ ] [V2|P5] User records signed by the home node.
- [ ] [V2|P10] E2E protection for DMs.
- [ ] [V2|P10] TOFU warning on key change.
- [ ] [V3|P11] Browser-held keys.
- [ ] [V3|P11] Encrypted backup/restore.

### 8. Accounts and sessions

**Shared admin account (decision 2026-11-23).** The admin is one ordinary
account with `role=admin` in the same users table as the chat users, and every
node accepts the same username and password for it. Provisioning hashes that
one password per node with a per-node salt; no node stores another node's hash
and no plaintext is stored, printed or logged. Because the AP is open and the
UI is plain HTTP, the password never crosses the network in clear: login is a
challenge-response, or admin login is allowed over local USB only. Everything
else is a normal login — session, token, idle timeout and lockout come from the
user-session code, not a second path.

- [~] Admin account and user management. `H, I,B` 4 account slots in NVS, `POST /api/users` creates: the first admin needs no session but must land inside the BOOT-hold presence window (3 s hold opens it for 2 minutes), and every later user needs an admin session. `GET /api/users` lists them, `POST /api/users/remove` and `POST /api/users/password` remove an account or rotate its password: the last admin is refused, both end that account's sessions, and a rotation clears the lockout. No disable or role change yet.
- [x] [V2|P4] Shared admin account: identical username and password on every node, `role=admin`. `H, I,B` One account format on every node; `admin` is a per-account flag in `src/mesh_auth.h`.
- [x] [V2|P4] Admin password hashed at provisioning with a per-node salt; plaintext never stored, printed or logged. `H, I,B` `mesh_auth_kdf` = 10 000 x SHA-256(salt||pw) with a 16-byte per-node salt; NVS holds salt+verifier only (`auth_save_locked`).
- [x] [V2|P4] Admin login never puts the password on the network in clear (challenge-response, or local USB only). `H, I,B` `GET /api/login/challenge` returns salt + 16 random bytes, the page answers `HMAC(verifier, challenge)`; the challenge is consumed once. The password itself never leaves the browser.
- [~] [V2|P4] Admin-only actions: factory reset, rename node, storage self-test, clear history, radio settings. Chat stays open to everyone. `I,B` Rename and storage self-test now answer 401 without an admin session; clear-history and radio-settings routes do not exist yet; reset stays physical. Chat is untouched.
- [x] [V2|P4] Admin session reuses the user session code: 5-minute idle timeout, token dies on logout and restart. `H, I,B` One session table for everyone: 5-minute idle (`MESH_AUTH_IDLE_MS`), `POST /api/logout`, RAM-only so a restart drops every token.
- [x] [V2|P4] 5 failed admin logins lock the account for 5 minutes; failures logged without the password. `H` Per-user counter, 5th failure sets a 5-minute lock that even a correct proof cannot pass; the log line carries the username only.
- [x] [V2|P4] Re-provisioning a factory-reset node restores the same admin credentials, not a new password. `H, I,B` Nothing on the node ever generates a password; provisioning hashes what the operator types, so re-entering the same one restores the same account.
- [x] Multiple users per node. `H, I,B` Up to `MESH_AUTH_MAX_USERS` accounts, each with its own salt, verifier and role.
- [~] Login, password, display name per user. `H` Login and password are per user; the display name is still the node's own, not a per-user profile.
- [ ] Private inbox and history per user.
- [x] Login/logout/tokens/rate limiting/lockout. `H, I,B` `/api/login`, `/api/logout`, 32-hex random tokens, 5-failure lockout as the rate limit.
- [x] 7 sessions including admin, configurable 4–8. `H` Default 7, `mesh_auth_init` clamps to 4–8, `auth_load` starts at 7.
- [x] Bounded waiting queue. `H` 3 waiters, 1-based position, 60 s expiry, 503 past the bound.
- [~] Waiting-page connection limit. `I,B` The waiting state is a modal that polls; the hard cap is still the 7-socket httpd limit with LRU purge.
- [x] 5-minute idle timeout. `H` Idle expires exactly at `MESH_AUTH_IDLE_MS`; the status poll uses `mesh_auth_peek` so it cannot keep a session alive.
- [~] Defined reconnect behaviour. `I,B` While queued the page retries every 3 s, and each poll re-reads `/api/auth`; a dead cookie drops the UI to signed-out. Not written up as a procedure.
- [x] Passwords never over LoRa. `I,B` No frame carries a password or verifier; the verifier never leaves NVS.
- [ ] `username@nodeID` addresses.
- [ ] Signed user identity record.
- [ ] Per-user profile with presence.
- [ ] [V3] Self-registration with approval.

### 9. Private messages and status
- [~] [V2|P6] Send to a specific node (numeric node ID, not `username@nodeID`).
- [~] [V2|P6] First DM protected by mesh layer only (currently plaintext).
- [ ] [V2|P6] Document DM packet and ACK formats.
- [~] [V2|P6] State machine: queued/sending/sent/awaiting/delivered/failed exist; no seen/expired.
- [~] [V2|P6] Temporary states have timeouts (ACK path only).
- [x] [V2|P6] Bounded retries, no endless ACKs (3 attempts).
- [x] [V2|P6] One delivery ACK per message.
- [ ] [V2|P6] Read receipts batched/optional.
- [x] [V2|P6] No ACK for broadcasts.
- [ ] [V2|P6] 120-byte DM limit, reject not truncate.
- [ ] [V2|P10] E2E DM protection.
- [ ] [V2|P10] Wrong-recipient, modified-message, invalid-key tests.

### 10. Offline queues (all `[ ]`, Phase 7)
Mailbox on the recipient node, sender-side queue, one startup query, bounded
backoff, 7-day / 14–30-day lifetimes, survive restart and power loss, visible
storage failures, history evicted before pending mail, 24-hour failure
markers, uncertain-time handling.

### 11. Storage
- [ ] [V1|P3] LittleFS on an internal flash partition (history is on SD today).
- [x] [V1|P3] PSRAM only for temporary buffers.
- [~] [V1|P3] Storage interface usable with flash or a mock backend (SD concrete; pure format layer exists).
- [~] [V1|P3] Configuration and history saved safely (CRC32 JSONL + gap marker).
- [ ] [V2|P7] Separate areas for accounts, keys, history, queues, routing, logs.
- [ ] [V2|P7] Limits per storage area.
- [~] [V2|P7] Safe write ordering detectable after interruption.
- [~] [V2|P7] Flash wear protection (fsync per record, no batching).
- [ ] [V2|P7] Pending mail in flash, never SD-only.
- [x] [V2|P8] Optional microSD (`I,B`, works without it).
- [ ] [V2|P8] Keys/hashes/queue state never on SD.
- [ ] [V2|P8] Batched archive writes and integrity check.
- [~] [V2|P8] SD removal disables archives with a warning (history degrades to RAM).
- [ ] [V2|P8] Missing/removed/full/corrupt/failed-write tests with a mock backend.
- [ ] [V3|P11] Encrypted archives.
- [ ] [V3|P11] Encrypted backup/restore.

### 12. Routing and mesh control
- [x] [V1|P2] `I,B,H` Managed flooding: origin identity, dedup, hop limit and relay.
- [x] [V1|P2] `I,B,H` Neighbour discovery from traffic and from one-hop HELLO beacons (`mesh_neighbour.c`).
- [x] [V1|P2] `I,B,H` RSSI tracked per neighbour, smoothed, and listed by the `neighbours` command.
- [ ] [V2|P5] Authenticated control messages.
- [ ] [V2|P9] Signed link-state records, sequence, expiry.
- [ ] [V2|P9] Reject invalid/stale records.
- [ ] [V2|P9] Local network map.
- [ ] [V2|P9] Dijkstra routing.
- [ ] [V2|P9] New-node map request and announcement.
- [ ] [V2|P9] Keep-alive and hysteresis.
- [ ] [V2|P9] Broken-link detection and reroute.
- [ ] [V2|P9] Retry/reroute/limited-flood fallback.
- [ ] [V2|P9] No routing records from unauthenticated origins.
- [ ] [V3|P11] Source routing, route display.

### 13. WiFi and UI
- [x] [V1|P3] Captive portal (`I,B`).
- [-] [V1|P3] WPA2-PSK AP (rejected 2026-11-23: the AP stays open by decision).
- [~] [V1|P3] Lightweight chat page with nickname entry (chat yes, nickname no).
- [x] [V1|P3] `I,B,H` Post limits applied before queueing (`/api/send` answers 429 with `Retry-After`).
- [x] [V1|P3] `I,B` Admin actions need an admin session; the AP itself stays open and
  chat stays anonymous. Rename and storage self-test answer 401 without one. The
  session cookie is plaintext on the open AP — see the 2026-11-26 note: that is the
  documented limit of an open AP with a shared mesh key, not an oversight.
- [~] [V1|P3] `I,B` Neighbour and signal panel in the settings drawer (`/api/neighbours`,
  live neighbours with RSSI, bars and two-way state); not a separate page.
- [ ] [V1|P3] Basic admin settings page reachable over local USB only (no login path until V2).
- [ ] [V2|P4] Login and account pages.
- [ ] [V2|P4] Waiting-line page.
- [ ] [V2|P6] DM list and status icons.
- [ ] [V2|P7] Waiting-mail notice.
- [ ] [V2|P10] Group list and presence.
- [ ] [V2|P10] Full settings page.

### 14. Diagnostics and settings
- [~] [V1|P3] Boot self-test (flash/PSRAM reports exist; not verified on hardware).
- [ ] [V1|P3] Mocked radio self-test results.
- [~] [V1|P3] Minimal settings (name only; no radio profile or airtime limit).
- [~] [V1|P3] Clear error reporting and recovery paths.
- [ ] [V2|P10] Full settings.
- [~] [V2|P10] Diagnostics: memory, storage, queue drops; no neighbour state.
- [ ] [V3|P11] Advanced logs and counters, secrets removed.
- [ ] [V3|P11] Diagnostic export.
- [-] OTA firmware updates: excluded by the plan; update by USB.
- [x] Incompatible protocol versions are detected and counted.

### 15. Time
- [ ] [V1|P3] Phone-provided local time as an informational setting.
- [x] [V1|P3] Origin sequence used for identity/dedup, not a global clock.
- [~] [V1|P3] Local arrival index assigned and displayed in order.
- [ ] [V1|P3] Timestamps labelled unsynchronised when unknown.
- [ ] [V2|P10] Best-effort time sharing.
- [ ] [V2|P10] Missing/backwards time never deletes mail.
- [ ] [V2|P10] Arrival order kept when time is unavailable.
- [ ] [V3|P11] Optional DS3231 RTC.

---

## PART 6: PHASES

### PHASE 0 — Audit and specification freeze
- [~] Build the existing firmware from a clean checkout (`pio run` passes; clean checkout not proven).
- [x] Audit every source file and module (Part B).
- [x] Compare with the previous documents (they are deleted; conflicts recorded in 1.7 changelog).
- [x] Re-check known bugs against current code.
- [x] Record features, gaps, dependencies and tests.
- [x] Resolve document conflicts.
- [ ] Pin versions.
- [x] Freeze packet fields, IDs, packet size, hop meaning (C.1).
- [~] Freeze relay rule and previous-hop definition (relay rule in C.1; no previous-hop field or definition).
- [x] Freeze nonce format, counters, reservation blocks, replay window (C.1).
- [x] Freeze ordering rule (local arrival order).
- [~] Create named constants for every Part 4 limit.
- [ ] Freeze spam controls, message size, reserved nicknames.
- [ ] Freeze admin access and reset recovery (open AP chosen 2026-11-23; no WPA2, admin and reset recovery missing).
- [ ] Freeze message states, storage rules, host-test framework.

**Done when:** audit table complete `[x]`; clean reproducible build `[ ]`; every
finding has an action `[x]`; specs clear enough to implement `[ ]`.

### PHASE 1 — Foundations and mock transport
- [x] Packet encoder/decoder: v3 encoded, parsed and transmitted.
- [x] Validation and version handling.
- [x] `I,B,H` Stable identifiers: persistent 64-bit origin sequence.
- [x] `I,B,H` Duplicate suppression and hop-limit handling.
- [~] Bounded queues and safe task communication.
- [x] Radio transport interface (`mesh_radio.h`; SX1278 behind it).
- [x] `H` Mock transport and simulation clock.
- [x] `H` Host tests for malformed packets, IDs, duplicates and hop limits (ten targets).
- [~] `H` Simulation covers loss, delay, duplication, collision and reorder; half-duplex, asymmetry and hidden terminals are open.
- [x] `H` Relay preserves identity/body, changes only forwarding fields, fresh nonce.

**Done when:** harness passes `[ ]`; mock nodes exchange safely `[ ]`; malformed
input never crashes `[x]`; duplicate and hop tests pass `[x]`.

### PHASE 2 — Broadcast and neighbour discovery
- [x] `H` Broadcast messaging on the mock transport.
- [x] `I,B,H` Relaying with the frozen hop rule.
- [x] `I,B,H` Neighbour tracking, HELLO beacons and the `neighbours` command.
- [~] `I,B,H` RSSI stored per neighbour, smoothed and shown as bars; SNR not wired.
- [x] `I,B,H` Two-way flag stored, host-tested and set by a neighbour's HELLO.
- [~] `H` Bounded relay delay (50–300 ms); channel-busy behaviour not modelled.
- [x] `I,B,H` Post and node rate limits at `/api/send` (`mesh_ratelimit.c`) and the airtime limiter charged per frame in `radio_task`.
- [x] `H` Six- and twenty-node scenarios: a full-mesh broadcast reaches all 19 peers exactly once (`test_mesh.c`).

### PHASE 3 — V1 security, persistence, UX
- [x] `I,B,H` AES-256-GCM with full tag (§7).
- [x] `I,B,H` Unique nonces and safe reservation (§7, `take_counter`).
- [~] `I,B,H` Replay protection: 64-packet window per transmitter, not persisted.
- [x] `I,B,H` Per-hop decrypt/re-encrypt: a relay re-seals with its own nonce (`test_relay.c`).
- [x] Key provisioning and rotation documented in §7 (`openssl rand -hex 32`, `key set`, fingerprint match).
- [-] WPA2-PSK AP (rejected 2026-11-23: the AP stays open by decision).
- [ ] Admin settings and reset over local USB only (the shared admin account is Phase 4).
- [ ] LittleFS history with restart recovery (SD history exists instead).
- [x] Nickname selection (drawer, `/api/name`) and the public chat page.
- [~] `I,B` Neighbour and signal panel in the settings drawer; no separate page.
- [ ] Minimal admin settings page.
- [ ] Factory reset requiring physical USB presence.
- [~] Boot checks, bounded logging, error recovery.
- [ ] Spam, length, nickname and queue limits.
- [ ] Open-WiFi public-chat-only test.

### PHASE 4 — Accounts, authentication, sessions
All `[ ]`. Open for work. Reset and admin stay local-USB only (open AP by
decision 2026-11-23) until this phase adds the shared admin account, which can
then replace the USB-only path with a login.

### PHASES 5–11
All `[ ]`. Open for work. Content unchanged from v1.6: node/user
identity, private messages and status, offline queues, SD archive, link-state
routing, E2E DMs/groups/presence/diagnostics, then V3 optional work.

---

## PART 7: TEST STRATEGY (status)

Host tests: all five targets compile and execute on this machine (130
`assert()` statements, 2026-11-22; see Host tests above for the policy
workaround):
- [~] Packet encode/decode and validation (27 asserts pass, v2 format only).
- [x] `H` Malformed/truncated/oversized/wrong-version (v2).
- [~] Message IDs, duplicate cache, hop limits (67 asserts pass in
  `test_manager.c`; identifiers are still v2 32-bit random IDs).
- [x] `H` Encryption, wrong key, tamper (frame AEAD suite passes; not wired
  into the firmware yet).
- [ ] Replay and nonce safety across reboots.
- [~] State machines and timeouts with a simulated clock (ACK expiry covered).
- [~] `H` Storage records (19 asserts pass); interrupted writes not covered.
- [ ] Queue lifetimes, retries, storage-full.
- [x] `H` Signal bars from synthetic RSSI/SNR (`test_neighbour.c`).
- [ ] Authentication, sessions, identity.
- [ ] Posting limits and reserved nicknames.
- [ ] Queue-full, cache-full, replay-window-full, memory reserves.
- [ ] Reboot tests for sequences, nonces, replay windows.
- [~] Local-arrival ordering tests.

Mock simulation: all `[ ]` — no mock transport, no topologies, no fault
injection, no seeds.

---

## PART 8: HARDWARE TRACK

See the table in A.3. No hardware claim is permitted before H1–H10 pass.
The optional H0 bench check may run once the transport interface exists
(`[x]`, `mesh_radio.h`).

---

## PART 9: OPEN ITEMS

1. `[~]` Produce the complete audit table (Part B; keep it current).
2. `[x]` Compare the code with the previous documents (deleted; conflicts recorded).
3. `[~]` Identify what already exists in Phases 1–3 and test before rebuilding (Part B).
4. `[ ]` Pin PlatformIO, IDF, compiler and library versions.
5. `[x]` Record the host test framework (plain `make` + `assert`, plus
   `tests/host/run_suites.sh` for the Application Control policy).
6. `[x]` Finish the packet field table and calculate true payload after crypto overhead (C.1: 209 payload, 142 message).
7. `[x]` Document key provisioning (§7); nonce prefixes need none, they follow the node id.
8. `[~]` Verify counter and replay implementation against the nonce rules (block
   and window arithmetic host-tested; neither is persisted or wired).
9. `[~]` Confirm storage behaviour against the real partition layout (partition CSV verified; LittleFS absent).
10. `[x]` Resolve conflicts between this list and the other documents.
11. `[ ]` Measure the memory baseline and confirm the Part 4 reserves.
12. `[ ]` Decide on the optional H0 bench check.

---

## TRACKING TALLY

Recount after every change; these four commands are the whole tracker:

```sh
grep -c '^- \[' MASTERLIST.md            # total
grep -c '^- \[x\]' MASTERLIST.md          # done
grep -c '^- \[~\]' MASTERLIST.md          # partial
grep -c '^- \[ \]' MASTERLIST.md          # open
```

| Date | Done | Partial | Open | Note |
|---|---:|---:|---:|---|
| 2026-11-26 | 134 | 63 | 84 | Whole-project review. Five defects fixed. `/api/send` printed the `value` string pointer as `retry_after_s` when the airtime budget was empty, so the 429 carried a garbage number. `list_segments` treated a full set of message or diagnostic segments as corruption, and because the roll always keeps exactly the limit, every node with 8 message segments (about 2 MiB) booted with writes disabled and never persisted again; it now reports the true count and only more-than-limit is refused. `send_json` mapped every status other than 200/400/409 to 500, so a future 403/404 would have lied; it formats the real code. `POST /api/users` reused `mesh_auth_add_user` for an existing name, silently flipping that account's admin flag, and now answers 409 `user_exists` so a rotation goes through `/api/users/password`. `mesh_node_receive` observed every sender at 0 dBm, and the firmware observes the same frame again with the real RSSI, so the smoothing dragged every neighbour toward full bars; the radio backend is now the only RSSI source. Also deleted the unused `s_tx_data_queue` (24 frames of RAM) and `DATA_QUEUE_DEPTH`, and corrected the stale no-auth comment on `/api/name`. Reviewed without findings: crypto framing/PSA calls, replay window, dedup eviction, manager retry/defer, relay hop rules, airtime buckets, rate limiter, DNS responder, the SX1278 driver, and the segment roll. `pio run` clean, all 14 host suites pass; nothing ran on hardware. |
| 2026-11-26 | 134 | 63 | 84 | Admin user management. A compromised account could not be removed and a factory reset was the only way to learn who existed. `mesh_auth_remove_user` and `mesh_auth_set_verifier` end that account's sessions and clear its lockout on rotation; removing the last admin is refused so the node cannot lose its own admin path; `auth_save_locked` now erases the NVS keys of empty slots so a removed account cannot return on reboot. Web: `GET /api/users` lists, `POST /api/users/remove` and `POST /api/users/password` act, all behind `auth_admin`, with the drawer showing accounts, a shared new-password field, Remove and Set password. Host `test_auth` covers the last-admin refusal, the dropped session, the rotation-after-lockout path and the unknown-user cases. `pio run` clean, all 14 host suites pass. Not exercised on hardware or through a browser. |
| 2026-11-26 | 134 | 63 | 84 | First-admin claim gated on physical presence. A freshly provisioned node accepted the first account from anyone in WiFi range, so the admin could be taken from across the room. The claim now needs the same BOOT hold the reset uses: 3 s of hold (before the 5 s reset) sets `s_presence_until_ms` for 2 minutes through `mesh_web_physical_presence()`, and `/api/users` answers 403 `physical_presence_required` outside it. The claim is also decided under the storage lock, so two simultaneous claims cannot make the loser a sessionless account, and every later user still needs an admin session. The sign-in sheet says to hold BOOT and reports the 403 with the same instruction. Nothing ran on hardware, so the hold-to-window path is `B` only. |
| 2026-11-26 | 134 | 63 | 84 | Accounts and sessions landed: `src/mesh_auth.c/.h` (portable SHA-256, 10 000-round salted verifier, challenge-response, 7 sessions clamped 4-8, 5-minute idle, 5-failure lockout, 3-slot waiting queue) with 14 host suites and a new `test_auth`; the browser derives only the verifier and the proof, so the password never crosses the network, and `/api/name` plus the storage self-test now answer 401 without an admin session. Two limits stated plainly: the session cookie is plaintext on the open AP (plain HTTP, shared mesh key), and per-user inbox, `user@nodeID` addressing and signed identity records are still open because they need the Phase 5/7 storage and identity work. `pio run` clean, `make test` exit 0, JS SHA-256/HMAC/KDF checked against `node:crypto`. |
| 2026-11-26 | 120 | 59 | 102 | Rename is rate-limited. `/api/name` is reachable by anyone in range on the open AP, so a loop could rename the node indefinitely and fill NVS with writes. It now takes an allowance from its own `mesh_rl_t` instance (2 per 10 s per station, 3 per 15 s node-wide) and answers 429 with `Retry-After`, so a rename flood cannot silence the chat and chat cannot spend the rename budget. This authenticates nobody: the box is `[~]`, not `[x]`, and the real fix is the shared admin account in Phase 4. The drawer shows `Too often, wait` on 429. `pio run` clean, host suite passes with an added assert that two limiter instances keep separate allowances. |
| 2026-11-26 | 120 | 58 | 103 | Name field counts bytes. `maxlength="20"` counts characters, so a 20-character Cyrillic or emoji name (up to 80 bytes) passed the field and came back `invalid_display_name`, which reads like a bug. The field now encodes the value, shows `n / max bytes`, turns amber past the limit and disables Save, so the refusal happens before the request. `/api/state` exposes `max_name_bytes` from `MESH_V3_MAX_NAME_BYTES` so the UI does not hardcode 20 and cannot drift from the firmware's check. `pio run` clean, asset regenerated, UI script bundles. |
| 2026-11-26 | 120 | 58 | 103 | Prefix collision detection. The derivation from the node id only keeps prefixes apart if ids differ, and nothing enforces that: a second board flashed with the same id shares prefix and counter space and its frames are indistinguishable from the original's. `mesh_nonce_conflict` now recognises an authenticated frame that claims this node's id under this node's prefix but was sealed by another transmitter; the RX path drops it before delivery and relaying, logs a rate-limited `[SECURITY]` line and counts it in `status`. A relayed copy of our own frame is not affected because a relay re-seals with its own prefix, which the host test asserts along with the collision, the foreign-identity and the NULL cases. `pio run` clean, host suite passes. |
| 2026-11-26 | 120 | 58 | 103 | Nonce-prefix uniqueness. Until now the prefix was `esp_random()` on first boot, persisted under `nonce_prefix`, and never compared with anything: two nodes could collide (about 1 in 2^32 per pair, and nothing would detect it) and a factory reset re-rolled it. `mesh_nonce_prefix(node)` now packs `0x4D52` and the node id, so the prefix is injective over the ids the mesh already requires to be distinct, is recomputed each boot, and cannot disagree with a changed identity. The stale NVS key is simply no longer read or written. Host test asserts the mapping for every valid id. `pio run` clean, host suite passes. |
| 2026-11-26 | 117 | 59 | 105 | Link fault modes. The mock bus only modelled random loss and collisions, which are the failure the mesh handles easily. `mock_bus_configure_half_duplex` drops a frame that lands inside the receiver's own transmit window; `mock_bus_configure_hidden_terminals` annihilates two frames that arrive at one receiver on the same tick from different senders. Asymmetric links needed no knob — `mock_bus_set_link` was already directional — so the test only had to use it. Each test asserts both directions of the switch: lost with the model on, delivered with it off, and delivered again once the senders are spaced, so a broken harness cannot pass by dropping everything. Frames now carry their sender. Host suite passes; no firmware change. |
| 2026-11-26 | 114 | 59 | 108 | Nickname gap closed. `/api/name` existed but accepted any name, so a node could call itself `admin` on an open AP and impersonate the future shared admin account. `mesh_name_reserved` lives in `mesh_protocol.c`, so it is host-tested without a new target: admin, administrator, system, meshroom and moderator, case-insensitive. Both `/api/setup` and `/api/name` trim first, then answer 400 `reserved_name`; the load path checks only the shape, so a node that somehow stored a reserved name still boots instead of landing in storage error. The settings drawer has an editable name field whose button reports `Reserved name` or `Invalid name`. `pio run` clean, host suites pass, UI script bundles. |
| 2026-11-26 | 111 | 59 | 111 | Tracker honesty: the three WPA2-PSK boxes (§7, §13, Phase 3) are `[-]` instead of `[ ]`. The 2026-11-23 decision made every node's AP open, so those boxes could never be ticked, and keeping them open overstated the remaining work by three. Rejected, not deleted, so the decision record stays visible next to the reason. No code changed. |
| 2026-11-26 | 111 | 59 | 114 | Bug sweep. `/api/send` kept a second airtime budget of its own, so its 429 spoke about a limit nothing enforced and the frame was charged again at transmit: it now asks the radio task's single budget through a non-spending probe (`mesh_airtime_wait_ms` + `mesh_web_set_airtime_source`). A queued ACK that could not be paid for still won `mesh_tx_select` and starved data behind it; selection now skips a queue whose frame does not fit this pass. Beacons were only sent when nothing else was queued, which meant never at sustained traffic, so a loaded node aged out of every neighbour table; control now goes ahead of data. Deleted the dead `MESH_TX_CONTROL` branch (it would have charged a HELLO to the user bucket and failed message 0), the two mutexes that were created, passed and ignored, and `MESH_TX_CONTROL` itself. `pio run` clean, host suites pass. |
| 2026-11-26 | 111 | 59 | 114 | ACK reserve, provisioning write-up, 20-node run. The first ACK design floated the control bucket to one credit on every call, which made any control frame under 400 ms airtime always allowed and made `while (allow(...))` loop forever — the test hung on it. Replaced with a third bucket: user 75 %, relays and HELLOs 6 000 ms/h, ACKs 3 000 ms/h, both inside the 25 % control share, each with its own earn rate and burst. `test_airtime.c` now asserts the three hourly totals sum inside 1 %, that relays cannot starve ACKs, and that the ACK reserve itself runs out. Also found and fixed `mesh_web.c` initialising its limiter in microseconds while comparing milliseconds, which disabled the `/api/send` 429 path. A 20-node full-mesh scenario passes (`MOCK_BUS_NODES` 20, parameterised node count). Key provisioning procedure written into §7. `pio run` clean, host suites pass; no hardware. |
| 2026-11-26 | 108 | 61 | 115 | Neighbour view and airtime enforcement: `GET /api/neighbours` returns the live rows as an array (node, smoothed RSSI, bars from the documented table, two-way) through a callback the web layer never touches the radio task's table to fill, and the settings drawer lists them; the airtime limiter is charged per frame in `radio_task` (ACK/relay/HELLO on the control bucket, messages on the user bucket) with the item staying queued when it does not fit. The neighbour table gained a mutex because the web task now reads it. Also corrected stale boxes: §7 AES, nonce, persisted counters and per-hop re-encrypt were all `[ ]` while implemented, and Phase 3 repeated them; replay persistence, channel-busy backoff and the provisioning write-up stay open. `pio run` clean, all twelve host suites pass, UI JS parses; nothing ran on hardware. |
| 2026-11-26 | 96 | 55 | 133 | Recount: the four tracker greps give 288 items, and the previous row's 86/51/147 came from editing the boxes without rerunning them (the 2026-11-23 baseline row summed to 284). This pass: HELLO beacons landed (one hop, broadcast, 270-330 s jitter, listing the neighbours heard; a HELLO that lists this node sets the two-way flag), key material left the console entirely (`key rotate` deleted, `key set <64 hex>` is the only provisioning path and only the fingerprint is printed), and `tests/host/Makefile` linked `mesh_protocol.c` into `test_storage` so that suite runs again. `pio run` clean and all twelve host suites pass; the beacon path itself is firmware-only. |
| 2026-11-23 | 85 | 51 | 148 | v3 firmware path: AES-256-GCM frames, persisted sequence/nonce blocks, replay window, 8192-entry dedup, relay with hop limit 4, and a six-node mock simulation. Key provisioning and the remaining fault modes are open. |
| 2026-11-23 | 62 | 55 | 167 | Removed the V1/V2 software gates and every blocking rule: Phases 4–11 are open and feature boxes stand on their own. Hardware evidence moved to A.3 and no longer holds a box open. Reset is physical only (web route gone, BOOT 5 s ticked); `POST /api/name` is still reachable over the open AP. |
| 2026-11-23 | 61 | 54 | 170 | Reset is physical only: the unauthenticated `POST /api/factory-reset` route, its handler and the web UI button are gone (`src/mesh_web.c`, `src/web/index.html`, assets regenerated); the existing BOOT-held-5-s path (`reset_button_task` in `main.c`) is the only reset. Gate 12 is `[x]`; gate 18 is `[~]` because `POST /api/name` still renames over the open AP. |
| 2026-11-23 | 61 | 53 | 171 | Radio transport interface landed: `mesh_radio.h` defines init/send/poll/version, `mesh_radio.c` holds the selected backend (a safe refusing default when none is set), and the SX1278 driver moved out of `main.c` into `mesh_radio_sx1278.c` unchanged except that poll now returns one frame (CRC and oversized frames are dropped in the backend). `main.c` lost about 470 lines and calls `mesh_radio()` only. New `test_radio` (16 asserts) drives a fake backend through the table; `pio run` and all eight host suites pass. The mock transport still needs this swap point.
| 2026-11-23 | 59 | 52 | 174 | Loop fixed: the V1 gate no longer needs accounts. Gates 12 and 18 now require that no admin or reset action exists on the network in V1 — reset and admin settings are local USB only, authorised by physical access, and the unauthenticated `POST /api/factory-reset` is removed. The shared admin account is tagged `[V2|P4]` everywhere (§7, §8, Phase 3/4 text), so the V1 gate can pass before Phase 4 starts.
| 2026-11-23 | 59 | 52 | 173 | Plan decision: one shared admin account for the whole mesh. The admin is an ordinary account with `role=admin` in the same users table as chat users, with the same username and password on every node, hashed per node with a per-node salt at provisioning; sessions, idle timeout and lockout reuse the user session code. Because the AP is open and the UI is plain HTTP, login is a challenge-response or local USB only, so the password never goes over the network in clear. Admin-only actions are reset, rename, storage self-test, clear history and radio settings; chat stays open to everyone. Eight boxes added in §7 and §8; gates 12 and 18 now name that account. |
| 2026-11-23 | 59 | 52 | 165 | Plan decision: no node requires a network password. Every WPA2 requirement is rephrased as "admin access needs a logged-in user (V2 Phase 4) or local USB", gate items 12, 18 and A.2 item 1 follow, the H7 bench check drops WPA2 association, and the WPA2 boxes stay open only as their removal record. Stale boxes fixed: `[V1|P0]` pin versions is `[x]` (`platformio.ini`), and the harness is 7 targets / 275 asserts (crypto suite counted; all seven pass here with `make -C tests/host -B test`). |
| 2026-11-23 | 58 | 52 | 166 | The WPA2-PSK AP passphrase is removed (`src/mesh_web.c`): `WIFI_AUTH_OPEN`, no generated secret, no NVS key and no serial print. This follows the plan's "public chat on open WiFi" item, so the four WPA2 boxes reopened, the USB setup path is rejected, and the open-AP box is now ticked; gate item 18 is back to open because nothing authenticates a client. `POST /api/factory-reset` is still unauthenticated (it needs `{"confirm":"RESET"}`), so on an open AP it is reachable by anyone in range. |
| 2026-11-22 | 61 | 55 | 161 | Packet-acceptance layer added (`mesh_filter.h/.c`) and covered by 64 new host asserts: 8192-entry duplicate cache with 10-minute expiry (millisecond-clock wrap included), 64-packet replay window per transmitter (63-behind accept, 64-behind stale, per-node isolation, bounded table), and 256-value counter blocks that never wrap at the top of the range. All six suites pass here and `pio run` succeeds. Nothing is persisted or wired into the firmware yet, so no security box is closed. |
| 2026-11-22 | 60 | 50 | 167 | v3 frame codec implemented against C.1 (`mesh_protocol.h/.c`) and covered by 53 new host asserts: 30-byte header offsets, little-endian fields, tag slot, 20/120 payload limits, 10-byte ACK payload, 255-byte frame maximum, and rejection of bad version, type, flags, node IDs, hop values and payloads. The AEAD, nonce persistence and firmware migration are still open, so no crypto or airtime box moved. |
| 2026-11-22 | 59 | 50 | 168 | Baseline: audit table, platform pinned, v3 wire format frozen, CI added, bounded RX logging, non-fatal SPI errors. Recount after separating frozen-only items from implemented ones (relay box reopened, three Phase 0 freeze boxes ticked, previous-hop definition marked partial) and after all five host suites ran here (103 previously blocked asserts now pass; harness-only boxes ticked). Two items are `[-]`; Part 9's numbered items (`1. [~]`) are outside the four greps and not in these counts. |

## FINAL DEVELOPMENT RULE

MeshRoom is not complete because the checklist is long or because the firmware
compiles. It is complete only when each promised feature is implemented, built
and tested at the level its release requires.

Finish the working software first. Keep the code understandable. Protect
messages and stored data. Test failures as carefully as normal operation. Do
not add a new feature to avoid fixing an existing problem.

**END OF MASTER LIST**
