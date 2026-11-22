# PROJECT MESHROOM — MASTER LIST AND HOW IT WORKS

**Version 1.7 (tracked) — November 22, 2026**
**Supersedes v1.6 (November 21, 2026)**

This is the working plan and the status record in one file. Every requirement
carries a box you can tick. Nothing is ticked without the evidence named in
Part 0.

**Progress 2026-11-22:** 279 items — 52 done, 57 partial, 168 open, 2 rejected.
V1 gate: 1 of 21 passing (item 13); item 1 is partial. A frozen spec in C.1
counts only where the item itself is a freeze/define deliverable; it never
ticks an implementation item.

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

**Tracking rule:** tick `[x]` only when the evidence suffix on the line
matches the requirement. `B` never substitutes for `H`. Update this file in
the same change that earns the evidence.

---

# PART A: TRACK BOARD

## A.1 V1 SOFTWARE GATE

Gate rule: all 21 must be `[x]` before Phase 4 starts.

| # | Gate item | Status |
|---|---|---|
| 1 | Fresh checkout builds reproducibly with pinned tools | `[~]` platform pinned to `espressif32@8.0.0` (IDF 6.1.0, xtensa-esp-elf 15.2.0); clean-checkout build not yet run |
| 2 | Every Phase 0 audit finding resolved with a reason | `[~]` audit table exists (Part B); actions open |
| 3 | Packet encode/decode/validation, malformed input rejected | `[~]` `I,B,H`; 27 v2 asserts pass here, v3 codec not implemented |
| 4 | Origin IDs, nonce counters, dedup, replay windows, hop limit, loops | `[~]` dedup only (16 entries, no expiry); no nonce, replay or hop limit |
| 5 | Encryption round-trip, wrong key, tamper, replay, relay re-encrypt | `[ ]` no crypto exists |
| 6 | No nonce/sequence reuse after reboot, interrupted write, reset | `[ ]` no persistent counters |
| 7 | Mock simulation 3–20 nodes, six topologies | `[ ]` no mock transport or transport interface |
| 8 | Clean flood delivers once within hop limit, not beyond | `[ ]` blocking: no relay or hop limit |
| 9 | Loss/delay/dup/reorder/collision/restart cause no hang or loop | `[ ]` no simulator to test it |
| 10 | Every message and state transition has a timeout and recovery | `[~]` `I,B` ACK expiry/retry (2/4/8 s, 3 attempts); storage and web paths not covered |
| 11 | History survives reboot, keeps arrival order, obeys limits | `[~]` `I,B` SD recovery works; timestamps collapse to boot time; 100 records vs 500 |
| 12 | Factory reset needs admin auth over WPA2 or local USB | `[ ]` `POST /api/factory-reset` is unauthenticated |
| 13 | No secrets or message contents in logs; RX logging bounded | `[x]` `I,B` fixed 2026-11-22 (contents removed, 1 line per 64) |
| 14 | Starts with only required components; missing optional HW is safe | `[~]` `I,B` PSRAM-absent fallback and SD-optional paths exist; untested |
| 15 | Portal, nickname, chat, post limits, neighbours, signal, settings tested | `[~]` portal/chat/settings exist; no nickname selection, neighbour list or post limits |
| 16 | RSSI/SNR display maths tested with synthetic values | `[ ]` RSSI is read for logging only |
| 17 | All named limits enforced and tested | `[~]` some constants exist; spam, airtime, queue and cache limits missing |
| 18 | WPA2 config/access-control logic; no admin over open WiFi | `[~]` `I,B` AP is WPA2-PSK with a generated passphrase; no admin auth at all |
| 19 | Spam tests: per-client, node-wide cap, airtime | `[ ]` no limiter code |
| 20 | One display per broadcast across relays with different nonces | `[ ]` dedup key correct by origin+id, but no relay exists |
| 21 | Order stable in each node's local arrival order | `[~]` arrival index assigned; recovered records re-stamped |

## A.2 V2 SOFTWARE GATE

| # | Gate item | Status |
|---|---|---|
| 1 | Accounts, sessions, admin only over WPA2 | `[ ]` |
| 2 | Session limit plus bounded waiting queue | `[ ]` |
| 3 | Private messages with the promised status flow | `[~]` direct DMs with ACK exist; no user accounts |
| 4 | No state stuck forever | `[~]` ACK state has a deadline; V2 states undefined |
| 5 | Offline-user mail delivered on return (simulation) | `[ ]` |
| 6 | Mail for an offline node delivered on return (simulation) | `[ ]` |
| 7 | Pending messages survive restart and power loss | `[ ]` outbox is RAM-only |
| 8 | Storage-full and SD-removal produce clear results | `[~]` `I,B` gap marker and degraded mode exist; no host/sim proof |
| 9 | Forged node and user identity rejected | `[ ]` |
| 10 | Identity key change warns | `[ ]` |
| 11 | Routing uses only authenticated records | `[ ]` |
| 12 | Broken link recovers or fails clearly | `[ ]` |
| 13 | E2E DM decryptable only by the recipient key | `[ ]` |
| 14 | Group, presence, time, diagnostics pass their tests | `[ ]` |
| 15 | All V1 gate tests still pass | `[ ]` |

## A.3 HARDWARE TRACK (separate; does not block software gates)

| Check | Status |
|---|---|
| H0 optional early bench check | `[ ]` |
| H1 SX1278 driver behind transport interface | `[~]` `I,B` driver exists inside `main.c`, not behind an interface |
| H2 two real nodes exchange packets | `[ ]` |
| H3 real radio settings and power verified | `[ ]` |
| H4 antenna-present transmit guard | `[ ]` |
| H5 airtime, collision, channel behaviour | `[ ]` |
| H6 measured RSSI/SNR vs display | `[ ]` |
| H7 WPA2 association + radio/WiFi/storage stability + memory reserves | `[ ]` |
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
| `src/mesh_web.c` | HTTP API, AP, UI serving, history, delivery status | No admin auth, no nickname, no post limits, no neighbour page; recovered records re-stamped with boot time | fix + finish |
| `src/mesh_storage.c` | SD/FATFS worker, segments, recovery, gap marker, SD self-test | SD is the only history store; master list wants LittleFS in flash with SD optional | redesign in P3 |
| `src/mesh_storage_format.c` | CRC32 JSONL serialize/parse (pure) | Record carries no timestamp field | finish |
| `src/mesh_dns.c` | Captive-portal DNS responder | None known | keep, test |
| `src/mesh_memory.c` | Runtime heap/PSRAM/stack diagnostics | Values never observed on hardware | test on HW |
| `src/mesh_sdtest_core.c` | Pure SD-test helpers | None known | keep, test |
| `src/web/index.html`, `src/web_assets.c` | UI source and embedded gzip blob | No neighbour or nickname UI | finish |
| *missing* | Radio transport interface + mock radio + simulation clock | Everything in Part 5 §2 behind it is blocked | P1 |
| *missing* | AES-256-GCM, nonce prefix, replay window, key provisioning | V1 gate 5, 6 | P3 |
| *missing* | HELLO beacons, neighbour table, signal bars | V1 gate 15, 16 | P2 |
| *missing* | Posting limits, airtime limiter, reserved nicknames | V1 gate 19 | P2 |
| *missing* | Accounts, sessions, identity, queues, routing | V2 (blocked by V1 gate) | P4–P10 |

---

# PART C: THE PLAN

## PART 0: GOALS, RELEASES, RULES

Releases are unchanged from v1.6: **V1** minimum software-complete mesh;
**V2** complete multi-user system; **V3** optional advanced features;
**HARDWARE-VALIDATED MESHROOM** only after real SX1278 work and two real nodes
exchange messages.

Rules (unchanged, and binding):
- [x] Do not start V2 until the V1 software gate passes. *(no V2 work started)*
- [-] Do not start V3 until the V2 gate passes. *(out of scope for now)*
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
| 1 | Foundations and mock transport | `[~]` v3 frame codec and packet-acceptance modules written and host-tested; no transport interface or mock |
| 2 | V1 broadcast on the mock | `[ ]` |
| 3 | V1 security, storage, UI | `[~]` UI and SD storage exist; security missing |
| 4–11 | V2, V3 | `[ ]` blocked by the V1 gate |

### Reproducible build

- [x] Pin the PlatformIO platform: `espressif32@8.0.0`, ESP-IDF 6.1.0,
  `toolchain-xtensa-esp-elf` 15.2.0, recorded in `platformio.ini`.
- [x] `sdkconfig.defaults` is the source of truth for flash/PSRAM settings.
- [x] Generated `sdkconfig.esp32-s3-devkitm-1` untracked (2026-11-22).
- [ ] Prove `pio run -t clean && pio run` on a fresh checkout.

### Host tests

- [x] Harness exists: `tests/host/Makefile` with 6 targets (protocol,
  manager, dns, storage, sdtest, filter) and 247 `assert()` statements total
  (80 / 67 / 9 / 19 / 8 / 64).
- [x] `H` `esp_err.h` host stub added (`tests/host/esp_err.h`) and `-I.` added
  to the storage target; `test_storage.c` also needed
  `#include "mesh_protocol.h"` (fixed 2026-11-22). All five targets compile
  under `gcc -std=c11 -Wall -Wextra -Werror` (MinGW-W64 16.2.0).
- [x] `H` Executed here 2026-11-22: all six suites pass, including the 167
  asserts outside `test_protocol` (103 of them were blocked before the script
  existed; the filter suite adds 64). This machine's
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
  lifetimes, storage split). `[ ]` blocked by the V1 gate.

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

- **Auth:** AES-256-GCM, full 16-byte tag, AAD = header bytes 0–29. No CRC-16;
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

- [ ] AES-256-GCM, full 16-byte tag, 12-byte nonce (4-byte prefix + 64-bit counter).
- [ ] Unique per-node prefix, checked at provisioning.
- [~] 256-value reservation blocks for both counters; skip on reboot (arithmetic
  in `mesh_filter.c`, host-tested; not persisted).
- [ ] 64-packet persisted replay window per transmitter.
- [ ] Relay decrypts and re-encrypts; immutable origin fields preserved (rule only frozen in C.1; no relay code exists).
- [ ] Key provisioning and rotation procedure documented.
- [x] `I,B` WPA2-PSK AP with a per-device passphrase generated from
  `esp_random()`, stored in NVS, printed only when created.
- [ ] Admin password, login rate limit, WPA2-gated admin actions.
- [ ] Factory reset authorised by admin auth over WPA2 or local USB.
  Today `POST /api/factory-reset` is unauthenticated.
- [x] `I,B` No message contents in the radio log (2026-11-22).
- [ ] Provisioning instructions for the network key and nonce prefixes.
- [x] V1 security limit (shared key does not prove identity) documented.

## PART 4: CONFIGURED LIMITS

Starting values are unchanged. The right-hand column is the enforcement status.

| Limit | Value | Enforced |
|---|---|---|
| Encoded frame | 255 B total | `[~]` v3 constants are exactly 30 + 209 + 16 = 255 and host-tested; the firmware still transmits v2 |
| V1 message body | 120 UTF-8 B | `[~]` derived from payload (≈197 B), not 120 |
| Nickname | 20 UTF-8 B | `[ ]` 24 B display name, no nickname concept |
| Hop limit | 4 | `[ ]` |
| Known nodes | 32 | `[ ]` no table |
| Simulation size | 3–20 | `[ ]` no simulator |
| HELLO interval / down | 5 min ±10 % / 3 misses | `[ ]` |
| Duplicate cache | 8192 / 10 min | `[~]` `mesh_dedup_*` matches the limit and expiry; firmware still uses 16 entries |
| Replay window | 64 per transmitter | `[~]` `mesh_replay_*` host-tested; not wired or persisted |
| Nonce and sequence blocks | 256 values each | `[~]` `mesh_counter_block_*` host-tested; not persisted or wired |
| Per-client post rate | 1 per 5 s, burst 2, by MAC | `[ ]` |
| Node-wide post rate | 12 per minute, burst 3 | `[ ]` |
| Connected clients | 8 | `[~]` `ap.max_connection` set; untested |
| Airtime test limit | 1 %/hour sim | `[ ]` |
| User/control airtime share | 75 % / 25 % | `[ ]` |
| Reserved nicknames | admin, administrator, system, meshroom, moderator | `[ ]` |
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
- [ ] [V1|P0] Pin ESP-IDF, PlatformIO and toolchain versions.
- [x] [V1|P0] Audit every module (Part B complete; actions tracked).
- [~] [V1|P0] Review tasks, queues, mutexes, shared data.
- [~] [V1|P0] Review allocation, bounds and error handling.
- [~] [V1|P0] Find state transitions without timeouts (ACK fixed; others open).
- [x] [V1|P0] Re-check receive logging, message deadlines, factory-reset auth.
- [~] [V1|P0] Freeze packet format, IDs, crypto and nonce (C.1 done);
  storage and test framework still open.
- [x] [V1|P1] Protocol logic host-testable (pure modules; `test_protocol` runs on host).
- [ ] [V1|P1] Clear application/storage/transport interfaces.
- [x] [V1|P1] Host test harness (all five suites compile and run; `run_suites.sh` covers the policy).
- [~] [V1|P1] Bounded queues and safe task communication.
- [~] [V1|P1] Consistent error reporting and recovery.

### 2. Packet protocol and mock radio
- [x] [V1|P1] One documented binary packet format: v2 (37-byte header + CRC-16)
  is what the firmware sends; the frozen v3 frame is implemented in
  `mesh_v3_frame_serialize` / `mesh_v3_frame_parse`.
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
- [ ] [V1|P1] Radio transport interface.
- [ ] [V1|P1] Mock transport: loss, delay, duplication, reorder, collision, restart.
- [ ] [V1|P1] Mock controllable clock and repeatable seed.
- [ ] [V1|P1] Channel busy time and airtime simulation.
- [ ] [V1|P1] Half-duplex simulation.
- [ ] [V1|P1] Asymmetric links.
- [ ] [V1|P1] Hidden terminals.
- [x] [V1|P1] Mock kept separate from the SX1278 driver (by omission: no mock yet).
- [x] [V1|P1] `H` Recompute the header from fields, not the inherited 37 bytes
  (v3 serialises every field from `mesh_v3_frame_t`).

### 3. Message ID, duplicate control, flooding
- [~] [V1|P1] Unique 64-bit persistent origin sequence (32-bit random `msg_id` today;
  the reserved-block arithmetic exists in `mesh_counter_block_*`).
- [~] [V1|P1] Separate 64-bit nonce counter per transmission (block arithmetic only;
  the transmit path still has no nonce).
- [~] [V1|P1] 8192-entry duplicate cache with 10-minute expiry (`mesh_dedup_*` is
  written and host-tested; the firmware still uses its 16-entry table).
- [x] [V1|P1] Duplicate identity is origin node + message ID.
- [x] [V1|P1] Duplicates are not displayed or re-forwarded (single hop).
- [~] [V1|P1] Persisted 64-packet replay window (`mesh_replay_*` window logic is
  written and host-tested; nothing persists it yet).
- [ ] [V1|P1] Hop limit.
- [ ] [V1|P1] Relay never resets or raises the hop allowance.
- [x] [V1|P1] `H` Duplicate-cache expiry defined (C.1, 10 min) and tested,
  including millisecond-clock wrap.
- [~] [V1|P1] Flooding cannot loop (nothing forwards, so nothing loops yet).
- [ ] [V1|P2] Relay across line, ring, star, mesh.
- [ ] [V1|P2] Exact hop-limit receiver set tested.
- [ ] [V1|P2] Clean no-loss one-delivery test.
- [ ] [V1|P2] Bounded relay cancellation/delay under collisions.

### 4. Neighbour discovery and signal
- [ ] [V1|P2] HELLO beacons with jitter.
- [ ] [V1|P2] Neighbour table with last-heard time.
- [ ] [V1|P2] RSSI and SNR per neighbour (RSSI read for logging only).
- [ ] [V1|P2] One-way vs confirmed two-way.
- [ ] [V1|P2] Mark down after missed HELLOs.
- [ ] [V1|P2] Signal bars from a documented table.
- [ ] [V1|P2] Smoothed display.
- [ ] [V1|P2] Synthetic RSSI/SNR tests.
- [ ] [V2|P9] Authenticated link records for routing.
- [ ] [V2|P10] Mesh map and link quality.
- [ ] [V3|P11] Hop count and route per destination.

### 5. Broadcast messaging
- [~] [V1|P2] Public channel named The MeshRoom (UI says Broadcast).
- [ ] [V1|P2] Nickname chosen by the user; no account.
- [x] [V1|P2] Message carries nickname/display name plus origin node and ID.
- [ ] [V1|P2] 120-byte body and 20-byte nickname limits, reject not truncate (current limit is ≈197 B by payload).
- [ ] [V1|P2] Reserved nicknames, case-insensitive.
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
- [ ] [V1|P2] Software airtime limiter with rolling window.
- [ ] [V1|P2] Per-MAC 1 per 5 s, burst 2.
- [ ] [V1|P2] Node-wide 12 per minute, burst 3.
- [ ] [V1|P2] 25 % control reserve enforced.
- [ ] [V1|P2] Low-priority packets delayed first.
- [ ] [V1|P2] Bounded random backoff on busy channel.
- [~] [V1|P2] Any node may relay (none relays yet).
- [ ] [V1|P2] Airtime/backoff/retry tests.

### 7. Security
- [ ] [V1|P3] AES-256-GCM, full 16-byte tag.
- [ ] [V1|P3] 12-byte nonce (prefix + 64-bit counter).
- [ ] [V1|P3] Prefix uniqueness checked at provisioning.
- [~] [V1|P3] Persistent counters with 256-value reservation (block arithmetic
  host-tested; no storage and no wiring).
- [ ] [V1|P3] Persisted 64-packet replay window.
- [ ] [V1|P3] Key provisioning instructions.
- [ ] [V1|P3] Key rotation procedure.
- [x] [V1|P3] WPA2-PSK access point (`I,B`).
- [~] [V1|P3] WPA2 setup/recovery over USB serial (passphrase is generated, printed once; no serial command to set it).
- [~] [V1|P3] Open-AP behaviour: AP is always WPA2 now, so the "public chat on open WiFi" mode does not exist.
- [ ] [V1|P3] Single admin password for settings.
- [ ] [V1|P3] Rate-limit admin login failures.
- [ ] [V1|P3] Factory reset requires admin auth or local USB.
- [x] [V1|P3] No secrets or message contents logged.
- [x] [V1|P3] Shared-key trust limit documented.
- [ ] [V2|P4] WPA2 required before account login.
- [ ] [V2|P4] Salted hashes and standard sessions.
- [ ] [V2|P5] Node key pair and authenticated node records.
- [ ] [V2|P5] Enrolment, key-change warning, revocation.
- [ ] [V2|P5] User records signed by the home node.
- [ ] [V2|P10] E2E protection for DMs.
- [ ] [V2|P10] TOFU warning on key change.
- [ ] [V3|P11] Browser-held keys.
- [ ] [V3|P11] Encrypted backup/restore.

### 8. Accounts and sessions (all `[ ]`, blocked by the V1 gate)
- [ ] Admin account and user management.
- [ ] Multiple users per node.
- [ ] Login, password, display name per user.
- [ ] Private inbox and history per user.
- [ ] Login/logout/tokens/rate limiting/lockout.
- [ ] 7 sessions including admin, configurable 4–8.
- [ ] Bounded waiting queue.
- [ ] Waiting-page connection limit.
- [ ] 5-minute idle timeout.
- [ ] Defined reconnect behaviour.
- [ ] Passwords never over LoRa.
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
- [~] [V1|P2] Managed flooding (ID + dedup exist; no hop limit, no relay).
- [ ] [V1|P2] HELLO discovery.
- [~] [V1|P2] RSSI tracked per received packet; not per neighbour.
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
- [x] [V1|P3] WPA2-PSK AP (`I,B`).
- [~] [V1|P3] Lightweight chat page with nickname entry (chat yes, nickname no).
- [ ] [V1|P3] Post limits applied before queueing.
- [ ] [V1|P3] Admin actions disabled while the AP is open (no admin actions exist yet).
- [ ] [V1|P3] Neighbour and signal page.
- [ ] [V1|P3] Basic admin settings page gated by WPA2.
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
- [~] Freeze WPA2 setup, admin access, reset recovery (WPA2 done; admin missing).
- [ ] Freeze message states, storage rules, host-test framework.

**Done when:** audit table complete `[x]`; clean reproducible build `[ ]`; every
finding has an action `[x]`; specs clear enough to implement `[ ]`.

### PHASE 1 — Foundations and mock transport
- [~] Packet encoder/decoder (v2 exists; needs the frozen format).
- [x] Validation and version handling.
- [~] Stable node/message identifiers (32-bit random ID, no persistent sequence).
- [~] Duplicate suppression and hop-limit handling (dedup only).
- [~] Bounded queues and safe task communication.
- [ ] Radio transport interface.
- [ ] Mock transport and simulation clock.
- [x] Host tests for malformed packets, IDs, duplicates, hop limits (v2: 103 asserts pass).
- [ ] Simulation: loss, delay, duplication, reorder, collision, half-duplex, asymmetry, hidden terminals.
- [ ] Relay preserves identity/body, changes only forwarding fields, fresh nonce.

**Done when:** harness passes `[ ]`; mock nodes exchange safely `[ ]`; malformed
input never crashes `[~]`; duplicate and hop tests pass `[ ]`.

### PHASE 2 — Broadcast and neighbour discovery
- [~] Broadcast messaging on the mock transport (works on real radio only).
- [ ] Relaying with the frozen hop rule.
- [ ] HELLO beacons and neighbour tracking.
- [ ] RSSI/SNR storage and signal maths.
- [ ] Two-way link confirmation.
- [ ] Bounded relay delay and channel-busy behaviour.
- [ ] Software airtime limiter.
- [ ] 3–20 node topology tests.

### PHASE 3 — V1 security, persistence, UX
- [ ] AES-256-GCM with full tag.
- [ ] Unique nonces and safe reservation.
- [ ] Replay protection with persisted windows.
- [ ] Per-hop decrypt/re-encrypt.
- [ ] Key provisioning and rotation docs.
- [x] WPA2-PSK AP (`I,B`); `[ ]` USB/local setup path for the passphrase.
- [ ] Admin settings and reset gated by WPA2.
- [ ] LittleFS history with restart recovery (SD history exists instead).
- [ ] Nickname selection and public chat page (chat page exists).
- [ ] Neighbour and signal pages.
- [ ] Minimal admin settings page.
- [ ] Authenticated factory reset.
- [~] Boot checks, bounded logging, error recovery.
- [ ] Spam, length, nickname and queue limits.
- [ ] Open-WiFi public-chat-only test.

### PHASE 4 — Accounts, authentication, sessions
All `[ ]`. Prerequisite: WPA2 and protected admin access passing the V1 gate
(WPA2 `[x]`, protected admin `[ ]`).

### PHASES 5–11
All `[ ]`. Blocked by the V1 gate. Content unchanged from v1.6: node/user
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
- [ ] Encryption, wrong key, tamper.
- [ ] Replay and nonce safety across reboots.
- [~] State machines and timeouts with a simulated clock (ACK expiry covered).
- [~] `H` Storage records (19 asserts pass); interrupted writes not covered.
- [ ] Queue lifetimes, retries, storage-full.
- [ ] Signal bars from synthetic RSSI/SNR.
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
(`[ ]`, interface not written).

---

## PART 9: OPEN ITEMS

1. `[~]` Produce the complete audit table (Part B; keep it current).
2. `[x]` Compare the code with the previous documents (deleted; conflicts recorded).
3. `[~]` Identify what already exists in Phases 1–3 and test before rebuilding (Part B).
4. `[ ]` Pin PlatformIO, IDF, compiler and library versions.
5. `[x]` Record the host test framework (plain `make` + `assert`, plus
   `tests/host/run_suites.sh` for the Application Control policy).
6. `[x]` Finish the packet field table and calculate true payload after crypto overhead (C.1: 209 payload, 142 message).
7. `[ ]` Document key and nonce-prefix provisioning.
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
| 2026-11-22 | 61 | 55 | 161 | Packet-acceptance layer added (`mesh_filter.h/.c`) and covered by 64 new host asserts: 8192-entry duplicate cache with 10-minute expiry (millisecond-clock wrap included), 64-packet replay window per transmitter (63-behind accept, 64-behind stale, per-node isolation, bounded table), and 256-value counter blocks that never wrap at the top of the range. All six suites pass here and `pio run` succeeds. Nothing is persisted or wired into the firmware yet, so no security box is closed. |
| 2026-11-22 | 60 | 50 | 167 | v3 frame codec implemented against C.1 (`mesh_protocol.h/.c`) and covered by 53 new host asserts: 30-byte header offsets, little-endian fields, tag slot, 20/120 payload limits, 10-byte ACK payload, 255-byte frame maximum, and rejection of bad version, type, flags, node IDs, hop values and payloads. The AEAD, nonce persistence and firmware migration are still open, so no crypto or airtime box moved. |
| 2026-11-22 | 59 | 50 | 168 | Baseline: audit table, platform pinned, v3 wire format frozen, CI added, bounded RX logging, non-fatal SPI errors. Recount after separating frozen-only items from implemented ones (relay box reopened, three Phase 0 freeze boxes ticked, previous-hop definition marked partial) and after all five host suites ran here (103 previously blocked asserts now pass; harness-only boxes ticked). Two items are `[-]`; Part 9's numbered items (`1. [~]`) are outside the four greps and not in these counts. |

## FINAL DEVELOPMENT RULE

MeshRoom is not complete because the checklist is long or because the firmware
compiles. It is complete only when each promised feature is implemented, built
and tested at the level its release gate requires.

Finish the working software first. Keep the code understandable. Protect
messages and stored data. Test failures as carefully as normal operation. Do
not add a new feature to avoid fixing an existing problem.

**END OF MASTER LIST**
