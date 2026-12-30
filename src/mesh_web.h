#ifndef MESH_WEB_H
#define MESH_WEB_H
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "mesh_protocol.h"
#include "mesh_radio.h"
#include "mesh_auth.h"
#include "mesh_route.h"
#include <stdint.h>
#define MESH_PROJECT_NAME "Project Meshroom"
typedef enum { MESH_BOOT_UNCONFIGURED, MESH_BOOT_CONFIGURED, MESH_BOOT_STORAGE_ERROR } mesh_boot_state_t;
esp_err_t mesh_web_start(mesh_boot_state_t *state, char node_id[5], char display_name[25]);
uint32_t mesh_web_boot_id(void);
size_t mesh_web_max_message_bytes(void);
void mesh_web_copy_name(char name[MESH_MAX_NAME_BYTES + 1]);
void mesh_web_radio_state(const char *state, uint8_t version);
void mesh_web_set_key_fingerprint(const char *fingerprint);
/* Get the salt for an account by name (for DM key derivation). Returns NULL if not found. */
const uint8_t *mesh_web_account_salt(const char *name);
/* The settings the radio actually applied, so the UI reports them read-only. */
void mesh_web_radio_config(const mesh_radio_settings_t *settings);
/* Live neighbours, supplied by the radio task: it owns the table. */
#define MESH_WEB_NEIGHBOURS_MAX 32
typedef struct{uint16_t node;int16_t rssi_dbm;uint8_t bars;bool two_way;char user[MESH_V3_MAX_TO_BYTES+1];bool identity_verified;}mesh_web_neighbour_t;
typedef size_t (*mesh_web_neighbours_t)(mesh_web_neighbour_t *out,size_t capacity);
void mesh_web_set_neighbours_source(mesh_web_neighbours_t source);
/* The radio task owns the airtime budget: the web layer only asks whether a
 * message would fit, so the 429 and the transmit gate agree. */
typedef uint32_t (*mesh_web_airtime_t)(uint32_t airtime_ms);
void mesh_web_set_airtime_source(mesh_web_airtime_t source);
esp_err_t mesh_web_factory_reset_physical(void);
typedef enum {MESH_WEB_SEND_NONE,MESH_WEB_SEND_PENDING_FULL,MESH_WEB_SEND_QUEUE_FULL,MESH_WEB_SEND_INTERNAL,MESH_WEB_SEND_UNKNOWN_RECIPIENT} mesh_web_send_error_t;
/* `name` is the signed-in account's display name (or username); `account` is
 * the username carried in the payload; `to` names the destination account. */
typedef bool (*mesh_web_sender_t)(const char *destination, const char *to, const char *name, const char *account, const uint8_t *text, size_t length, uint32_t handle, uint32_t *message_id, mesh_web_send_error_t *error);
void mesh_web_set_sender(mesh_web_sender_t sender);
uint32_t mesh_web_reserve_outbound(const char *destination, const char *to, const char *text, const char *name, const char *owner);
bool mesh_web_bind_outbound(uint32_t handle, uint32_t message_id, bool broadcast);
void mesh_web_cancel_outbound(uint32_t handle);
void mesh_web_finalize_outbound(uint32_t handle);
/* Known accounts for the recipient picker: local accounts plus verified peers. */
#define MESH_WEB_ACCOUNTS_KNOWN_MAX 32
typedef struct { uint16_t node; char user[MESH_V3_MAX_TO_BYTES + 1]; char display[MESH_AUTH_DISPLAY]; } mesh_web_account_t;
typedef size_t (*mesh_web_accounts_t)(mesh_web_account_t *out, size_t capacity);
void mesh_web_set_accounts_source(mesh_web_accounts_t source);
void mesh_web_incoming(const char *source, const char *destination, const char *to, const char *from, const char *name, const char *text, uint32_t message_id);
/* Live link-state records, supplied by the radio task. */
/* The accounts table is read by the receiver for group delivery. */
extern mesh_auth_t s_auth;
/* A peer confirmed it read one of our messages (READ mailbox frame). */
void mesh_web_read(uint32_t message_id, const char *reader);
/* Live link-state records, supplied by the radio task. */
typedef size_t (*mesh_web_routes_t)(mesh_route_entry_t *out, size_t capacity);
void mesh_web_set_route_source(mesh_web_routes_t source);
/* Read state of one held message: returns MESH_WEB_RECEIPT_*. */
typedef enum { MESH_WEB_RECEIPT_ABSENT = 0, MESH_WEB_RECEIPT_UNREAD, MESH_WEB_RECEIPT_READ, MESH_WEB_RECEIPT_FORBIDDEN } mesh_web_receipt_t;
typedef int (*mesh_web_receipt_fn_t)(uint16_t sender_node, uint32_t message_id,
                                     const char *viewer, bool admin, bool mark);
void mesh_web_set_receipt_source(mesh_web_receipt_fn_t source);
/* Enabled accounts on this node, announced as identity records and used by the
 * per-account inbox. Returns how many were copied. */
#define MESH_WEB_ACCOUNTS_MAX 8
unsigned mesh_web_enabled_accounts(char names[][MESH_V3_MAX_TO_BYTES + 1], unsigned max);
/* Messages the node is holding until their destination is heard again. */
void mesh_web_set_waiting_retry(unsigned count);
/* True when the last outbox or mailbox write failed, so the quota shown is not
 * backed by flash. */
void mesh_web_set_queue_persist_failed(bool failed);
/* Mail this node is holding for its own accounts. */
void mesh_web_set_mailbox_held(unsigned count);
/* Entries failing for over a day: how many, and how long the oldest has waited. */
void mesh_web_set_outbox_stale(unsigned count, unsigned oldest_hours);
void mesh_web_tx_result(uint32_t local_handle, bool success, bool awaiting_ack);
void mesh_web_delivered(uint32_t local_handle);
#endif
