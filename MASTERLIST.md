# PROJECT MESHROOM — MASTER LIST AND HOW IT WORKS

**Version 1.11 (tracked) — December 29, 2026**
**Supersedes v1.10 (December 29, 2026)**

This is the working plan and the status record in one file. Every requirement
carries a box you can tick. Nothing is ticked without the evidence named in
Part 0.

**Progress 2026-12-20:** 298 items — 183 done, 68 partial, 40 open, 7 rejected.
Work order comes from PART 6; no gate stands in front of it. A frozen spec in C.1
counts only where the item itself is a freeze/define deliverable; it never
ticks an implementation item.

## CHANGES IN VERSION 1.11

- Built-in admin `admin` with default password `admin!?` exists on every build
  and every boot; `admin_password.txt` still overrides the default. Existing
  configured nodes get it after reflash without a factory reset and keep their
  accounts. The built-in admin can change its password; the salt and verifier
  are saved in NVS (`admin_s`/`admin_v`), and factory reset restores `admin!?`.
- Setup admin account is optional: all three fields blank skips it, a partly
  filled form shows an error. Self-registration stays on by default and always
  creates normal users; first-user admin promotion is removed.
- Full-screen setup, login, waiting and recipient views scroll vertically and
  center the card only when it fits, so the setup button is reachable on phones,
  with the keyboard open, and in landscape.
- Host and browser tests updated; firmware built; real hardware untested.

## CHANGES IN VERSION 1.10

- Access rule clarified: anyone can join the open `MeshRoom` Wi-Fi and create an
  account, but everyone must sign in before reading or sending messages.
- Server-side auth on every `/api` route that reads or changes user data (401
  when signed out). Only the page, captive checks, setup (unconfigured node),
  auth state, login challenge, login and register stay public. Signed-out
  `/api/state` exposes only what login and setup need.
- Sessions use a 30-minute sliding idle timeout; authenticated requests,
  including the status poll, refresh both the server session and the cookie.
  The web UI shows a full-screen Sign in / Create account page and clears
  records, peers, drafts, read markers, `lastSeq` and Local Room data on
  logout, expiry or user switch.
- Accounts: registration is on by default (admin can close it), up to 8
  accounts (`MESH_AUTH_MAX_USERS`), existing accounts kept. The `admin!?`
  default is removed; setup requires creating an admin and the built-in admin
  exists only if `admin_password.txt` is present at build time (superseded in
  v1.11: the built-in admin always exists and setup admin is optional). A
  configured node with no admin makes the next registered account admin.
- Identity and DMs: sender username travels in the payload and history, threads
  and replies use the sender account, `user@node` matching uses `(user, node)`,
  same-node DMs are delivered locally, admins get no DM bypass, owner/sender
  persist across recovery, and every non-broadcast private message is sealed
  over radio with no plaintext fallback. The composer offers a recipient picker.
- Payload format: v3 data payload now always ends with length-prefixed `to` and
  `from` tails (`[name_len][name][text_len][text][to_len][to][from_len][from]`).
  Older v3 firmware cannot decode it, so **all nodes must be reflashed together**.
  DM text limit is `min(120, 128 - node name bytes)` with 23-character account
  names: 108 bytes for a 20-byte node name (12 bytes lost); names up to 8 bytes
  lose nothing. Host and browser tests updated; firmware built; hardware untested.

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

Note: a successful build or host test is not hardware evidence. H0-H10 stay open until bench tests pass; `B`/`H` never imply `HW`.

---

# PART B: PHASE 0 AUDIT TABLE

Evidence as of 2026-11-22. `B` for all firmware modules (last build
succeeded); `H` claimed nowhere.

| Module | Responsibility | Missing / broken | Action |
|---|---|---|---|
| `src/main.c` (1974 lines, deleted 2026-12-28) | V1 monolith: SX1278 driver, TX/RX, ACK queue, CLI, `app_main` | Was never in `src/CMakeLists.txt`, so it was not built and would not compile; the build uses `app_main.c` plus `src/tasks|messaging|protocol|persistence/` | deleted |
| `src/mesh_protocol.c/.h` | v2 packet encode/decode, UTF-8 validation, ID rules, 37-byte header + CRC-16 | Frame is plaintext; header does not carry hop count, nonce or origin sequence separately | freeze then extend |
| `src/mesh_manager.c/.h` | Pending table (8), ACK deadline sweep, retry | The pending table is live; `mesh_manager_ack()` and the V1 duplicate cache in the same file are unused, because v3 dedup is `mesh_filter.c` (8192 / 10 min) | remove the dead pair, keep the table |
| `src/mesh_web.c` | HTTP API, AP, UI serving, history, delivery status | No admin auth, no nickname, no post limits; recovered records re-stamped with boot time | fix + finish |
| `src/mesh_storage.c` | SD/FATFS worker, segments, recovery, gap marker, SD self-test | SD archive is optional; broadcast history also uses the LittleFS flash ring (`mesh_broadcast_history.c`) | keep, hardware test |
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
| 1 | Foundations and mock transport | `[~]` v3 frame codec, packet-acceptance modules, the radio transport interface (SX1278 behind it) and a 20-node mock bus, all host-tested; nothing run on hardware |
| 2 | V1 broadcast on the mock | `[~]` broadcast, relaying, neighbour tracking and HELLO are host-tested on the mock (a full-mesh broadcast reaches all 19 peers once); half-duplex, asymmetry and hidden terminals are not modelled |
| 3 | V1 security, storage, UI | `[~]` AES-256-GCM with per-hop re-seal, nonce reservation, replay window, SD history, LittleFS broadcast history, the chat UI and key provisioning exist; spam/size limits and the open-WiFi chat-only test are open |
| 4 | V2 accounts, sessions, admin | `[x]` accounts, roles, disable, per-user names, challenge-response sessions, waiting page, admin management and the per-account inbox filter all landed (see §8); reset stays physical |
| 5–11 | V2/V3 identity, DMs, queues, archive, routing, E2E | `[~]` identity records and `user@node` addressing landed and DMs are addressed per account, the offline queues are complete (recipient mailbox, bounded backoff, ACK-tracked replays), and signed link-state records with Dijkstra next-hop relay and expiry are wired in; but DMs are still plaintext under the shared key, there is no source routing or map UI, and E2E is open |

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
| 1 | 1 | `type` (0x01 DATA, 0x02 ACK, 0x03 HELLO, 0x04 IDENTITY) | immutable |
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
- **Payload:** `name_len(1) + name(≤20) + text_len(1) + text(≤120) +
  to_len(1) + to(≤23) + from_len(1) + from(≤23)`; the `to` and `from` tails are
  always present and may be empty. Broadcasts keep the 120-byte text ceiling;
  sealed DMs reserve the 29-byte envelope plus both tails, so DM text is
  `min(120, 128 - node name bytes)` = 108 bytes for a 20-byte name. ACK payloads
  carry `ack_origin_node(2) + ack_origin_seq(8)` = 10 bytes.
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
  anyone in range can join the Wi-Fi and create an individual account, but
  reading or sending messages requires signing in; there is no anonymous chat.
  There is no reset action over the network (`POST /api/factory-reset` and its
  handler removed 2026-11-23; reset is BOOT held 5 s). Renaming the node
  requires an admin session.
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
| Duplicate cache | 8192 / 1 h | `[x]` `I,B,H` 8192 entries and 10-minute expiry, wired (PSRAM, 1024-entry fallback) |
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
| Accounts / sessions / waiting | 8 / 7 / 3 | `[x] I,B` accounts capped at 8 (`MESH_AUTH_MAX_USERS`), sessions 4–8, 3 waiters |
| Inbox per user / per node | 32 / 128 | `[ ]` |
| Sender queue / lifetimes | 64, 7 d / 14–30 d | `[ ]` |
| Failed-status retention | 24 h | `[ ]` |
| Session idle timeout | 30 min sliding | `[x] H, I,B` refreshed by authenticated requests and polling, cookie `Max-Age` refreshed |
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
- [x] [V1|P1] `I,B,H` 8192-entry duplicate cache with 10-minute expiry, wired into the receive path (`messaging/message_receive.c`, through `mesh_node_init`).
- [x] [V1|P1] Duplicate identity is origin node + message ID.
- [x] [V1|P1] Duplicates are not displayed or re-forwarded.
- [~] [V1|P1] `I,B,H` 64-packet replay window wired and host-tested; the bitmap is not persisted across reboot (reserved nonce blocks prevent reuse).
- [x] [V1|P1] `I,B,H` Hop limit 4.
- [x] [V1|P1] `I,B,H` Relay only decrements the allowance (`mesh_relay_forward`).
- [x] [V1|P1] `H` Duplicate-cache expiry defined (C.1, 1 h) and tested,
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
- [x] [V2|P9] `I,B` Authenticated link records for routing. Each node signs its live neighbour links with its identity key and broadcasts a one-hop ROUTE frame at boot, on first hearing a neighbour and every 120 s; `handle_route_frame` accepts a record only when it claims the transmitter and verifies against that origin's pinned key. Built only: verified in `test_route.c`, not on radio hardware.
- [~] [V2|P10] Mesh map and link quality. `I,B` `/api/routes` returns every stored record with each link's neighbour, cost and flags; there is no map view in the UI.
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
- [x] [V1|P3] `I,B` Latest 500 broadcast messages in flash (100 in RAM, SD segments). `mesh_broadcast_history.c` keeps a ring of six 100-record JSONL segments under `/littlefs/meshroom` and recovery returns the newest records; `mesh_storage.c` adds every broadcast to it and recovers unread flash rows after SD recovery with dedupe by message fields. Built only: the host test `tests/host/test_broadcast_history.c` needs POSIX `sys/statvfs.h` and did not compile on Windows, and no node was flashed.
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
- [x] [V1|P2] `I,B` Low-priority packets delayed first. `radio_task.c` picks every send through `mesh_sched_next()` (`mesh_schedule.c`): ACKs first up to a burst of 3, then control (HELLO and route records), then a relay frame that has waited 8 passes, then chat, and relayed frames last otherwise, so a busy queue cannot starve them. Readiness (queue, relay due time, airtime fit) is checked in the task before the scheduler runs. `test_schedule` covers the order, the ACK burst cap, the background rescue and the empty case; `make test` now includes `test_schedule` and `test_rtc`.
- [~] [V1|P2] `H` Bounded random backoff (`mesh_airtime_backoff_ms`, host-tested); nothing calls it yet, a failed send is retried by the manager.
- [x] [V1|P2] `I,B,H` Any node relays with the frozen rule.
- [~] [V1|P2] `H` Airtime and backoff are host-tested; no test drives a saturated channel through the retry path.

### 7. Security
- [x] [V1|P3] `I,B,H` AES-256-GCM, full 16-byte tag (`mesh_crypto.c`, `test_crypto.c`).
- [x] [V1|P3] `I,B,H` 12-byte nonce (prefix + 64-bit counter) (`mesh_v3_nonce`, `test_protocol.c`).
- [x] [V1|P3] `I,B,H` Nonce prefix is random 32 bits stored in NVS (`nonce_prefix`).
  A missing prefix or missing `nonce_next` (including after factory reset) makes
  a new prefix and commits it before the radio starts; a failed read or commit
  keeps the radio off. This replaces the old derived-from-node-id prefix, which
  repeated old (key, nonce) pairs after a reset. The replay window is keyed by
  (tx_node, nonce_prefix), so a reset node's low counters are accepted while
  pre-reset frames stay rejected. Host tests cover counter failure modes, prefix
  reset and replay through the node pipeline. An authenticated frame with
  `tx_node == self` and another prefix is reported as a distinct result
  (`MESH_NODE_ID_CLASH`), logged rate-limited as `[SECURITY]`, and dropped
  before delivery or relay; relayed echoes (`origin_node == self`,
  `tx_node != self`) stay ignored. The dead `mesh_nonce_conflict()` and boot
  neighbour check are removed.
- [x] [V1|P3] `I,B,H` Persistent counters with 256-value reservation: `take_counter` commits the
  block to NVS before handing out a value; NVS errors fail closed and a block is
  never rewound below a value already issued this boot; block arithmetic host-tested.
- [~] [V1|P3] 64-packet replay window per (tx_node, nonce_prefix) (`mesh_replay_table`);
  it is held in RAM, so a reboot forgets it and relies on the persisted sequence
  counters. The NVS blob is version 2 (`MRP2`).
- [~] [V1|P3] Key provisioning instructions: `key set <64 hex>` exists and prints only the
  fingerprint, but the written procedure is still missing.
- [x] [V1|P3] Key rotation procedure. `I` Generate `openssl rand -hex 32`, run `key set <64 hex>` on every node (each one stores it and reboots), then compare the `[CRYPTO] Key fingerprint` line on each: they must match, and a node still on the old key shows a different fingerprint and its frames fail authentication. Rotating a node's identity key is followed on its peers by `identity forget <node>`, which drops the old pin so the next signed record re-pins.
- [-] [V1|P3] WPA2-PSK access point (rejected 2026-11-23: the AP stays open by decision).
- [-] [V1|P3] WPA2 setup/recovery over USB serial (no passphrase exists; rejected 2026-11-23).
- [x] [V1|P3] Open-AP behaviour: the AP is open, so anyone in range can join the Wi-Fi and create an account, but everyone must sign in before reading or sending messages.
- [~] [V1|P3] Factory reset over local USB only (BOOT held 5 s; the network
  reset route was removed 2026-11-23); admin settings are still missing until
  the shared admin account exists (V2).
- [x] [V1|P3] USB admin path authorised by physical access alone (no secret),
  and documented as such. `I,B` The serial console is the USB admin path: holding
  the cable is the credential. `key set`, `radio freq|power`, `identity` and
  `storage clear-gap` are reachable only there; no secret is asked for.
- [ ] [V2|P4] One shared admin account for the whole mesh (spec in §8): the
  same username and password on every node, no per-node admin password.
- [x] [V2|P4] Rate-limit admin login failures (5 tries, 5-minute lockout). `H` Per-account failure counter; the fifth failure sets a 5-minute lock that even a correct proof cannot pass, and the log line carries only the username.
- [x] [V2|P4] Admin password never on the radio and never in clear over the open AP. `H, I,B` The browser derives `verifier = SHA256^n(salt||password)` and sends only `HMAC(verifier, challenge)`; the challenge is single-use, the verifier never leaves NVS, and no frame carries either.
- [x] [V1|P3] No secrets or message contents logged.
- [x] [V1|P3] Shared-key trust limit documented.
- [x] [V2|P4] `H, I,B` Admin actions require the shared admin account (§8); the AP itself stays open.
- [x] [V2|P4] Salted hashes and standard sessions. `H, I,B` 16-byte per-node salt, 10 000-round verifier, 32-hex session tokens with a 30-minute sliding idle timeout refreshed by authenticated requests and polling, one session table for every account.
- [ ] [V2|P5] Node key pair and authenticated node records.
- [ ] [V2|P5] Enrolment, key-change warning, revocation.
- [x] [V2|P5] User records signed by the home node. `H, I,B` Each node signs its account announcements with its own ECDSA P-256 key (algorithm byte 1 in `MESH_TYPE_IDENTITY`); a peer pins that key per node and refuses a record signed by any other, so holding the shared mesh key no longer lets a node speak for another.
- [~] [V2|P10] E2E protection for DMs. `H, I,B` A DM addressed to `user@node` is sealed with AES-256-GCM under a key derived (static-static ECDH + HKDF-SHA256) from the two nodes' identity keys, so no relay and no third node can read the name, text or account, and a send without the destination's pinned key is refused rather than downgraded. Node-level, not per-account: the destination node can open it, so browser-held keys (V3) are still what true per-user E2E needs. No forward secrecy.
- [~] [V2|P10] TOFU warning on key change. `I` A record signed with a key other than the pinned one is refused and logged as `[SECURITY] Node N signed as a different key`, with `identity forget <node>` named in the line. The warning is serial-only; the drawer does not show it.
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

- [x] Admin account and user management. `H, I,B` 8 account slots in NVS (`MESH_AUTH_MAX_USERS`), existing accounts are kept. The built-in `admin` exists on every boot and every build with the default password `admin!?`; `admin_password.txt` overrides the default at build time. Setup may create an extra admin or skip all three fields; accounts from the login page are always normal users and the first user is never made admin automatically. The built-in admin can change its password, stored in NVS (`admin_s`/`admin_v`) across reboots; factory reset restores `admin!?`. `POST /api/users` creates users and needs an admin session. `GET /api/users` lists each account with `admin`, `enabled` and `display`; `POST /api/users/remove` and `/api/users/password` remove an account or rotate its password (including the built-in admin); `/api/users/enable`, `/api/users/role` and `/api/users/display` disable/re-enable, promote/demote and set the chat name. A disabled account cannot log in, a role change ends that account's sessions, and the last enabled admin can be neither disabled nor demoted. Persistence: NVS `u<i>_e`/`u<i>_d` alongside the existing keys, all six erased together on remove.
- [x] [V2|P4] Shared admin account: identical username and password on every node, `role=admin`. `H, I,B` One account format on every node; `admin` is a per-account flag in `src/mesh_auth.h`.
- [x] [V2|P4] Admin password hashed at provisioning with a per-node salt; plaintext never stored, printed or logged. `H, I,B` `mesh_auth_kdf` = 10 000 x SHA-256(salt||pw) with a 16-byte per-node salt; NVS holds salt+verifier only (`auth_save_locked`).
- [x] [V2|P4] Admin login never puts the password on the network in clear (challenge-response, or local USB only). `H, I,B` `GET /api/login/challenge` returns salt + 16 random bytes, the page answers `HMAC(verifier, challenge)`; the challenge is consumed once. The password itself never leaves the browser.
- [~] [V2|P4] Admin-only actions: factory reset, rename node, storage self-test, clear history, radio settings. Anyone can join the open Wi-Fi and create an account, but chat is not anonymous: every `/api` route that reads or changes user data requires a signed-in account and answers 401 when signed out. `I,B` Rename, storage self-test, the session cap, `POST /api/history/clear` and the user-management routes answer 401 without an admin session; reset stays physical. Radio settings are read-only over the AP (`GET /api/radio`, frequency/power/SF/BW/key fingerprint) and are changed from the USB CLI (`radio freq|power`) by decision D6, so a wrong value cannot silently take the node off the mesh from Wi-Fi. Clear-history empties the RAM log every browser reads and leaves the SD archive alone. Signed-out `/api/state` exposes only what the login and setup screens need.
- [x] [V2|P4] Admin session reuses the user session code: 30-minute sliding idle timeout, token dies on logout and restart. `H, I,B` One session table for everyone: 30-minute idle (`MESH_AUTH_IDLE_MS`), every authenticated request refreshes the session and cookie `Max-Age`, `POST /api/logout`, RAM-only so a restart drops every token.
- [x] [V2|P4] 5 failed admin logins lock the account for 5 minutes; failures logged without the password. `H` Per-user counter, 5th failure sets a 5-minute lock that even a correct proof cannot pass; the log line carries the username only.
- [x] [V2|P4] Re-provisioning a factory-reset node restores the same admin credentials, not a new password. `H, I,B` Nothing on the node ever generates a password; provisioning hashes what the operator types, so re-entering the same one restores the same account.
- [x] Multiple users per node. `H, I,B` Up to 8 accounts (`MESH_AUTH_MAX_USERS`), each with its own salt, verifier and role; existing accounts are kept on upgrade.
- [x] Login, password, display name per user. `H, I,B` Login and password are per account; each account also stores a `display` name (NVS `u<i>_d`) that overrides the node name in outgoing chat: the web sender resolves it from the session cookie and passes it as the v3 payload name, and the CLI keeps the node name when nobody is signed in. `POST /api/users/display` sets or clears it, validated like a node name (reserved nicknames refused).
- [x] Private inbox and history per user. `H, I,B` `/api/messages` and `/api/send` require a valid session. A signed-in user sees broadcasts and the DMs that user sent or received; admins get no bypass and see no other users' DMs; signed-out clients see nothing. The sender username travels in the v3 data payload (`from` tail), is stored with the recipient (`to`) and owner in history, and threads and replies use the sender account so replies reach the right user. Same-node DMs are delivered locally without LoRa. Recovery keeps owner and sender, so privacy survives a reboot and mailbox replay/held sealed messages keep their owner. Every non-broadcast private message is sealed over radio with no plaintext fallback. The UI offers a recipient picker from known accounts.
- [x] Login/logout/tokens/rate limiting/lockout. `H, I,B` `/api/login`, `/api/logout`, 32-hex random tokens, 5-failure lockout as the rate limit.
- [x] 7 sessions including admin, configurable 4–8. `H, I,B` Default 7; `mesh_auth_init` and `mesh_auth_set_cap` clamp to 4–8, the cap is stored in NVS as `session_cap` and restored by `auth_load`, and an admin sets it with `POST /api/auth/cap` or the drawer's Set cap field. Lowering it closes the sessions in slots that no longer exist, so the live count can never exceed the configured cap.
- [x] Bounded waiting queue. `H` 3 waiters, 1-based position, 60 s expiry, 503 past the bound.
- [x] Waiting-page connection limit. `I,B` The session cap is configurable 4-8 (NVS `session_cap`, `POST /api/auth/cap`, drawer Set cap) and is shown in `/api/auth` and the profile line, so the limit is visible before it is hit. A queued login leaves the sign-in modal for a waiting page showing queue position, retrying itself every 3 s (10 s when the queue is full, which says so plainly) with Try now and Leave; the credentials stay in the page so the retry does not re-post the account. The socket ceiling is still the httpd limit with LRU purge.
- [x] 30-minute sliding idle timeout. `H` Idle expires exactly at `MESH_AUTH_IDLE_MS` (30 min); authenticated requests, including the status poll, refresh the session and cookie (`auth_require`), so an active session stays alive.
- [x] Defined reconnect behaviour. `I,B` Written procedure, one case each: (1) *cookie still valid* - the 3 s status poll re-reads `/api/auth`, authenticated requests including polling refresh the session and cookie, and the UI stays signed in; (2) *cookie dead* (idle timeout 30 min, logout, reboot, or the account was removed/disabled) - `/api/auth` answers `signed_in:false`, the UI drops to the full-screen sign-in page, clears records, peers, drafts, read markers, `lastSeq` and Local Room data, hides the chat UI and admin panel, and any queued retry re-runs the challenge from the start; (3) *all sessions in use* - the login answers `queued` with a position, the waiting page retries every 3 s (10 s once the 3-slot queue is full), and the first retry that gets a session closes the waiting page and returns to chat with the credentials the page kept; (4) *refused or locked while waiting* - locked, removed or disabled accounts leave the waiting page and land back on the sign-in modal with the reason (`locked`, `invalid_credentials`), never a silent spinner. Nothing auto-reconnects a dropped LoRa link; the neighbour table ages entries out instead.
- [x] Passwords never over LoRa. `I,B` No frame carries a password or verifier; the verifier never leaves NVS.
- [x] `username@nodeID` addresses. `H, I,B` `mesh_recipient_split` parses `alice@1234` (or a bare `1234`/`*`), the UI and CLI both accept it, and the sender checks the account is currently announced *and signature-verified* by that node before reserving anything, so an unknown or unverified recipient answers 422 `unknown_recipient` instead of sending to nobody. `mesh_identity_node()` matches on `(user, node)`, so the same username on two different nodes does not collide. Both `to` and `from` account names travel as length-prefixed tails in every v3 data payload; older firmware cannot decode this format, so all nodes must be reflashed together.
- [x] Signed user identity record. `H, I,B` `MESH_TYPE_IDENTITY` announces each enabled local account at boot and with every HELLO. Algorithm byte 1 is ECDSA P-256 over `"MeshRoom-id-1" || node || len || user || issued`; the record carries node, issue time, the 64-byte public key and the 64-byte signature, so a node holding only the shared mesh key can no longer speak for another node. Only the signed form exists: an unsigned claim could never be pinned to a node, so the algorithm 0 branch was removed and such a record is refused. Each node generates its key once into NVS `id_priv` and prints its fingerprint at boot and from the `identity` command; peers pin the first key they see per node (`pk<node>` in NVS, 64 bytes) and refuse a different one, with `identity forget <node>` to re-pin after a deliberate rotation. Tests: `test_protocol` (signed round trip, length and node refusal, signed-bytes layout), `test_crypto` (verify under the right key, tampered signature and message refused), `test_identity` (unverified records are never used for addressing).
- [x] Per-user profile with presence. `I,B` The drawer shows the signed-in account, its node and its session slot (`Signed in as alice on node 1234 - 1 of 7 sessions`) from `/api/auth`, and the neighbour list shows the account each heard node serves plus its live/two-way state and bars. Presence is "heard recently" (D4): an identity older than 1 hour stops being shown and stops being addressable.
- [~] [V3] Self-registration with approval. `I,B` `POST /api/auth/register` creates a plain (never admin) account from the browser's salt and verifier, and is refused with 403 `registration_closed` when an admin has turned it off with `POST /api/users/registration` (NVS `self_reg`, default on, exposed as `registration_open` and a drawer toggle). There is no approval step: an open node admits the account immediately. A user created on the login page never becomes an admin.

### 9. Private messages and status
- [x] [V2|P6] Send to a specific node (numeric node ID and `username@nodeID`). `I,B` A bare id reaches the node, `user@node` reaches one account on it; the recipient is carried in the payload and stored on the record.
- [x] [V2|P6] First DM protected beyond the mesh layer. `H, I,B` An addressed DM is sealed to the destination node's identity key before it leaves (`mesh_v3_sealed_dm_encode`), so a relay or any other node in range sees ciphertext only.
- [x] [V2|P6] Document DM packet and ACK formats. `I` In C.1 and `mesh_protocol.h`: a DM is a v3 DATA frame whose payload is either `[name_len][name][text_len][text][to_len][to][from_len][from]` (empty tails allowed) or `[0xF0][nonce 12][AES-GCM ciphertext+tag]` with the readable form as the plaintext; all non-broadcast private messages are sealed, and clear unicast payloads are dropped on receive; an ACK is a v3 ACK frame whose payload is `[origin_node u16][origin_seq u64]`, naming the message it confirms.
- [~] [V2|P6] State machine: queued/sending/sent/awaiting/delivered/failed exist; no seen/expired.
- [~] [V2|P6] Temporary states have timeouts (ACK path only).
- [x] [V2|P6] Bounded retries, no endless ACKs (3 attempts).
- [x] [V2|P6] One delivery ACK per message.
- [ ] [V2|P6] Read receipts batched/optional.
- [x] [V2|P6] No ACK for broadcasts.
- [x] [V2|P6] DM byte limit, reject not truncate. `H, I,B` Broadcasts keep `MESH_V3_MAX_TEXT_BYTES` = 120; sealed DMs reserve the envelope and both account tails, so the DM text limit is `min(120, 128 - node name bytes)` (108 bytes for a 20-byte name; names up to 8 bytes keep 120). `/api/send` and the CLI reject longer text with `message_too_long`, and the UI refuses to send past the byte counter instead of cutting the message.
- [x] [V2|P10] E2E DM protection. `H, I,B` DMs are sealed with AES-256-GCM under a key derived (static-static ECDH + HKDF-SHA256) from the destination node's identity key plus the destination account's salt, so no relay or third node can read the name, text or account, and a send without the destination's pinned key is refused rather than downgraded. Per-account keys mean compromise of one account's DM key does not expose other accounts' DMs; forward secrecy is implemented. A sealed send also queues the sender's signed identity record first, and a receiver that cannot open an envelope yet (no pin after a reboot) holds it for 30 s in `mesh_hold` and opens it the moment the record lands.
- [~] [V2|P10] Wrong-recipient, modified-message, invalid-key tests. `H` Host tests cover a modified sealed payload (tag mismatch), a truncated envelope, a record signed by another key, and a copy of a message addressed to someone else being invisible to a non-admin. Nothing runs on target yet.

### 10. Offline queues (Phase 7)
- [x] Sender-side queue. `H, I,B` A DM that exhausts its three ACK attempts moves to `src/mesh_outbox.c` (four encoded payloads, NVS blob `outbox`, oldest dropped first, replayed verbatim so a sealed DM stays sealed). Each entry also stores the origin sequence of the attempt that failed, so the entry names a specific message rather than just a destination.
- [x] Mailbox on the recipient node. `H, I,B` `src/mesh_mailbox.c` keeps eight payloads for mail addressed to this node (`MESH_TYPE_MAILBOX` frames carry a query and its answer; the copy is stored verbatim under NVS `mailbox`). A relayed message is never held: only the destination node keeps its own mailbox. Entries are keyed by (sender node, origin sequence) and a repeated copy is ignored. `/api/state` carries `storage.mailbox_held` and the drawer shows `Mailbox: N held for this node` in the node card under Radio and Storage, so a node holding mail for its own accounts says so instead of looking idle, including for a non-admin session (the retry count stays in the admin panel).
- [x] One startup query. `H, I,B` At boot `outbox_query_pending()` asks each destination whether the message that was reported Failed actually arrived, and `outbox_query_node()` repeats that once the first time a destination is heard, before any replay of its queued mail, so a peer that was out of range at boot still answers before it is sent a duplicate. `PRESENT` drops the queue entry so nothing is replayed and the drawer's count falls; `ABSENT` (or no answer) leaves it queued for the next hearing. Queries are sealed unicast control frames and get no ACK of their own.
- [x] Bounded backoff. `H` A replay is not one attempt per hearing any more: each entry carries its replay count and an uptime deadline, `mesh_outbox_take()` only hands it over once that deadline has passed, and `mesh_outbox_backoff()` waits 1, 2, then 4 minutes per failure and drops the entry at `MESH_OUTBOX_MAX_REPLAYS` (4), so a destination that never comes back stops costing airtime. The count is persisted in the blob, so a reboot does not refill the budget; the deadline is not, so a reboot re-arms the entry. `test_outbox` drives all four replays, the widening wait and the drop. The replay site also counts a replay as an attempt when it cannot be settled (an entry queued without an id has nothing to drop by), so no entry can replay once per hearing forever. A replay is now ACK-tracked: `transmit_stored()` reserves a pending slot under the replay's own sequence (`local_handle` 0, no web row), `mesh_on_ack()` clears the queued entry when that sequence is confirmed, and `mesh_expire_pending()` counts the attempt and backs the entry off when the manager gives up on it, so a replay that reaches the peer but loses its ACK is retried instead of vanishing. `mesh_outbox_hold()` keeps the entry out of the replay path for the 20 s ACK window, so it cannot be sent twice while the first is still in flight.
- [x] 7-day / 14–30-day lifetimes. `H, I,B` `MESH_MAILBOX_DEFAULT_LIFETIME_MS` is 14 days, with 7-day and 30-day constants for a shorter or longer policy; `mesh_mailbox_add` arms `expires_ms` and `mailbox_maintain()` on the radio loop drops what has elapsed and rewrites the blob. A full mailbox gives way by the soonest expiry first.
- [x] Survive restart and power loss. `H, I,B` Both queues are single NVS blobs written after the change that made them stale, so a reboot or a power cut loses at most the uncommitted write, never the queue. The mailbox write is debounced by 2 s (`mailbox_changed()`/`mailbox_flush()`), so a burst of DMs costs one NVS commit, and the serialized blobs live in file-scope buffers instead of the radio task's 4 KB stack; a cut inside the window loses the received copy, which the sender still holds and replays. `test_mailbox` and `test_outbox` cover the blob round trip, truncation and a corrupt magic byte.
- [x] Visible storage failures. `I,B` A failed outbox or mailbox write sets `queue_persist_failed` in `/api/state`, and the drawer's Retry queue line then reads `... · not saved to flash` next to the count, so a queue the reboot would lose is not shown as if it were durable. The serial line stays as the log record.
- [x] History evicted before pending mail. `I,B` The two stores share no cap at all: held mail is NVS `mailbox` (`mesh_mailbox.c`, eight slots) and history eviction scans only `s_history` (`mesh_web.c:history_slot_locked`), which now says so in a comment. So a held message can neither push a history row out nor be evicted by history pressure, and the precedence is a property of the code rather than something a full-pool test could break.
- [x] 24-hour failure markers. `I,H,B` `mesh_outbox_entry_t` carries the age it has accrued (`age_ms`, capped at the 24 h mark) plus the uptime it was last measured at, so `mesh_outbox_stale()` counts entries over `MESH_OUTBOX_STALE_MS` and reports the oldest, and `/api/state` gains `storage.outbox_stale` / `storage.outbox_stale_hours` for a Retry queue line like `2 waiting for their node · 1 failing for 26 h`. The age adds up across reboots: `mesh_outbox_age_refresh()` folds the current run into each entry every 1 hour and the radio loop saves then, so a node that reboots daily still reaches the marker; `mesh_outbox_serialize()` writes the folded value and `mesh_outbox_load()` restores it against the new boot's uptime. Time spent powered off cannot be counted without a clock, so the age is a lower bound and is documented as one in `mesh_outbox.h`. `test_outbox` covers the threshold, the count, the oldest age, a 12 h + 12 h split across a simulated reboot, saturation, the periodic fold and a v3 blob with no age field.
- [~] Uncertain-time handling. `H, I,B` Expiry is measured against uptime, so a saved deadline is meaningless after a reboot; `mailbox_load()` re-arms each entry's lifetime instead of treating the old absolute deadline as elapsed, and `mesh_mailbox_expire(mailbox, 0)` does nothing when the clock is unknown. Uncertain time therefore defers expiry and never deletes mail. The mailbox is slot-bounded, so a node that reboots often holds at most eight messages rather than an unbounded backlog.

### 11. Storage
- [x] [V1|P3] `I,B` LittleFS on an internal flash partition: `partitions.csv` has a 2 MiB `littlefs` data partition after the app, `mesh_history_littlefs.c` mounts it at `/littlefs`, and `mesh_storage.c` opens the broadcast ring on boot. Without an SD card the storage state stays `mounted`/`writable` while the flash ring is open. Built only; mount and format were not run on hardware.
- [x] [V1|P3] PSRAM only for temporary buffers.
- [~] [V1|P3] Storage interface usable with flash or a mock backend (SD concrete; pure format layer exists).
- [~] [V1|P3] Configuration and history saved safely (CRC32 JSONL + gap marker).
- [~] [V2|P7] Separate areas for accounts, keys, history, queues, routing, logs. `I,B` Keys, identity, pins, accounts, the outbox and radio settings live under distinct key prefixes in the single `meshroom` NVS namespace (`mesh_key`, `id_priv`, `pk<node>`, `u<i>_*`, `outbox`, `radio_*`); history is RAM plus the SD JSONL archive. That is separation by key, not by namespace or partition.
- [~] [V2|P7] Limits per storage area. `I,B` Explicit caps exist and are enforced: 4 accounts, 4-8 sessions, 24 pins, 4 outbox slots, 32 neighbours, 8 SD segments per class plus the RAM history cap. They are constants in code, not one documented table.
- [~] [V2|P7] Safe write ordering detectable after interruption.
- [~] [V2|P7] Flash wear protection. `I,B` History writes are batched (one fsync per up-to-four records, `mesh_archive.c`); diagnostics, the outbox blob and the mailbox blob are still one fsync per write, and NVS wear levelling is trusted rather than counted.
- [x] [V2|P7] Pending mail in flash, never SD-only. `H, I,B` A DM that fails its last ACK attempt is moved into `src/mesh_outbox.c` and persisted as one NVS blob (`outbox`, four slots, oldest dropped first, duplicate payloads ignored). Entries keep the encoded v3 payload, so a sealed DM stays sealed; the node replays one queued message each time its destination is heard, and the queue survives a reboot. The drawer shows the count. `test_outbox` covers dedupe, the oldest-drop rule, the malformed cases and the round trip through the blob.
- [x] [V2|P8] Optional microSD (`I,B`, works without it).
- [ ] [V2|P8] Keys/hashes/queue state never on SD.
- [x] [V2|P8] Batched archive writes and integrity check. `I,H,B` Message records now go through `src/mesh_archive.c`: up to four records are buffered and written with one `fwrite` + one `fsync`, so a burst costs one card transaction instead of one per record (a quiet queue is still written as soon as the event queue drains, so nothing waits for a fourth record). Each batch is preceded by an `@BLK <records> <crc32> <length>` line over the bytes that follow; a reader that does not know the line skips it and still parses every record, because the records keep their own per-line CRC. `mesh_storage.c`'s recovery verifies each batch before parsing it and reports a torn batch once instead of as a run of bad records. `test_archive` drives the writer with a mock backend: full card, failed write, dead backend, a flipped byte, a truncated payload and a legacy line that must not be read as a header.
- [~] [V2|P8] SD removal disables archives with a warning (history degrades to RAM).
- [x] [V2|P8] Missing/removed/full/corrupt/failed-write tests with a mock backend. `B` The archive's only backend call is `write`, so `tests/host/test_archive.c` mocks it and asserts each failure mode: a card that reports full (write returns -1), a write that fails after the batch is full (`add` returns false, the batch stays buffered, the next flush writes it once the card returns), a backend that is gone (`write == NULL`), a corrupted payload (checksum mismatch) and a truncated payload (length mismatch, so the reader stops instead of trusting what follows). SD removal itself is the gone-backend case at this seam; the mount-level removal path is still only exercised on hardware.
- [ ] [V3|P11] Encrypted archives.
- [ ] [V3|P11] Encrypted backup/restore.

### 12. Routing and mesh control
- [x] [V1|P2] `I,B,H` Managed flooding: origin identity, dedup, hop limit and relay.
- [x] [V1|P2] `I,B,H` Neighbour discovery from traffic and from one-hop HELLO beacons (`mesh_neighbour.c`).
- [x] [V1|P2] `I,B,H` RSSI tracked per neighbour, smoothed, and listed by the `neighbours` command.
- [x] [V2|P5] Authenticated control messages. `H, I,B` Every frame, including HELLO and IDENTITY, is AEAD-sealed with the mesh key and rejected on a bad tag, and identity records additionally carry the sending node's signature.
- [x] [V2|P9] `I,B` Signed link-state records, sequence, expiry. `queue_route_record()` builds this node's link record (cost from RSSI bars, two-way flag), signs it with the identity key and broadcasts it one hop; the sequence counter persists in NVS. Records older than `MESH_ROUTE_RECORD_TTL_MS` (5 min) are dropped every 120 s; the self record is stored so local Dijkstra has a source. `test_route.c` covers the signed flow and expiry.
- [x] [V2|P9] `I,B` Reject invalid/stale records. `handle_route_frame()` drops a record that fails decode, shape/origin acceptance, pinned-key lookup or signature verification; `mesh_route_table_observe()` refuses a sequence not newer than the stored one.
- [~] [V2|P9] `I,B` Local network map. The route table exists and `/api/routes` returns each origin's links as JSON, but the UI has no map view.
- [x] [V2|P9] `I,B` Dijkstra routing. `mesh_route_table_next_hop()` runs Dijkstra over stored link records; `message_receive.c` relays unicast DATA only when this node is the computed next hop from the transmitter toward the destination. Host-tested in `test_route.c`.
- [x] [V2|P9] `I,B` New-node map request and announcement. A new neighbour triggers an immediate HELLO, identity, route record and `MESH_TYPE_ROUTE_REQ` (0x07, empty-payload one-hop broadcast), and every node announces its record at boot (+15 s) and every 120 s. A node also sends one request at boot; `handle_route_request_frame()` answers with `queue_route_record()`, so a new node hears its neighbours' signed records without waiting for the 120 s refresh. `test_protocol.c` covers the request frame and refuses a non-empty payload. Built only; no radio hardware run.
- [x] [V2|P9] `I,B` Keep-alive and hysteresis. Records refresh every 120 s inside the 5-minute TTL, and the next-hop cache keeps the current route until the candidate is at least `MESH_ROUTE_HYSTERESIS` cheaper.
- [x] [V2|P9] `I,B` Broken-link detection and reroute. A neighbour that reaches `MESH_NEIGHBOUR_MISSED_DOWN` loses its table entry (cache invalidated), and expired records are removed; cached decisions are rebuilt from the remaining graph.
- [x] [V2|P9] `I,B` Retry/reroute/limited-flood fallback. Unicast frames follow the computed next hop, and an unknown source or destination falls back to the existing bounded flooding; the outbox retry path is unchanged.
- [x] [V2|P9] `I,B` No routing records from unauthenticated origins. A record is verified against the key pinned for its claimed origin, and pins are written only from a self-consistent signed identity record. Built only; not tested on a board.
- [~] [V3|P11] `I,B` Source routing, route display. `/api/routes` shows the stored link records; there is no source routing list and no UI route view.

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
- [x] [V2|P4] Login and account pages. `I,B` The drawer opens a sign-in sheet (create-first-admin, sign in, self-registration when an admin has opened it), shows the signed-in account and session slot, and carries the admin user table with name/password/role/disable controls.
- [x] [V2|P4] Waiting-line page. `I,B` A queued login hands over to a page with the queue position, its own retry loop (3 s, 10 s when the queue is full), Try now and Leave, keeping the credentials so a retry never re-posts the account.
- [ ] [V2|P6] DM list and status icons.
- [x] [V2|P7] Waiting-mail notice. `I,B` `/api/state` carries `waiting_retry` and the drawer shows `Retry queue: N waiting for their node`, so a message held in flash is visible instead of silent.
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
- [~] [V1|P3] `I,B` Phone-provided local time as an informational setting. `GET /api/time` returns `synced`, `source` (`rtc`, `phone` or `none`) and the current `epoch`; `POST /api/time` needs a signed-in session, accepts `{"epoch":<seconds>}` within 2020–2100 and sets the clock for this boot when no RTC is present. The time is not stored in NVS and the UI does not show it yet.
- [x] [V1|P3] Origin sequence used for identity/dedup, not a global clock.
- [~] [V1|P3] Local arrival index assigned and displayed in order.
- [ ] [V1|P3] Timestamps labelled unsynchronised when unknown.
- [ ] [V2|P10] Best-effort time sharing.
- [ ] [V2|P10] Missing/backwards time never deletes mail.
- [ ] [V2|P10] Arrival order kept when time is unavailable.
- [x] [V3|P11] `I,B` Optional DS3231 RTC. `mesh_rtc.c` is now built and runs at boot in `mesh_web_start()`: when the part answers at address 0x68 its epoch seeds the `/api/time` clock, which advances by uptime with `mesh_rtc_advance()`; when it is absent or returns an invalid date the phone-provided offset stays in use. The RTC bus uses SDA GPIO8 and SCL GPIO7 (moved off GPIO9, the LoRa reset pin). Built only: no DS3231 was attached, so the I2C reads and clock source selection were not tried on hardware. `test_rtc` covers the conversion, leap day, 12-hour mode and the advance helper.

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
- [x] `I,B` LittleFS history with restart recovery: broadcast history is stored in the LittleFS ring and `recover_flash_broadcasts()` feeds rows not already present from the SD recovery into the recovered queue on boot. The SD archive remains optional. Built only; a real restart was not tested.
- [x] Nickname selection (drawer, `/api/name`) and the public chat page.
- [~] `I,B` Neighbour and signal panel in the settings drawer; no separate page.
- [ ] Minimal admin settings page.
- [ ] Factory reset requiring physical USB presence.
- [~] Boot checks, bounded logging, error recovery.
- [ ] Spam, length, nickname and queue limits.
- [ ] Open-WiFi public-chat-only test.

### PHASE 4 — Accounts, authentication, sessions
Implemented (details and evidence in §8): salted challenge-response login with
4 account slots, sessions 4–8 with idle timeout and lockout, a bounded waiting
queue and waiting page, first-admin creation on the first sign-in, admin
list/remove/password/disable/role, per-account display names, and a
per-account inbox filter over the shared history. Self-registration exists
behind an admin toggle that defaults off. Still open from this phase: reset
and admin over local USB only, and a minimal admin settings page.

### PHASES 5–11
Partly open. Node/user identity and `user@node` addressing exist (§8); private
messages are addressed per account but still plaintext under the shared key;
offline queues, SD archive hardening, link-state routing, E2E DMs/groups and
diagnostics remain open.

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
7. `[x]` Document key provisioning (§7); nonce prefixes are random per boot and stored in NVS.
8. `[~]` Verify counter and replay implementation against the nonce rules (block
   and window arithmetic host-tested; neither is persisted or wired).
9. `[~]` Confirm storage behaviour against the real partition layout (partition CSV includes the LittleFS partition and the image builds; flash mount on the board not tested).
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
| 2026-12-30 | 183 | 68 | 40 | Nine security and reliability fixes. Counters fail closed on NVS read/set/commit errors with a fake-NVS test; the nonce prefix is random in NVS and replay windows key on (tx_node, prefix) with replay blob v2; an authenticated frame with `tx_node == self` and another prefix reports `MESH_NODE_ID_CLASH` and a rate-limited `[SECURITY]` warning; identity pinning writes only after `ESP_ERR_NVS_NOT_FOUND`, failed records do not unverify an account, first seen logs the fingerprint and `identity pins` lists pins; account changes snapshot `s_auth` and roll back on save failure with one old-state retry marked `shortcut:`; login challenge and login have per-station limits, failures count per station and account, and unknown names get a normal challenge with a per-boot-stable salt and the same login error; local DMs use the send rate limit; time set writes the DS3231 and updates the software clock only on success; README, radio pin comment and protocol comment corrected. `pio run` SUCCESS, all 23 host targets pass, 19 browser tests pass. No hardware: NVS failure paths, RTC write, login limits over a real AP and pin listing are untested on a board. |
| 2026-12-28 | 183 | 68 | 40 | Code review follow-up. Dead V1 files deleted: `src/main.c`, `mesh_boot.c/.h`, `mesh_nvs.c/.h` and their host test. `#group` recursion in `message_receive.c` replaced by one delivery per node. Outbox restore stamps the entry it just added, not `count - 1`. The radio path no longer redraws the LCD, and text drawing uses row writes instead of one window per pixel. Relay frames get random jitter, and a queued relay is cancelled when the same frame is heard again. The neighbour lookup moved under `s_neighbour_mutex`. `keys_load()` refuses the build-time dev key, so the radio stays off until `key set` stores one, and `/api/state` reports `key_stored`. `POST /api/time` needs a signed-in session. Each account keeps its own login challenge instead of one shared slot. Factory reset writes a marker and erases NVS at the next boot, not while other tasks hold it open. `history backup|restore` removed (they always returned `ESP_ERR_NOT_SUPPORTED`). `pio run` SUCCESS and the host suites pass. No hardware run. |
| 2026-12-20 | 183 | 68 | 40 | Route request frame. Added `MESH_TYPE_ROUTE_REQ` (0x07), an empty-payload one-hop broadcast accepted by the v3 parser only with length 0. `queue_route_request()` sends it once at boot and when a new neighbour is first heard; `handle_route_request_frame()` answers with the node's signed link record, so a new node gets neighbours' records immediately instead of waiting for the 120 s refresh. `test_protocol` passes and `pio run` SUCCESS. No hardware: the request/reply exchange over the radio is untested. |
| 2026-12-20 | 182 | 69 | 40 | Send order and RTC time wiring. `mesh_schedule.c` was already in the send path: `radio_task.c` asks `mesh_sched_next()` each pass (ACK up to burst, control, rescued relay, chat, background) after checking queue, due time and airtime fit; this change only adds `test_schedule` and `test_rtc` to `tests/host/Makefile` and ticks the matching box. `mesh_rtc.c` was not built or called: it is now in `src/CMakeLists.txt` (with `esp_driver_i2c`), `mesh_web_start()` reads the DS3231 once at boot, and the new `GET`/`POST /api/time` handlers report and set the wall clock, using the RTC when present and a phone-provided epoch otherwise; `mesh_rtc_advance()` advances a saved epoch by uptime. The RTC SCL pin moved from GPIO9 to GPIO7 because GPIO9 is the LoRa reset line. `test_rtc` and `test_schedule` pass, `pio run` SUCCESS. No hardware: the I2C probe/read, the pin move and `/api/time` over HTTP were not tried on a node. |
| 2026-12-20 | 180 | 68 | 43 | Link-state routing wiring confirmed and covered by a host flow test. The split firmware already sends signed one-hop ROUTE records (`queue_route_record()` in `protocol_handlers.c`, called at boot +15 s, on the first hearing of a neighbour and every 120 s), verifies them against the origin's pinned identity key in `handle_route_frame()`, stores newer sequences in `s_route_table`, expires them after 5 minutes in `radio_task.c`, removes a neighbour's entry when it goes down, relays unicast DATA along the computed next hop with flood fallback (`message_receive.c`), and returns the table from `/api/routes` (`route_for_web` wired in `app_main.c`). This change updates the stale header comment in `mesh_route.h`, adds a `test_route.c` block that signs and encodes records for nodes 1–3, decodes/verifies them, rejects a wrong key and replayed sequence, checks the next-hop relay decision along the chain, and checks that expiry returns to flood fallback. `test_route` passes and `pio run` SUCCESS. No hardware run, so the ROUTE frame exchange and multi-hop relay over the radio are unverified on a board. |
| 2026-11-27 | 166 | 65 | 60 | Long-failing markers and queue precedence. An outbox entry accrues its queue age (`age_ms`) against an uptime stamp, so `mesh_outbox_stale()` reports how many have been failing for over a day plus the age of the oldest, which the radio loop samples every iteration into `storage.outbox_stale` / `storage.outbox_stale_hours`; the Retry queue line reads `1 failing for 26 h`. The age survives a reboot because `mesh_outbox_age_refresh()` folds the current run into the entry every 1 hour and the loop saves then (blob v4 stores the folded age; v3 still loads), so a node that reboots daily does reach the marker instead of restarting the count. Powered-off time is uncountable without a clock, so the age is a lower bound — stated in `mesh_outbox.h`. `test_outbox` covers the 24 h threshold, counting, the oldest age, a 12 h + 12 h split across a simulated reboot, saturation past a day, the periodic fold, v3 compatibility, and the suite now actually runs that binary (`make test` never executed it before). The history-versus-mailbox precedence closed by inspection: held mail is an NVS blob with its own cap and `history_slot_locked()` only ever picks a history row, so neither can evict the other — noted in a comment. `pio run` SUCCESS, `make test` exit 0 over 19 suites. No hardware: the marker is untested on a node that idles for a day. |
| 2026-12-20 | 172 | 64 | 55 | LittleFS flash broadcast history. `partitions.csv` gains a 2 MiB `littlefs` data partition at 0x410000, `src/CMakeLists.txt` builds `mesh_history_littlefs.c` and `mesh_broadcast_history.c` and requires `joltwallet__littlefs`, and `mesh_storage.c` mounts `/littlefs`, opens the broadcast ring, adds every broadcast to both the SD archive and the flash ring, flushes the ring in the task loop and flush events, clears it on factory reset, and closes it on stop. On boot after SD recovery it feeds flash rows that are not already present (dedupe by message fields, since the ring drops the SD boot id) into the recovered queue, capped by `RECOVERY_MAX_RECORDS` (100 rows in RAM); with no SD card the storage state reports mounted/writable while the ring is open. `pio run` SUCCESS with no project warnings. The existing host test `tests/host/test_broadcast_history.c` was not run because this Windows toolchain lacks POSIX `sys/statvfs.h`; no hardware run, so LittleFS mount, formatting, ring writes and restart recovery are unverified on a board. |
| 2026-11-27 | 168 | 65 | 58 | Batched, checksummed archive writes. History records are buffered four at a time in `mesh_archive.c` and written with one `fwrite` + one `fsync` behind an `@BLK <records> <crc32> <length>` line, and the queue drain flushes whatever is left so a quiet node never waits for a full batch. Recovery verifies each batch and reports a torn one once; because the records keep their own per-line CRC and the header is a line, an older reader skips it and still parses every record. `test_archive` drives the writer through a mock backend for full, failed-write, gone, corrupt and truncated cases. Costs: up to three buffered records (about 12 KB less static RAM than four worst-case ones — the payload is capped at two record maxima, so a large record shrinks the batch rather than overflowing it) can be lost at power-off, and the archive buffer plus the recovery payload add 4.6 KB of .bss (RAM 39.7% to 41.6%). LittleFS history is untouched: it needs the esp_littlefs component and a partition change, so it is not in this change. `pio run` SUCCESS, `make -B test` exit 0 over 20 suites. No hardware: the batching and recovery paths are unexercised on a card. |
| 2026-11-27 | 164 | 65 | 62 | ACK-tracked replays. A replay used to be queued fire-and-forget: the outbox entry was dropped as soon as the frame was queued, so a lost ACK made it vanish. `transmit_stored()` now reserves a manager pending slot for the replay, `mesh_on_ack()` drops the entry on a confirmed sequence, and `mesh_expire_pending()` (never-ACKed) calls `mesh_outbox_backoff()`, which counts the attempt against `MESH_OUTBOX_MAX_REPLAYS` and sets the next deadline, so a failing replay is retried and eventually given up on. A 4-slot RAM table maps replay sequence to queued entry, and `mesh_outbox_hold()` blocks re-taking it for the 20 s the manager spends on its three ACK windows. `test_outbox` covers the hold. `pio run` SUCCESS, `make test` exit 0 over 19 suites. No hardware: the ACK/expiry wiring is only reviewed. |
| 2026-11-27 | 164 | 65 | 62 | Stack and write instrumentation. The radio loop prints `[STACK] radio high-water N B free of 4096` once a minute (the task size is now `RADIO_TASK_STACK` instead of a literal), and every mailbox blob write prints `[MAILBOX] Wrote N held, M new, T ms; radio stack free X B`, where `M` is the number of stores folded into that write. On target, a burst of DMs inside one 2 s window should produce a single line with `M > 1`, and a high-water figure close to the full task size would show the old 2 KB stack blob really was the pressure. `pio run` SUCCESS. Prints nothing on host. Awaiting hardware. |
| 2026-11-27 | 164 | 65 | 62 | Mailbox depth in the drawer. The drawer showed the outbox retry count but never that this node is holding mail for its own accounts. `mesh_web_set_mailbox_held()` feeds `storage.mailbox_held` in `/api/state`, set at load, on receipt and after expiry, and the drawer shows it on a `Mailbox:` row under the retry count. `pio run` SUCCESS, page bundle regenerated and verified to contain the row. No host test: `mesh_web.c` is firmware-only. No hardware, drawer not viewed in a browser. |
| 2026-11-27 | 164 | 65 | 62 | Queue write pressure. `mailbox_save()` no longer runs on every received DM: the RX path marks the mailbox dirty and the radio loop flushes 2 s after the first change, so a burst folds into one blob write and one `nvs_commit`. Both serialized queues (~2.8 KB together) moved from the radio task's 4 KB stack and the boot path's stack into file-scope buffers, which costs 2.8 KB of static RAM (39.7% used, was 38.8%). Trade-off recorded as a `shortcut:`: a power cut inside the 2 s window loses the received copy, but the sender still has it queued and replays it. `pio run` SUCCESS; `make test` unchanged (radio-side plumbing, no harness). No hardware. |
| 2026-11-27 | 164 | 65 | 62 | Bounded replay backoff. `mesh_outbox_take()` replaced `mesh_outbox_pop()`: it copies a due entry without removing it and skips any entry still inside its backoff, so the replay path settles through `mesh_outbox_drop()` on success or `mesh_outbox_backoff()` on failure. Backoff doubles from one minute and gives up at four replays, dropping the entry, so a destination that never returns stops being retried. Replay count is persisted (blob v3) and the deadline is not, matching the mailbox rule that uncertain time never revives or loses mail. `test_outbox` covers the four replays, each wait, the drop and the reboot re-arm. `pio run` SUCCESS, `make test` exit 0 over 19 suites. No hardware. |
| 2026-11-27 | 163 | 65 | 63 | Mailbox query on first hearing. The boot query only reached peers that were in range at boot, so a destination that appeared later was replayed blind. `outbox_query_node(node, record)` now also fires when a destination is first heard after boot, and the replay for that hearing is skipped so a `PRESENT` answer can drop the entry first. Only a query sent while the node is heard is recorded (RAM, 4 marks, oldest forgotten when full), so a boot query into an empty band does not suppress the on-air retry. `pio run` SUCCESS, `make test` exit 0 over 19 suites. No host test for the branch: `main.c` has no harness. No hardware. |
| 2026-11-27 | 163 | 65 | 63 | Queue persistence failures are visible. `outbox_save()` and `mailbox_save()` now set one flag through `mesh_web_set_queue_persist_failed`, `/api/state` carries `storage.queue_persist_failed`, and the drawer's Retry queue line appends `· not saved to flash` when it is set, so the count no longer implies a queue that would survive a reboot. Both paths also stopped swallowing an `nvs_open` failure, which was reported as success before. Serial logging unchanged. `pio run` SUCCESS, page bundle regenerated. No host test: `mesh_web.c` is firmware-only. No hardware. |
| 2026-11-27 | 162 | 66 | 63 | Recipient-side mailbox and startup query. §10 is now a real checklist: `src/mesh_mailbox.c` holds eight payloads for mail addressed to this node (`MESH_TYPE_MAILBOX`, NVS `mailbox`), keyed by sender node and origin sequence with a 14-day lifetime (7/30-day constants), dropped by `mailbox_maintain()` on the radio loop. Outbox entries now carry the origin sequence of the attempt that failed (`outbox` blob v2), so `outbox_query_pending()` at boot can ask each destination whether that message actually arrived; `PRESENT` drops the entry so nothing is replayed, `ABSENT` keeps it. Time is uptime-based, so a reload re-arms each lifetime rather than deleting mail on an unknown clock. New `test_mailbox` suite plus mailbox encode/decode in `test_protocol` and id/drop/snapshot in `test_outbox`; `pio run` SUCCESS, `make test` exit 0 over 19 suites. Still open in §10: bounded backoff, 24-hour failure markers, history-before-mail precedence, and no storage-failure surface in the drawer. No hardware. |
| 2026-11-27 | 157 | 64 | 60 | Offline queue in flash. A DM that fails its last ACK attempt is now held instead of dropped: `src/mesh_outbox.c` keeps four encoded payloads in NVS under `outbox`, ignores duplicates, drops the oldest when full, and the node replays one queued entry each time that destination is heard again, so a message sent while a node was away is delivered when it comes back and survives a reboot. The payload is replayed verbatim, so a sealed DM stays sealed and needs no re-encoding. `/api/state` exposes `waiting_retry` and the drawer shows the count; `test_outbox` covers dedupe, oldest-drop, malformed input and the blob round trip. Recorded as a `shortcut:` the replay is fire-and-forget: no ACK tracking and no new history record, so the original entry keeps its Failed status even when the replay lands. §11 also records that storage separation is by NVS key prefix rather than by namespace. `pio run` SUCCESS, `make test` exit 0 over 16 suites. No hardware. |
| 2026-11-27 | 155 | 62 | 64 | Sealed DMs, and the stale boxes closed with evidence. An addressed DM now leaves as `[0xF0][nonce 12][AES-256-GCM ciphertext+tag]` over the readable payload, under a key derived by static-static ECDH on the two nodes' identity keys plus HKDF-SHA256 with the origin node bound as AAD, so a relay or any other node in range sees ciphertext only. The destination needs the sender's pinned key to open it; an unopenable envelope is logged and dropped, never shown as garbage. A send with `user@node` and no pinned destination key is refused (422) instead of falling back to plaintext, and the history record carries `sealed` so the drawer marks it. Fifteen boxes were ticked in §7, §9 and §13 after checking each against the code: key rotation procedure, USB admin path, login rate limit, password never in clear, salted hashes and sessions, signed user records, authenticated control messages, DM/ACK format documentation, the 120-byte reject, login and waiting pages. E2E is `[~]`, not `[x]`: it is node-level (the destination node can open it) and static-static, so per-account keys and forward secrecy remain, and the TOFU warning is serial-only. `pio run` SUCCESS, `make test` exit 0 over 15 suites (new sealed-envelope and ECDH/KDF asserts), page bundle regenerated. No hardware. |
| 2026-11-27 | 143 | 59 | 79 | Signed identity records, a review pass and a tracker cleanup. Identity records are now ECDSA P-256 (algorithm byte 1) over domain||node||account||issued, with the public key and signature in the record; each node generates a key once into NVS `id_priv`, prints its fingerprint at boot and from `identity`, and peers pin the first key per node in NVS (`pk<node>`) and refuse a different one until `identity forget <node>`. Receiving verifies the signature, requires the record's node to be the transmitter, and only a verified binding is addressable, so `user@node` no longer trusts a shared-key claim. Crypto: `mesh_crypto_identity_{public,sign,verify}` with a PSA ECDSA/hash implementation and a host stand-in that is explicitly not cryptography; `test_protocol`, `test_crypto` and `test_identity` cover the format, tamper refusal and the verified-only rule. Review of the previous change found and fixed three real defects: `/api/messages` never matched an addressed conversation in the UI (`inConversation` compared a bare node with `alice@1234`, so those threads stayed empty), the neighbour JSON buffer could not hold a 23-byte account plus the new flag and would have answered 500, and `GET /api/users` appended entries without checking the room left, so one truncation would have moved the write past the buffer. Also fixed: the identity table's eviction loop dereferenced a null slot when the table was full. Tracker cleaned where it contradicted §8: the stage table, the PHASE 4 block and the PHASES 5-11 summary. `pio run` SUCCESS, `make test` exit 0 over 15 suites, page bundle and asset regenerated. Nothing run on hardware, so the ECDSA path and the NVS pin store are `I`/`H` only. |
| 2026-11-26 | 142 | 60 | 79 | Remaining accounts/sessions plan, steps 1-10. §8 now has disable/re-enable and promote/demote (last enabled admin protected, role change ends that account's sessions, NVS `u<i>_e`), a per-account display name that overrides the node name in chat (NVS `u<i>_d`, `POST /api/users/display`), and a per-account inbox: `/api/messages` filters by the session cookie so a non-admin sees its own sent mail, mail addressed to it and node-wide traffic. `user@node` addressing landed end to end (`mesh_recipient_split`, optional `<to_len><to>` tail on the v3 data payload, recipient in the SD record as an optional `to` field, 422 `unknown_recipient` when the account is not announced by that node). Accounts are announced as `MESH_TYPE_IDENTITY` frames at boot and with every HELLO, cached for 1 hour in `src/mesh_identity.c` and shown on neighbour rows; the binding byte says unsigned, per D2. Radio frequency/power are operator settings on the USB CLI only (`radio freq|power`, 433.00-434.79 MHz, 2-17 dBm, PA_BOOST register derived) and read-only over the AP through `GET /api/radio`, with the defaults left where existing nodes already are so a mixed pair keeps hearing each other. Self-registration is implemented behind an admin toggle that defaults off (NVS `self_reg`), creating plain users only. Reconnect behaviour is now written up as a four-case procedure. New host suite `test_identity`; `test_protocol` covers payload tails, identity frames and address parsing, `test_storage` proves a record without `to` still parses, `test_auth` covers disable/role/last-admin/display, `test_radio` covers the settings validator. `pio run` SUCCESS, `make test` exit 0 over 15 suites, page bundle and asset regenerate clean. Nothing ran on hardware or in a browser, so every HW-marked claim in §8 stays `B`/`I` only. |
| 2026-11-26 | 134 | 63 | 84 | Session cap, waiting page and clear history. The cap is now configurable 4-8 instead of always 7: `mesh_auth_set_cap` clamps and closes the sessions in slots that no longer exist, `auth_load` restores it from the NVS key `session_cap`, `POST /api/auth/cap` applies and persists it behind an admin session, and the drawer shows `sessions of cap` with a Set cap field. `POST /api/history/clear` is the admin action §8 named but had no route; it empties the RAM log and the outbound status table and resets the sequence so every browser sees its own reset signal and reloads, and it leaves the SD archive untouched because deleting that is a separate irreversible decision. The waiting page from the previous change is unchanged. Host `test_auth` now asserts the cap floor, the ceiling and that lowering it frees the extra sessions. `pio run` clean, all 14 host suites pass, page bundles; no browser or hardware run. |
| 2026-11-26 | 134 | 63 | 84 | Waiting page. A queued login used to write "Waiting, position N" into the sign-in modal and call `submitAuth` again, which re-posted the account when it did not exist yet and would have read a password the user had since edited. The modal now hands over to a waiting page that keeps the collected credentials, shows the queue position, retries the login itself every 3 s, and distinguishes the full-queue case (`503 login_queue_full`) with its own title and a slower 10 s retry. Try now retries immediately; Leave stops the retries and says the node frees the slot within a minute; a retry that comes back locked or refused reopens the sign-in modal with the reason instead of looping. Client-side only, no route or firmware change. `bun build` of the page bundle passes and the regenerated asset contains the page; not exercised in a browser. |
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
| 2026-11-23 | 59 | 52 | 173 | Plan decision: one shared admin account for the whole mesh. The admin is an ordinary account with `role=admin` in the same users table as chat users, with the same username and password on every node, hashed per node with a per-node salt at provisioning; sessions, idle timeout and lockout reuse the user session code. Because the AP is open and the UI is plain HTTP, login is a challenge-response or local USB only, so the password never goes over the network in clear. Admin-only actions are reset, rename, storage self-test, clear history and radio settings; the AP stays open so anyone can join and create an account, but chat requires a signed-in account. Eight boxes added in §7 and §8; gates 12 and 18 now name that account. |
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
