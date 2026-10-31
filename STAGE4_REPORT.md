# Project Meshroom Stage 4 audit report

## Flash/PSRAM configuration update (2026-10-30)

The flash-size and app-partition statements in the original report below describe the pre-fix build. The owner confirmed N16R8 (16 MB QUAD flash, 8 MB OCTAL PSRAM); configuration is now 16 MB/QIO/80 MHz with a 4 MiB factory app, fixed NVS at `0x9000`/`0x6000`, and octal PSRAM enabled with missing-PSRAM fallback. See [MEMORY_CONFIGURATION_REPORT.md](MEMORY_CONFIGURATION_REPORT.md) for generated configuration evidence and hardware verification status.

> Update 2026-10-30: this report records the Stage 4 state before microSD persistence. Current storage and NVS audit status is in [STORAGE_IMPLEMENTATION_REPORT.md](STORAGE_IMPLEMENTATION_REPORT.md).

Audit date: 2026-10-30. Workspace: `C:\Users\ODLLY\Documents\PlatformIO\Projects\MeshRoom`.

Evidence labels below follow the task definition: **Implemented**, **Build verified**, **Host tested**, **UI tested**, **Hardware tested**, and **Not verified**. `Build verified` means the ESP-IDF firmware built; it does not establish runtime behavior.

## A. Executive summary

The existing project already had the protocol v2 payload, identity wizard/NVS handling, bounded history and status reconciliation, HTTP JSON APIs, an embedded gzip page, and radio-task ownership. The audit found that the configured page was still a single conversation with a recipient field, received history did not retain the DATA destination needed to separate broadcasts, a pre-existing wizard string broke JavaScript parsing, and the earlier size documentation was stale. Captive portal support was absent.

Changes add desktop/mobile conversation navigation, distinguish broadcast/private history, preserve per-conversation drafts, correct the wizard JavaScript, refresh status without overlapping polls, and cap page-session message memory. A bounded DNS A-query responder and common HTTP connectivity-check redirects were added for setup/error AP state. Shared boot-state reads in HTTP handlers are now protected by the storage mutex. Outbound handles skip reserved values and live collisions at wrap. DNS parser tests were added to the existing host test target.

The firmware and embedded assets build successfully. The audit confirmed the ESP-IDF HTTP server defaulted to eight URI handlers while this app registered ten; registration stopped before `/api/setup` and `/api/name`, matching the reported 404. `web_start` now derives the URI limit from the route array and logs/stops on registration failure. The user also reported a question mark between Display Name and Node ID; the UI source contained literal question-mark separators, now changed to vertical bars. Broadcast filtering falls back to the stored destination if an API response omits the newer boolean field. The latest UI uses a near-full-width desktop layout and places the live character/UTF-8 counter inside the composer. Chrome also verified that a new message does not replace earlier records or yank the user’s scroll position when they are reading older messages. The supplied device log reports a physical flash chip size of 16 MB, while the firmware image header says 8 MB, the PlatformIO board says 8 MB, and generated SDK config says 2 MB; settings remain unchanged in this UI task. The C host test executables could not run because native compiler/Make are absent. Headless Chrome browser interactions against a local mock API passed for desktop/mobile navigation, setup, conversation separation, draft/error handling, settings, XSS literal rendering and polling recovery. These do not exercise the firmware HTTP server. NVS fault-injection tests remain unimplemented.

## B. Final requirements matrix

| Requirement | Final status / evidence | Evidence in source and verification | Remaining limit |
|---|---|---|---|
| First-boot setup wizard and Display Name step | Implemented; UI tested | Headless Chrome exercised wizard steps, invalid ID feedback and setup submission against mock API | NVS commit/reboot not part of mock |
| Numeric Node ID validation and persistence | Implemented; Build verified | `mesh_node_id_numeric_valid`, NVS setup handler | NVS persistence/reboot not hardware tested |
| Display Name validation and persistence | Implemented; Build verified | `name_valid`, `name_handler`; 24 UTF-8 byte limit | Storage fault injection not run |
| Boot-state classification | Implemented; Build verified | `mesh_web_start`: unconfigured/configured/storage error | No host test of NVS read failures/partial commits |
| NVS error recovery | Partially implemented; Not verified | Radio gated in storage error; no silent erase; documented full-flash erase and reflash recovery | Destructive recovery procedure not exercised |
| Open setup AP and configured AP name | Implemented; Build verified | Wi-Fi setup in `mesh_web_start` | AP association and reboot naming not Hardware tested |
| Captive DNS/connectivity checks | Implemented; Build verified | `mesh_dns_response`, `dns_task`, AP DHCP DNS offer, HTTP check redirects | Parser test source exists but was not executed; device pop-up behavior not verified |
| API validation and error responses | Implemented; Build verified | `/api/state`, `/api/messages`, `/api/send`, `/api/setup`, `/api/name`; URI capacity now matches registered route count | HTTP requests not exercised against a running node |
| Protocol v2 serialization, parsing, v1 rejection | Implemented; Build verified | `src/mesh_protocol.c`, protocol tests | Host executable not run; over-air behavior not tested |
| Broadcast/private messaging | Implemented; Build verified | Existing manager/radio path; history retains destination and broadcast flag | Radio delivery not Hardware tested |
| Desktop conversation navigation | Implemented; UI tested | Headless Chrome at 1280×900: sidebar, conversation creation/switch, separate history, settings | Mock API used; not connected to firmware |
| Mobile conversation navigation | Implemented; UI tested | Headless Chrome at 390×844: Chats list, selected conversation, draft restoration and composer bounds | Touch behavior on a physical phone not tested |
| Separate broadcast/private histories | Implemented; UI tested | RX passes destination to history; Chrome mock test confirmed broadcast/private view separation | Mock API used; packet reception not hardware tested |
| RAM message history/capacity/active protection | Implemented; Build verified | `history_slot_locked`, 100 records; active outgoing records excluded from eviction | Capacity edge cases not host executed |
| Status transitions and reconciliation | Implemented; Build verified | `mesh_web_tx_result`, `mesh_web_delivered`, `reconcile_statuses_locked` | FreeRTOS concurrency not tested |
| Stateless polling/reconnect/boot resync | Implemented; UI tested | Chrome mock API simulated malformed JSON, offline/reconnect and boot ID change/full resync | Multiple independent clients and firmware connection not exercised; extreme wrap across a long offline interval is not tested |
| HTTP shared-state locking | Implemented; Build verified | Storage mutex for boot state, identity, history; socket writes after unlock | Concurrent requests not stress tested |
| XSS-safe display and UTF-8 byte count | Implemented; UI tested | Chrome verified a malicious `<img onerror>` message renders literally and checked the snowman byte counter; UI uses `textContent` | Script-tag payload not separately exercised |
| Host tests | Not verified | Existing protocol/manager tests plus `test_dns.c`; strict source syntax checks pass | Native compiler and Make unavailable, so executables did not run |
| Asset integrity and response encoding | Build verified | `web_assets.c` compiled; source gzip and generated array byte-match; handler sets HTML type and gzip encoding | Served response not fetched from hardware |
| Flash configuration | Defective; Build verified | Supplied boot log detects 16 MB, image header/board say 8 MB, SDK says 2 MB; partition is a single 1 MB app | Configuration not changed in this UI task; confirm second board before aligning settings |
| Heap and stack measurements | Not verified | Build reports static RAM; task stack/socket config recorded below | Free heap under load and task high-water need hardware |

## C. Changed files

- `src/mesh_dns.c`, `src/mesh_dns.h`: bounded DNS query parser and responder support.
- `src/mesh_web.c`, `src/mesh_web.h`: captive DNS task/check redirects, inbound destination history, API broadcast/handle fields, locked boot-state reads, safe local handle allocation, and HTTP URI-handler capacity derived from route count (fixes `/api/setup` registration failure).
- `src/main.c`: passes the already-parsed packet destination to the web history store; radio remains the only SX1278 owner.
- `src/CMakeLists.txt`: registers DNS source and lwIP component.
- `src/web/index.html`: desktop/mobile conversation UI, wider desktop layout, composer counter placement, separate history views, drafts/settings/status, separator correction, destination-based Broadcast fallback and wizard JavaScript correction.
- `src/web/app_gz`, `src/web_assets.c`: regenerated deterministic embedded asset.
- `tests/host/test_dns.c`, `tests/host/Makefile`: DNS parser cases in the existing test target.
- `tests/host/test_protocol.c`: ID and UTF-8 edge cases.
- `STAGE4.md`: corrected behavior, recovery, limits and build instructions.
- `STAGE4_REPORT.md`: this audit report.

There is no `.git` metadata in this workspace, so Git status and a repository diff were unavailable. No files were removed. `src/web/index.html.gz` exists but is not used by the firmware build; the C array generated from `app_gz` is used.

## D. Conversation UI

Desktop layout has a sidebar with local identity, Broadcast, private conversations and Settings. Mobile layout starts on the conversation list and switches to the full-width conversation view with a return action. Histories are keyed separately; received packet destination distinguishes broadcast from direct messages. Drafts survive switching and clear only after `/api/send` accepts the message. The UI renders text as text, preserves line breaks, counts UTF-8 bytes using API `max_message_bytes`, and displays unicast “Sent, awaiting confirmation” without treating TX completion as delivery.

UI tested: headless Chrome ran the actual embedded HTML against a local mock HTTP API at 1280×900 and 390×844. Checks passed for desktop sidebar, mobile conversation list/chat/return, per-chat drafts, broadcast/private separation, literal rendering of an `<img onerror>` sample, queue-full draft retention, UTF-8 byte counting, accepted-send clearing, rapid duplicate-send suppression, Display Name settings, invalid Node ID validation, setup submission, malformed JSON recovery, network loss/recovery, and `boot_id` full resynchronization. A Chrome layout check at 1600×1000 confirmed a 1,568×960 conversation shell and the byte counter inside the composer. A scrolling-history test loaded 20 messages, scrolled to the top, added another message through the mock API, and confirmed all 21 remained with scroll position preserved. Mobile width 390 was also rechecked. The embedded JavaScript passed Node syntax checking. These checks use a mock API, not the firmware HTTP server; radio, NVS, and real-client behavior remain unverified.

## E. Captive portal

`mesh_dns_response` accepts one uncompressed DNS question, bounds input/output to 512 bytes, rejects truncated headers/questions, compression pointers, invalid labels, non-query/opcode packets and invalid question counts. A/IN receives the AP address; unsupported query types receive a valid empty response. Setup/error AP DHCP offers DNS, and a priority-4, 3,072-byte-stack task handles UDP/53 with a one-second receive timeout. `/generate_204`, `/hotspot-detect.html`, `/connecttest.txt`, and `/ncsi.txt` redirect to the local HTTP UI. Direct access at `http://192.168.4.1` remains available. DNS runs only in setup/error state; configured messaging AP does not hijack DNS.

`tests/host/test_dns.c` covers valid A, unsupported type, short header, invalid counts/labels/pointer and bounded output, but **Host tested** is not claimed because it could not be executed. **Hardware tested** is not claimed; Android/Apple/Windows portal-window behavior and DHCP DNS delivery are not verified. HTTPS redirection is not implemented.

## F. Identity and storage reliability

Setup writes Node ID and Display Name, commits, then writes and commits `setup_complete`; active globals change only on success, and restart is scheduled after the response. Name updates commit before updating runtime state. The storage mutex serializes setup/name writes and protects state snapshots. Valid configured identity is required before radio startup. NVS errors and invalid completed identities do not trigger erase or identity generation.

Recovery from an NVS error still requires deliberate full-flash erase (for example `esptool erase-flash`) and reflashing. For a normally configured node, Settings now provides `/api/factory-reset`, which erases NVS and mounted-card app history/logs before restarting in setup mode; see `STAGE4.md` and `SD_SELFTEST_REPORT.md`. A standard upload does not erase NVS.

The host-testable validation available today includes protocol-level Node ID and UTF-8 tests. Boot classification and NVS fault injection (init/read/first commit/second commit/name commit/partial write) do not have a host seam and remain **Not verified**. Device storage persistence, setup-vs-name request races and recovery were not exercised.

## G. Messaging and capacity

The web layer reserves history and a status slot before calling the existing sender. The sender uses the existing manager mutex, pending table and TX queue. The radio task still owns all SX1278 operations. Manager pending capacity is eight; web history is 100 records; outbound status table is 16 entries; application event queue is 16 entries. Full tracking capacity rejects before accepted submission. Active sending/awaiting records are not evicted; completed records may be evicted oldest-first. Broadcast status is finalized on TX completion; unicast remains awaiting ACK indefinitely until matching ACK. There is no ACK timeout or automatic retry.

Status state is reconciled from the authoritative table after non-blocking notifications, so notification loss does not lose status transitions. Incoming queue loss after duplicate acceptance can lose an inbound message; counters are returned in `/api/state`. The history RAM array is 30,400 bytes and outbound status array 256 bytes in the built ELF. Host tests for queue exhaustion, active eviction, late events and reconciliation were not executed; actual FreeRTOS concurrency and radio events are **Not verified**.

## H. Tests and builds

### Passed

- `& 'C:\Users\ODLLY\.platformio\penv\Scripts\python.exe' src/web/build_asset.py` — exit 0.
- Asset integrity script using Python `gzip.decompress` and generated C-array extraction — passed: HTML 16,180 bytes, gzip 5,264 bytes, generated array 5,264 bytes; SHA-256 of source `78c4dcbf5a1b4ca1ac829b1182b256deb5d8b647ba8d7fa0c42c864780a96bf6`.
- Extract `<script>` from `src/web/index.html` and pipe to `C:\Program Files\nodejs\node.exe --check -` — exit 0. This verifies syntax only, not UI behavior.
- `xtensa-esp32s3-elf-gcc -std=c11 -Wall -Wextra -Werror -fsyntax-only -Isrc tests/host/test_protocol.c tests/host/test_manager.c tests/host/test_dns.c` — exit 0. This is source syntax validation, not execution of host tests.
- `& 'C:\Users\ODLLY\.platformio\penv\Scripts\platformio.exe' run` — exit 0; ESP32-S3 firmware and `firmware.bin` generated. Flash memory mismatch warning remains.

### Failed or unavailable

- `make -C tests/host test` — exit 1 because PowerShell reports `make` is not recognized. No native C compiler is installed either. The host test suite did not execute; there is no baseline test pass/failure result.
- Two initial temporary UI-smoke assertions were incorrect (one expected the wrong UTF-8 byte count; another expected the app to initially show the mobile list when it opens Broadcast). The assertions were corrected and the relevant checks passed; no product defect was indicated by those harness failures.
- Git status/diff — unavailable because this workspace is not a Git repository.
- Browser test — headless Chrome tests against a local mock API passed as listed in section D. Browser-to-firmware integration and physical touch behavior were not tested.

### Build result

Final PlatformIO size output after the scroll-preservation fix: RAM 71,756 / 327,680 bytes (21.9%); flash 903,245 / 1,048,576 bytes (86.1%). The build warns: board definition expects 8 MB, generated SDK config selects 2 MB. No partition, flash or pin configuration was modified.

## I. Flash, assets, and resources

- Board definition from PlatformIO: ESP32-S3-DevKitM-1, 8 MB flash. The supplied boot log for this board reports detected flash of 16,384 KB and warns that the image header says 8 MB. This is direct evidence for that logged board, not confirmation of the other node.
- Generated `sdkconfig.h`: `CONFIG_ESPTOOLPY_FLASHSIZE="2MB"`, `CONFIG_PARTITION_TABLE_SINGLE_APP=1`, `CONFIG_PARTITION_TABLE_FILENAME="partitions_singleapp.csv"`.
- ESP-IDF partition file: NVS 0x6000, PHY init 0x1000, factory app 1 MB. It is supplied by the installed ESP-IDF package.
- HTML source 16,879 bytes; gzip `app_gz` 5,451 bytes; generated C array exactly 5,451 bytes. Decompression equals source byte-for-byte; SHA-256 is `e88e49f6133a29dc9f44ff8ec9a9736a487dd0bd74202f36a6953979128bf98a`. `web_assets.c` is listed in component CMake; final ELF contains `web_app_gz` with size 0x154b (5,451 bytes). HTTP serves `text/html; charset=utf-8` and `Content-Encoding: gzip`.
- Web server: seven sockets, LRU purge, 9,216-byte handler stack. AP maximum four stations. Store task stack 4,096 bytes; DNS task 3,072 bytes; radio and CLI task stacks 4,096 bytes each.
- Built ELF static arrays: history 30,400 bytes, outbound statuses 256 bytes. Message TX queues each have four entries and copy `tx_item_t` by value (approximately 2.1 KiB total, per source comment).
- Free heap and stack high-water values under load: **Not verified**. Obtain them on a board with `esp_get_free_heap_size()` / `heap_caps_get_free_size(MALLOC_CAP_8BIT)` and `uxTaskGetStackHighWaterMark()` for radio, web server, store and DNS tasks after setup and sustained traffic. The configured HTTP server does not currently expose those runtime figures.

## J. Remaining limitations

- Host C test executables did not run; install/provide a native compiler and Make, then run `make -C tests/host test`.
- Browser tests covered 1280×900 and 390×844, one XSS `<img>` payload, malformed JSON, offline/reconnect and boot-ID resync against a mock API. Script-tag payload, multiple independent browser clients, and browser-to-firmware integration remain unverified.
- No physical board testing: NVS commit/reboot/recovery, AP/DHCP/DNS, captive windows, radio TX/RX, ACK behavior, task stack high-water and runtime heap remain unverified.
- NVS fault injection and pure host boot-state classification tests are absent.
- Incoming event queue exhaustion can lose already-accepted messages; duplicate cache may suppress their retransmissions.
- Unicast awaiting ACK can remain pending indefinitely and occupy one of eight manager entries; no retries/timeouts were added.
- Board definition is 8 MB, SDK generated configuration 2 MB, application partition 1 MB; one supplied boot log identifies 16 MB physical flash and an 8 MB image header. Verify the second board and align settings before relying on flash above the current image-header limit.
- Captive DNS supports bounded uncompressed single-question UDP queries; OS portal UI behavior varies and is not guaranteed. HTTPS interception is unsupported.
- Git diff could not be inspected because no `.git` directory exists.

## K. Two-board hardware test checklist

All items are **Not verified**; no physical board test was performed.

- [ ] Initial setup wizard on both nodes; confirm unique valid IDs and names.
- [ ] Reboot both nodes and verify IDs/names persist.
- [ ] Reconnect clients to each configured AP and open `http://192.168.4.1`.
- [ ] Verify setup AP and configured AP names; verify four-station limit.
- [ ] Verify DHCP supplies AP DNS and test direct URL plus Android captive check; record actual Android behavior.
- [ ] Verify desktop sidebar, private conversation creation/switching and separate Broadcast history.
- [ ] Verify narrow mobile list/chat navigation, return action and draft preservation.
- [ ] Send broadcast both directions; verify no individual Delivered claim.
- [ ] Send private messages both directions; verify sender Display Name and Node ID.
- [ ] Verify matching ACK changes status to Delivered; test unreachable destination remains awaiting confirmation.
- [ ] Exercise pending table, TX queue, status table and history capacity rejection without evicting active messages.
- [ ] Connect phone and PC simultaneously; poll and send from multiple clients.
- [ ] Reboot one node during polling; verify browser reconnect and `boot_id` resynchronization.
- [ ] Run XSS strings and multiline/UTF-8 boundary messages; confirm literal display and firmware limits.
- [ ] Sustain traffic; record free heap and task stack high-water values; inspect stability and event-drop counters.
