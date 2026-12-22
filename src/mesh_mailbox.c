#include "mesh_mailbox.h"

#include <string.h>

#define MAILBOX_MAGIC 0x4Du   /* 'M' */
#define MAILBOX_VERSION 2u
#define MAILBOX_VERSION_READ 1u

void mesh_mailbox_init(mesh_mailbox_t *mailbox)
{
    if (mailbox) memset(mailbox, 0, sizeof *mailbox);
}

static int find_slot(const mesh_mailbox_t *mailbox, uint16_t sender_node,
                     uint32_t message_id)
{
    if (!mailbox) return -1;
    for (unsigned i = 0; i < MESH_MAILBOX_SLOTS; ++i) {
        const mesh_mailbox_entry_t *e = &mailbox->entries[i];
        if (e->used && e->sender_node == sender_node &&
            e->message_id == message_id) return (int)i;
    }
    return -1;
}

static int free_slot(mesh_mailbox_t *mailbox)
{
    if (!mailbox) return -1;
    for (unsigned i = 0; i < MESH_MAILBOX_SLOTS; ++i)
        if (!mailbox->entries[i].used) return (int)i;
    return -1;
}

static void drop_oldest(mesh_mailbox_t *mailbox)
{
    if (!mailbox) return;
    int slot = -1;
    for (unsigned i = 0; i < MESH_MAILBOX_SLOTS; ++i) {
        if (!mailbox->entries[i].used) continue;
        if (slot < 0) { slot = (int)i; continue; }
        uint32_t a = mailbox->entries[i].expires_ms;
        uint32_t b = mailbox->entries[slot].expires_ms;
        /* A deadline-less entry (unknown clock) is kept over a dated one, and
         * otherwise the entry that would expire first makes way. */
        if (!a && b) continue;
        if (a && !b) { slot = (int)i; continue; }
        if (a && b && (int32_t)(a - b) < 0) slot = (int)i;
    }
    if (slot < 0) return;
    memset(&mailbox->entries[slot], 0, sizeof mailbox->entries[slot]);
}

bool mesh_mailbox_add(mesh_mailbox_t *mailbox, uint16_t sender_node,
                      const char *recipient, uint32_t message_id,
                      const uint8_t *payload, size_t length,
                      uint32_t now_ms, uint32_t lifetime_ms)
{
    if (!mailbox || !payload || !length || length > MESH_V3_MAX_PAYLOAD ||
        sender_node < 1 || sender_node > 9999) return false;
    if (find_slot(mailbox, sender_node, message_id) >= 0) return true; /* duplicate */

    int slot = free_slot(mailbox);
    if (slot < 0) { drop_oldest(mailbox); slot = free_slot(mailbox); }
    if (slot < 0) slot = 0;

    if (lifetime_ms == 0) lifetime_ms = MESH_MAILBOX_DEFAULT_LIFETIME_MS;
    uint32_t expires = 0;
    if (now_ms != 0 || lifetime_ms == 0) {
        /* With a known clock, arm the timer. With an unknown clock we still
         * record a relative deadline only if the caller gave a real now; here
         * now_ms == 0 means "do not expire yet". */
        if (now_ms != 0) expires = now_ms + lifetime_ms;
    }

    mesh_mailbox_entry_t *e = &mailbox->entries[slot];
    memset(e, 0, sizeof *e);
    e->used = true;
    e->sender_node = sender_node;
    e->message_id = message_id;
    if (recipient) {
        size_t rl = strlen(recipient);
        if (rl > MESH_V3_MAX_TO_BYTES) rl = MESH_V3_MAX_TO_BYTES;
        memcpy(e->recipient, recipient, rl);
        e->recipient[rl] = 0;
    }
    e->arrived_ms = now_ms;
    e->expires_ms = expires;
    e->length = (uint8_t)length;
    memcpy(e->payload, payload, length);
    return true;
}

bool mesh_mailbox_has(const mesh_mailbox_t *mailbox, uint16_t sender_node,
                      uint32_t message_id)
{
    return find_slot(mailbox, sender_node, message_id) >= 0;
}

bool mesh_mailbox_query(const mesh_mailbox_t *mailbox, uint16_t sender_node,
                        uint32_t message_id, uint8_t *payload, size_t capacity,
                        size_t *length, char *recipient, size_t recipient_capacity)
{
    int slot = find_slot(mailbox, sender_node, message_id);
    if (slot < 0) return false;
    const mesh_mailbox_entry_t *e = &mailbox->entries[slot];
    if (payload && length) {
        if (e->length > capacity) return false;
        memcpy(payload, e->payload, e->length);
        *length = e->length;
    }
    if (recipient && recipient_capacity) {
        size_t rl = strlen(e->recipient);
        if (rl >= recipient_capacity) rl = recipient_capacity - 1;
        memcpy(recipient, e->recipient, rl);
        recipient[rl] = 0;
    }
    return true;
}

void mesh_mailbox_expire(mesh_mailbox_t *mailbox, uint32_t now_ms)
{
    if (!mailbox || now_ms == 0) return;
    for (unsigned i = 0; i < MESH_MAILBOX_SLOTS; ++i) {
        mesh_mailbox_entry_t *e = &mailbox->entries[i];
        if (!e->used) continue;
        if (e->expires_ms == 0) continue;
        if ((int32_t)(now_ms - e->expires_ms) >= 0)
            memset(e, 0, sizeof *e);
    }
}

unsigned mesh_mailbox_count(const mesh_mailbox_t *mailbox)
{
    unsigned count = 0;
    if (!mailbox) return 0;
    for (unsigned i = 0; i < MESH_MAILBOX_SLOTS; ++i)
        count += mailbox->entries[i].used ? 1u : 0u;
    return count;
}

size_t mesh_mailbox_serialize(const mesh_mailbox_t *mailbox, uint8_t *out,
                              size_t capacity)
{
    if (!mailbox || !out || capacity < 3) return 0;
    size_t used = 0;
    out[used++] = MAILBOX_MAGIC;
    out[used++] = MAILBOX_VERSION;
    out[used++] = (uint8_t)mesh_mailbox_count(mailbox);
    for (unsigned i = 0; i < MESH_MAILBOX_SLOTS; ++i) {
        const mesh_mailbox_entry_t *e = &mailbox->entries[i];
        if (!e->used) continue;
        size_t rlen = strlen(e->recipient);
        if (used + 2 + 4 + 4 + 4 + 1 + 1 + rlen + 2 + e->length > capacity) return 0;
        out[used++] = (uint8_t)(e->sender_node & 0xFF);
        out[used++] = (uint8_t)(e->sender_node >> 8);
        /* message_id */
        out[used++] = (uint8_t)(e->message_id & 0xFF);
        out[used++] = (uint8_t)((e->message_id >> 8) & 0xFF);
        out[used++] = (uint8_t)((e->message_id >> 16) & 0xFF);
        out[used++] = (uint8_t)((e->message_id >> 24) & 0xFF);
        /* arrived_ms */
        out[used++] = (uint8_t)(e->arrived_ms & 0xFF);
        out[used++] = (uint8_t)((e->arrived_ms >> 8) & 0xFF);
        out[used++] = (uint8_t)((e->arrived_ms >> 16) & 0xFF);
        out[used++] = (uint8_t)((e->arrived_ms >> 24) & 0xFF);
        /* expires_ms */
        out[used++] = (uint8_t)(e->expires_ms & 0xFF);
        out[used++] = (uint8_t)((e->expires_ms >> 8) & 0xFF);
        out[used++] = (uint8_t)((e->expires_ms >> 16) & 0xFF);
        out[used++] = (uint8_t)((e->expires_ms >> 24) & 0xFF);
        out[used++] = e->read ? 1u : 0u;
        out[used++] = (uint8_t)rlen;
        memcpy(out + used, e->recipient, rlen);
        used += rlen;
        out[used++] = (uint8_t)(e->length & 0xFF);
        out[used++] = (uint8_t)((e->length >> 8) & 0xFF);
        memcpy(out + used, e->payload, e->length);
        used += e->length;
    }
    return used;
}

bool mesh_mailbox_load(mesh_mailbox_t *mailbox, const uint8_t *data, size_t length)
{
    if (!mailbox || !data || length < 3) return false;
    if (data[0] != MAILBOX_MAGIC) return false;
    bool has_read = data[1] == MAILBOX_VERSION;
    if (!has_read && data[1] != MAILBOX_VERSION_READ) return false;
    mesh_mailbox_init(mailbox);
    unsigned expected = data[2];
    size_t p = 3;
    for (unsigned i = 0; i < expected; ++i) {
        if (p + 2 + 4 + 4 + 4 + 1 > length) { mesh_mailbox_init(mailbox); return false; }
        uint16_t sender = (uint16_t)(data[p] | ((uint16_t)data[p + 1] << 8));
        p += 2;
        uint32_t msgid = (uint32_t)(data[p] | ((uint32_t)data[p+1] << 8) |
                                    ((uint32_t)data[p+2] << 16) | ((uint32_t)data[p+3] << 24));
        p += 4;
        uint32_t arrived = (uint32_t)(data[p] | ((uint32_t)data[p+1] << 8) |
                                     ((uint32_t)data[p+2] << 16) | ((uint32_t)data[p+3] << 24));
        p += 4;
        uint32_t expires = (uint32_t)(data[p] | ((uint32_t)data[p+1] << 8) |
                                     ((uint32_t)data[p+2] << 16) | ((uint32_t)data[p+3] << 24));
        p += 4;
        if (p >= length) { mesh_mailbox_init(mailbox); return false; }
        bool read = false;
        if (has_read) read = data[p++] != 0;
        if (p >= length) { mesh_mailbox_init(mailbox); return false; }
        uint8_t rlen = data[p++];
        if (rlen > MESH_V3_MAX_TO_BYTES || p + rlen + 2 > length) { mesh_mailbox_init(mailbox); return false; }
        char recipient[MESH_V3_MAX_TO_BYTES + 1];
        memset(recipient, 0, sizeof recipient);
        memcpy(recipient, data + p, rlen);
        recipient[rlen] = 0;
        p += rlen;
        if (p + 2 > length) { mesh_mailbox_init(mailbox); return false; }
        size_t plen = (size_t)(data[p] | ((uint16_t)data[p + 1] << 8));
        p += 2;
        if (!plen || plen > MESH_V3_MAX_PAYLOAD || p + plen > length) {
            mesh_mailbox_init(mailbox); return false;
        }
        /* Insert directly, preserving timestamps. */
        int slot = free_slot(mailbox);
        if (slot < 0) { drop_oldest(mailbox); slot = free_slot(mailbox); }
        if (slot < 0) slot = 0;
        mesh_mailbox_entry_t *e = &mailbox->entries[slot];
        memset(e, 0, sizeof *e);
        e->used = true;
        e->sender_node = sender;
        e->message_id = msgid;
        memcpy(e->recipient, recipient, rlen + 1);
        e->arrived_ms = arrived;
        e->expires_ms = expires;
        e->read = read;
        e->length = (uint8_t)plen;
        memcpy(e->payload, data + p, plen);
        p += plen;
    }
    return true;
}
