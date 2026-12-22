#include "persistence/mailbox_store.h"

#include <stdio.h>
#include <string.h>

#include "app_state.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mesh_web.h"
#include "messaging/message_send.h"
#include "nvs.h"

/* The serialized mailbox is 1.9 KB; keeping it off the 4 KB radio task stack
 * matters more than reusing the space. Only that task saves, and the load runs
 * in app_main before it starts, so one buffer is enough. */
static uint8_t s_mailbox_blob[MESH_MAILBOX_BLOB_MAX];
/* Mail this node received and keeps for its accounts, so a sender's startup
 * query can find out whether a "Failed" message actually landed. radio_task
 * owns it; the web task marks a message read through mailbox_receipt(), and
 * both take s_mailbox_mutex. */
static mesh_mailbox_t s_mailbox;
static SemaphoreHandle_t s_mailbox_mutex;

static bool s_mailbox_dirty;
static uint32_t s_mailbox_dirty_ms;
/* Stores since the last write, so the debounce can be seen folding a burst into
 * one NVS commit. */
static unsigned s_mailbox_pending;

/* A READ frame gets no ACK, so a receipt sent while its sender was quiet may
 * never land. Keep the latest few until that node is heard again, then resend
 * once; marking again remains the manual retry. */
#define MESH_PENDING_RECEIPT_SLOTS 4
#define PENDING_RECEIPT_TTL_MS (5 * 60 * 1000U) /* 5 minutes */
static struct { bool used; uint16_t node; uint32_t message_id; uint32_t added_ms; }
    s_pending_receipts[MESH_PENDING_RECEIPT_SLOTS];
static unsigned s_pending_receipt_next;
static portMUX_TYPE s_receipt_mux = portMUX_INITIALIZER_UNLOCKED;

/* A DM lands on almost every RX frame, so the blob write is debounced to one
 * per MESH_MAILBOX_FLUSH_MS rather than one per message.
 * shortcut: a power cut inside that window loses the received copy, upgrade to a
 * write-through diary if mail must survive an immediate cut. The sender still
 * holds the message queued and replays it, so the loss is recoverable. */
#define MESH_MAILBOX_FLUSH_MS 2000u

void mailbox_store_init(void)
{
    if (!s_mailbox_mutex) s_mailbox_mutex = xSemaphoreCreateMutex();
    mesh_mailbox_init(&s_mailbox);
}

void mailbox_save(void)
{
    uint64_t started_us = esp_timer_get_time();
    uint8_t *blob = s_mailbox_blob;
    /* Fold the write under the lock: a read mark that lands while NVS is busy
     * sets the flag again and gets its own write. */
    xSemaphoreTake(s_mailbox_mutex, portMAX_DELAY);
    size_t length = mesh_mailbox_serialize(&s_mailbox, blob, sizeof s_mailbox_blob);
    unsigned added = s_mailbox_pending;
    s_mailbox_dirty = false;
    s_mailbox_pending = 0;
    unsigned held = mesh_mailbox_count(&s_mailbox);
    xSemaphoreGive(s_mailbox_mutex);
    nvs_handle_t h = 0;
    bool ok = length && nvs_open("meshroom", NVS_READWRITE, &h) == ESP_OK;
    if (ok) {
        ok = nvs_set_blob(h, "mailbox", blob, length) == ESP_OK && nvs_commit(h) == ESP_OK;
        nvs_close(h);
    }
    mesh_web_set_queue_persist_failed(!ok);
    if (ok) {
        /* On target: a burst must show one write covering several new messages,
         * and the radio stack free figure is measured right after the blob work. */
        printf("[MAILBOX] Wrote %u held, %u new, %u ms; radio stack high-water %u B\n",
               held, added,
               (unsigned)((esp_timer_get_time() - started_us) / 1000),
               (unsigned)uxTaskGetStackHighWaterMark(NULL));
    } else {
        xSemaphoreTake(s_mailbox_mutex, portMAX_DELAY);
        s_mailbox_dirty = true;
        xSemaphoreGive(s_mailbox_mutex);
        printf("[MAILBOX] Could not persist the mailbox\n");
    }
}

static void mailbox_changed(void)
{
    unsigned held;
    xSemaphoreTake(s_mailbox_mutex, portMAX_DELAY);
    if (!s_mailbox_dirty) s_mailbox_dirty_ms = (uint32_t)(esp_timer_get_time() / 1000);
    s_mailbox_dirty = true;
    ++s_mailbox_pending;
    held = mesh_mailbox_count(&s_mailbox);
    xSemaphoreGive(s_mailbox_mutex);
    mesh_web_set_mailbox_held(held);
}

void mailbox_flush(void)
{
    xSemaphoreTake(s_mailbox_mutex, portMAX_DELAY);
    bool dirty = s_mailbox_dirty;
    uint32_t since_ms = s_mailbox_dirty_ms;
    xSemaphoreGive(s_mailbox_mutex);
    if (!dirty) return;
    if ((uint32_t)(esp_timer_get_time() / 1000) - since_ms < MESH_MAILBOX_FLUSH_MS) return;
    mailbox_save();
}

/* Expiry is measured against uptime, so a saved deadline means nothing after a
 * reboot. Reloading therefore re-arms each lifetime instead of treating the old
 * absolute value as expired: uncertain time never deletes mail. The mailbox is
 * slot-bounded, so a node that reboots often holds at most eight messages, not
 * an unbounded backlog. */
void mailbox_load(void)
{
    uint8_t *blob = s_mailbox_blob;
    size_t length = sizeof s_mailbox_blob;
    nvs_handle_t h = 0;
    mesh_mailbox_init(&s_mailbox);
    if (nvs_open("meshroom", NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_blob(h, "mailbox", blob, &length) == ESP_OK &&
        mesh_mailbox_load(&s_mailbox, blob, length)) {
        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
        for (unsigned i = 0; i < MESH_MAILBOX_SLOTS; ++i) {
            mesh_mailbox_entry_t *e = &s_mailbox.entries[i];
            if (e->used) e->expires_ms = now_ms + MESH_MAILBOX_DEFAULT_LIFETIME_MS;
        }
    }
    nvs_close(h);
    mesh_web_set_mailbox_held(mesh_mailbox_count(&s_mailbox));
    if (mesh_mailbox_count(&s_mailbox))
        printf("[MAILBOX] %u message(s) held for this node\n",
               mesh_mailbox_count(&s_mailbox));
}

static void pending_receipt_expire(uint32_t now_ms)
{
    taskENTER_CRITICAL(&s_receipt_mux);
    for (unsigned i = 0; i < MESH_PENDING_RECEIPT_SLOTS; ++i) {
        if (!s_pending_receipts[i].used) continue;
        if ((int32_t)(now_ms - s_pending_receipts[i].added_ms) >= 0)
            memset(&s_pending_receipts[i], 0, sizeof s_pending_receipts[i]);
    }
    taskEXIT_CRITICAL(&s_receipt_mux);
}

void mailbox_maintain(void)
{
    xSemaphoreTake(s_mailbox_mutex, portMAX_DELAY);
    unsigned before = mesh_mailbox_count(&s_mailbox);
    if (!before) { xSemaphoreGive(s_mailbox_mutex); return; }
    mesh_mailbox_expire(&s_mailbox, (uint32_t)(esp_timer_get_time() / 1000));
    unsigned after = mesh_mailbox_count(&s_mailbox);
    xSemaphoreGive(s_mailbox_mutex);
    if (after == before) return;
    printf("[MAILBOX] Dropped %u expired message(s)\n", before - after);
    mesh_web_set_mailbox_held(after);
    mailbox_save();
    /* Also expire old pending receipts so the slot table doesn't grow forever. */
    pending_receipt_expire((uint32_t)(esp_timer_get_time() / 1000));
}

bool mailbox_store_add(uint16_t origin, const char *account, uint32_t message_id,
                       const uint8_t *payload, size_t length)
{
    xSemaphoreTake(s_mailbox_mutex, portMAX_DELAY);
    bool added = mesh_mailbox_add(&s_mailbox, origin, account, message_id, payload, length,
                                  (uint32_t)(esp_timer_get_time() / 1000), 0);
    xSemaphoreGive(s_mailbox_mutex);
    if (added) mailbox_changed();
    return added;
}

bool mailbox_has(uint16_t sender_node, uint32_t message_id)
{
    xSemaphoreTake(s_mailbox_mutex, portMAX_DELAY);
    bool present = mesh_mailbox_has(&s_mailbox, sender_node, message_id);
    xSemaphoreGive(s_mailbox_mutex);
    return present;
}

static void remember_pending_receipt(uint16_t node, uint32_t message_id)
{
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    taskENTER_CRITICAL(&s_receipt_mux);
    unsigned free_slot = MESH_PENDING_RECEIPT_SLOTS;
    for (unsigned i = 0; i < MESH_PENDING_RECEIPT_SLOTS; ++i) {
        if (!s_pending_receipts[i].used) {
            if (free_slot == MESH_PENDING_RECEIPT_SLOTS) free_slot = i;
            continue;
        }
        if (s_pending_receipts[i].node == node &&
            s_pending_receipts[i].message_id == message_id) {
            /* Update the timestamp if this receipt was recently added. */
            if (now_ms - s_pending_receipts[i].added_ms < PENDING_RECEIPT_TTL_MS)
                s_pending_receipts[i].added_ms = now_ms;
            taskEXIT_CRITICAL(&s_receipt_mux);
            return; /* already waiting for this sender */
        }
    }
    unsigned slot = free_slot < MESH_PENDING_RECEIPT_SLOTS
                        ? free_slot
                        : s_pending_receipt_next++ % MESH_PENDING_RECEIPT_SLOTS;
    s_pending_receipts[slot].used = true;
    s_pending_receipts[slot].node = node;
    s_pending_receipts[slot].message_id = message_id;
    s_pending_receipts[slot].added_ms = now_ms;
    taskEXIT_CRITICAL(&s_receipt_mux);
}

void mailbox_resend_pending_receipt(uint16_t node)
{
    uint32_t ids[MESH_PENDING_RECEIPT_SLOTS];
    unsigned count = 0;
    taskENTER_CRITICAL(&s_receipt_mux);
    for (unsigned i = 0; i < MESH_PENDING_RECEIPT_SLOTS; ++i)
        if (s_pending_receipts[i].used && s_pending_receipts[i].node == node) {
            ids[count++] = s_pending_receipts[i].message_id;
            s_pending_receipts[i].used = false;
        }
    taskEXIT_CRITICAL(&s_receipt_mux);
    for (unsigned i = 0; i < count; ++i) {
        if (send_mailbox_frame(node, MESH_MAILBOX_OP_READ, s_self_node, ids[i]))
            printf("[MAILBOX] Resent read receipt for message %u to node %u\n",
                   (unsigned)ids[i], (unsigned)node);
        else
            remember_pending_receipt(node, ids[i]); /* queue full: keep it */
    }
}

/* Read state for the web task; `mark` is the recipient's explicit read. Mail
 * addressed to an account is only that account's (or an admin's) to see or
 * mark; node-wide mail has no account and is visible on the node. */
int mailbox_receipt(uint16_t sender_node, uint32_t message_id,
                    const char *viewer, bool admin, bool mark)
{
    int state = MESH_WEB_RECEIPT_ABSENT;
    bool changed = false;
    uint16_t sender_id = 0;
    xSemaphoreTake(s_mailbox_mutex, portMAX_DELAY);
    for (unsigned i = 0; i < MESH_MAILBOX_SLOTS; ++i) {
        mesh_mailbox_entry_t *e = &s_mailbox.entries[i];
        if (!e->used || e->message_id != message_id) continue;
        if (sender_node && e->sender_node != sender_node) continue;
        if (e->recipient[0] && !admin && strcmp(e->recipient, viewer) != 0) {
            state = MESH_WEB_RECEIPT_FORBIDDEN;
            break;
        }
        if (mark && !e->read) { e->read = 1; changed = true; }
        sender_id = e->sender_node;
        state = e->read ? MESH_WEB_RECEIPT_READ : MESH_WEB_RECEIPT_UNREAD;
        break;
    }
    xSemaphoreGive(s_mailbox_mutex);
    if (changed) mailbox_changed();
    /* Each successful mark tells the sender; the pending list retries it once
     * that node is heard, because the receipt itself gets no ACK. */
    if (mark && state == MESH_WEB_RECEIPT_READ && sender_id && sender_id != s_self_node) {
        bool queued = send_mailbox_frame(sender_id, MESH_MAILBOX_OP_READ, s_self_node,
                                         message_id);
        /* Held even when the frame could not go out now: the next frame from
         * that node retries it. */
        remember_pending_receipt(sender_id, message_id);
        if (!queued)
            printf("[MAILBOX] Read receipt for message %u held for node %u\n",
                   (unsigned)message_id, (unsigned)sender_id);
    }
    return state;
}
