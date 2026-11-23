#ifndef MESH_WEB_H
#define MESH_WEB_H
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "mesh_protocol.h"
#include <stdint.h>
#define MESH_PROJECT_NAME "Project Meshroom"
typedef enum { MESH_BOOT_UNCONFIGURED, MESH_BOOT_CONFIGURED, MESH_BOOT_STORAGE_ERROR } mesh_boot_state_t;
esp_err_t mesh_web_start(mesh_boot_state_t *state, char node_id[5], char display_name[25]);
uint32_t mesh_web_boot_id(void);
size_t mesh_web_max_message_bytes(void);
void mesh_web_copy_name(char name[MESH_MAX_NAME_BYTES + 1]);
void mesh_web_radio_state(const char *state, uint8_t version);
void mesh_web_set_key_fingerprint(const char *fingerprint);
esp_err_t mesh_web_factory_reset_physical(void);
typedef enum {MESH_WEB_SEND_NONE,MESH_WEB_SEND_PENDING_FULL,MESH_WEB_SEND_QUEUE_FULL,MESH_WEB_SEND_INTERNAL} mesh_web_send_error_t;
typedef bool (*mesh_web_sender_t)(const char *destination, const uint8_t *text, size_t length, uint32_t handle, uint32_t *message_id, mesh_web_send_error_t *error);
void mesh_web_set_sender(mesh_web_sender_t sender);
uint32_t mesh_web_reserve_outbound(const char *destination, const char *text, const char *name);
bool mesh_web_bind_outbound(uint32_t handle, uint32_t message_id, bool broadcast);
void mesh_web_cancel_outbound(uint32_t handle);
void mesh_web_finalize_outbound(uint32_t handle);
void mesh_web_incoming(const char *source, const char *destination, const char *name, const char *text);
void mesh_web_tx_result(uint32_t local_handle, bool success, bool awaiting_ack);
void mesh_web_delivered(uint32_t local_handle);
#endif
