#include "mesh_protocol.h"

#include <string.h>
#include <strings.h>

_Static_assert(MESH_MAX_PACKET_SIZE == MESH_RADIO_PACKET_LIMIT, "radio limit mismatch");

bool mesh_node_id_valid(const char *id)
{
    return mesh_node_id_is_broadcast(id) || mesh_node_id_numeric_valid(id);
}

bool mesh_node_id_numeric_valid(const char *id)
{
    if (!id || !*id || (*id == '0' && id[1])) return false;
    unsigned value = 0;
    for (const unsigned char *p = (const unsigned char *)id; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        value = value * 10U + (unsigned)(*p - '0');
        if (value > 9999U) return false;
    }
    return value >= 1U;
}

bool mesh_utf8_valid(const uint8_t *s, size_t n, bool message)
{
    if (!s || !n) return false;
    for (size_t i = 0; i < n;) {
        uint32_t cp; size_t k; uint8_t c = s[i];
        if (c < 0x80) { cp = c; k = 1; }
        else if (c >= 0xC2 && c <= 0xDF) { cp = c & 0x1F; k = 2; }
        else if (c >= 0xE0 && c <= 0xEF) { cp = c & 0x0F; k = 3; }
        else if (c >= 0xF0 && c <= 0xF4) { cp = c & 0x07; k = 4; }
        else return false;
        if (i + k > n) return false;
        for (size_t j = 1; j < k; ++j) { if ((s[i+j] & 0xC0) != 0x80) return false; cp = (cp << 6) | (s[i+j] & 0x3F); }
        if ((k == 3 && cp < 0x800) || (k == 4 && cp < 0x10000) || cp > 0x10FFFF ||
            (cp >= 0xD800 && cp <= 0xDFFF) || cp == 0 ||
            (cp < 0x20 && !(message && (cp == '\n' || cp == '\t'))) || (cp >= 0x7F && cp <= 0x9F) ||
            cp == 0x2028 || cp == 0x2029) return false;
        i += k;
    }
    return true;
}

size_t mesh_utf8_prefix_bytes(const char *text, size_t max_bytes)
{
    if (!text || !max_bytes) return 0;
    size_t length = strlen(text);
    if (length <= max_bytes) return length;
    size_t cut = max_bytes;
    while (cut > 0 && (((const uint8_t *)text)[cut] & 0xC0) == 0x80) --cut;
    return cut;
}

size_t mesh_max_message_bytes(size_t nn)
{
    return nn && nn <= MESH_MAX_NAME_BYTES && MESH_MAX_PAYLOAD > 2 + nn ? MESH_MAX_PAYLOAD - 2 - nn : 0;
}

bool mesh_data_payload_encode(const char *name, const char *text, uint8_t *out, size_t cap, size_t *out_length)
{
    if (!name || !text || !out || !out_length) return false;
    size_t nn = strlen(name), tn = strlen(text), need = 2 + nn + tn;
    if (nn > MESH_MAX_NAME_BYTES || tn > mesh_max_message_bytes(nn) || need > cap ||
        !mesh_utf8_valid((const uint8_t *)name, nn, false) || !mesh_utf8_valid((const uint8_t *)text, tn, true)) return false;
    out[0] = (uint8_t)nn; memcpy(out + 1, name, nn); out[nn + 1] = (uint8_t)tn;
    memcpy(out + nn + 2, text, tn); *out_length = need; return true;
}

bool mesh_data_payload_decode(const uint8_t *p, size_t n, mesh_data_view_t *out)
{
    if (!p || !out || n < 4) return false;
    size_t nn = p[0];
    if (!nn || nn > MESH_MAX_NAME_BYTES || n < nn + 3 || !mesh_utf8_valid(p + 1, nn, false)) return false;
    size_t tn = p[nn + 1];
    if (!tn || tn > mesh_max_message_bytes(nn) || n != nn + tn + 2 || !mesh_utf8_valid(p + nn + 2, tn, true)) return false;
    *out = (mesh_data_view_t){(const char *)(p + 1), nn, (const char *)(p + nn + 2), tn}; return true;
}

bool mesh_node_id_is_broadcast(const char *id) { return id && strcmp(id, MESH_BROADCAST_ID) == 0; }
bool mesh_node_id_equal(const char *a, const char *b) { return a && b && strcmp(a, b) == 0; }

bool mesh_node_id_encode(const char *id, uint8_t out[MESH_NODE_ID_LEN])
{
    if (!out || !mesh_node_id_valid(id)) return false;
    memset(out, 0, MESH_NODE_ID_LEN);
    memcpy(out, id, strlen(id));
    return true;
}

static bool packet_node_id_valid(const char id[MESH_NODE_ID_LEN + 1])
{
    size_t n = 0;
    while (n <= MESH_NODE_ID_LEN && id[n] != '\0') ++n;
    return n <= MESH_NODE_ID_LEN && mesh_node_id_valid(id);
}

static bool decode_id(const uint8_t *src, char out[MESH_NODE_ID_LEN + 1])
{
    size_t n = 0;
    while (n < MESH_NODE_ID_LEN && src[n]) ++n;
    for (size_t i = n; i < MESH_NODE_ID_LEN; ++i) if (src[i]) return false;
    memcpy(out, src, n); out[n] = 0;
    return mesh_node_id_valid(out);
}

uint16_t mesh_crc16(const uint8_t *data, size_t length)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < length; ++i) {
        crc ^= (uint16_t)data[i] << 8;
        for (unsigned b = 0; b < 8; ++b)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

bool mesh_packet_serialize(const mesh_packet_t *p, uint8_t *out, size_t cap, size_t *out_len)
{
    if (!p || !out || !out_len || p->message_id == 0 ||
        (p->type != MESH_TYPE_DATA && p->type != MESH_TYPE_ACK) ||
        p->payload_length > MESH_MAX_PAYLOAD ||
        (p->type == MESH_TYPE_ACK && p->payload_length) ||
        (p->type == MESH_TYPE_DATA && !p->payload_length) ||
        !packet_node_id_valid(p->source) || mesh_node_id_is_broadcast(p->source) ||
        !packet_node_id_valid(p->destination) ||
        (p->type == MESH_TYPE_ACK && mesh_node_id_is_broadcast(p->destination)) ||
        (p->type == MESH_TYPE_DATA && !mesh_data_payload_decode(p->payload, p->payload_length, &(mesh_data_view_t){0}))) return false;
    size_t n = (size_t)MESH_PACKET_SIZE(p->payload_length);
    if (cap < n) return false;
    out[MESH_OFFSET_VERSION] = MESH_VERSION; out[MESH_OFFSET_TYPE] = p->type;
    mesh_node_id_encode(p->source, &out[MESH_OFFSET_SOURCE]);
    mesh_node_id_encode(p->destination, &out[MESH_OFFSET_DESTINATION]);
    for (unsigned i = 0; i < MESH_MESSAGE_ID_SIZE; ++i) out[MESH_OFFSET_MESSAGE_ID + i] = (uint8_t)(p->message_id >> (8 * i));
    out[MESH_OFFSET_PAYLOAD_LENGTH] = p->payload_length;
    memcpy(&out[MESH_OFFSET_PAYLOAD], p->payload, p->payload_length);
    uint16_t crc = mesh_crc16(out, MESH_OFFSET_CRC(p->payload_length));
    out[MESH_OFFSET_CRC(p->payload_length)] = (uint8_t)crc;
    out[MESH_OFFSET_CRC(p->payload_length) + 1] = (uint8_t)(crc >> 8);
    *out_len = n; return true;
}

mesh_parse_result_t mesh_packet_parse(const uint8_t *buf, size_t n, mesh_packet_t *out)
{
    if (!buf || !out || n < (size_t)MESH_MIN_PACKET_SIZE || n > (size_t)MESH_MAX_PACKET_SIZE) return MESH_PARSE_LENGTH;
    if (buf[MESH_OFFSET_VERSION] != MESH_VERSION) return MESH_PARSE_VERSION;
    uint8_t type = buf[MESH_OFFSET_TYPE];
    if (type != MESH_TYPE_DATA && type != MESH_TYPE_ACK) return MESH_PARSE_TYPE;
    char src[MESH_NODE_ID_LEN + 1], dst[MESH_NODE_ID_LEN + 1];
    if (!decode_id(&buf[MESH_OFFSET_SOURCE], src) || mesh_node_id_is_broadcast(src)) return MESH_PARSE_SOURCE;
    if (!decode_id(&buf[MESH_OFFSET_DESTINATION], dst) || (type == MESH_TYPE_ACK && mesh_node_id_is_broadcast(dst))) return MESH_PARSE_DESTINATION;
    uint32_t id = 0;
    for (unsigned i = 0; i < MESH_MESSAGE_ID_SIZE; ++i) id |= (uint32_t)buf[MESH_OFFSET_MESSAGE_ID + i] << (8 * i);
    if (!id) return MESH_PARSE_ID;
    uint8_t plen = buf[MESH_OFFSET_PAYLOAD_LENGTH];
    if (plen > MESH_MAX_PAYLOAD || (type == MESH_TYPE_ACK && plen) ||
        (type == MESH_TYPE_DATA && !plen) || n != (size_t)MESH_PACKET_SIZE(plen)) return MESH_PARSE_PAYLOAD_LENGTH;
    uint16_t crc = mesh_crc16(buf, MESH_OFFSET_CRC(plen));
    if (buf[MESH_OFFSET_CRC(plen)] != (uint8_t)crc || buf[MESH_OFFSET_CRC(plen) + 1] != (uint8_t)(crc >> 8)) return MESH_PARSE_CRC;
    if (type == MESH_TYPE_DATA && !mesh_data_payload_decode(&buf[MESH_OFFSET_PAYLOAD], plen, &(mesh_data_view_t){0})) return MESH_PARSE_PAYLOAD_LENGTH;
    memset(out, 0, sizeof(*out)); out->type = type;
    memcpy(out->source, src, sizeof(src)); memcpy(out->destination, dst, sizeof(dst));
    out->message_id = id; out->payload_length = plen; memcpy(out->payload, &buf[MESH_OFFSET_PAYLOAD], plen);
    return MESH_PARSE_OK;
}

static void v3_put16(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
}

static void v3_put32(uint8_t *out, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) out[i] = (uint8_t)(value >> (8 * i));
}

static void v3_put64(uint8_t *out, uint64_t value)
{
    for (unsigned i = 0; i < 8; ++i) out[i] = (uint8_t)(value >> (8 * i));
}

static uint16_t v3_get16(const uint8_t *in)
{
    return (uint16_t)(in[0] | ((uint16_t)in[1] << 8));
}

static uint32_t v3_get32(const uint8_t *in)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= (uint32_t)in[i] << (8 * i);
    return value;
}

static uint64_t v3_get64(const uint8_t *in)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i) value |= (uint64_t)in[i] << (8 * i);
    return value;
}

static bool v3_node_valid(uint16_t node) { return node >= 1 && node <= 9999; }

static bool v3_type_valid(uint8_t type)
{
    return type == MESH_TYPE_DATA || type == MESH_TYPE_ACK || type == MESH_TYPE_HELLO;
}

/* C.1 freezes DATA and ACK payloads; the HELLO payload is defined and
 * validated in mesh_neighbour.h/.c, so only the length is checked here. */
static bool v3_payload_valid(uint8_t type, const uint8_t *payload, uint8_t length)
{
    if (type == MESH_TYPE_DATA) return mesh_v3_payload_decode(payload, length, &(mesh_data_view_t){0});
    if (type == MESH_TYPE_ACK) return length == MESH_V3_ACK_PAYLOAD_SIZE;
    return true;
}

bool mesh_v3_payload_encode(const char *name, const char *text, uint8_t *out,
                            size_t cap, size_t *out_len)
{
    if (!name || !text || !out || !out_len) return false;
    size_t nn = strlen(name), tn = strlen(text), need = 2 + nn + tn;
    if (!nn || nn > MESH_V3_MAX_NAME_BYTES || !tn || tn > MESH_V3_MAX_TEXT_BYTES ||
        need > MESH_V3_MAX_PAYLOAD || need > cap ||
        !mesh_utf8_valid((const uint8_t *)name, nn, false) ||
        !mesh_utf8_valid((const uint8_t *)text, tn, true)) return false;
    out[0] = (uint8_t)nn;
    memcpy(out + 1, name, nn);
    out[nn + 1] = (uint8_t)tn;
    memcpy(out + nn + 2, text, tn);
    *out_len = need;
    return true;
}

bool mesh_v3_payload_decode(const uint8_t *p, size_t n, mesh_data_view_t *out)
{
    if (!p || !out || n < 4) return false;
    size_t nn = p[0];
    if (!nn || nn > MESH_V3_MAX_NAME_BYTES || n < nn + 3) return false;
    size_t tn = p[nn + 1];
    if (!tn || tn > MESH_V3_MAX_TEXT_BYTES || n != nn + tn + 2) return false;
    if (!mesh_utf8_valid(p + 1, nn, false) || !mesh_utf8_valid(p + nn + 2, tn, true)) return false;
    *out = (mesh_data_view_t){(const char *)(p + 1), nn, (const char *)(p + nn + 2), tn};
    return true;
}

size_t mesh_v3_max_message_bytes(size_t nn)
{
    if (!nn || nn > MESH_V3_MAX_NAME_BYTES || MESH_V3_MAX_PAYLOAD <= 2 + nn) return 0;
    size_t room = MESH_V3_MAX_PAYLOAD - 2 - nn;
    return room < MESH_V3_MAX_TEXT_BYTES ? room : MESH_V3_MAX_TEXT_BYTES;
}

bool mesh_v3_ack_encode(uint16_t origin_node, uint64_t origin_seq,
                        uint8_t out[MESH_V3_ACK_PAYLOAD_SIZE])
{
    if (!out || !v3_node_valid(origin_node)) return false;
    v3_put16(out, origin_node);
    v3_put64(out + 2, origin_seq);
    return true;
}

bool mesh_v3_ack_decode(const uint8_t *payload, size_t length,
                        uint16_t *origin_node, uint64_t *origin_seq)
{
    if (!payload || !origin_node || !origin_seq || length != MESH_V3_ACK_PAYLOAD_SIZE) return false;
    uint16_t node = v3_get16(payload);
    if (!v3_node_valid(node)) return false;
    *origin_node = node;
    *origin_seq = v3_get64(payload + 2);
    return true;
}

/* C.1 nonce: per-transmitter prefix, then the counter, both little endian. */
void mesh_v3_nonce(uint32_t prefix, uint64_t counter, uint8_t out[MESH_V3_NONCE_SIZE])
{
    v3_put32(out, prefix);
    v3_put64(out + 4, counter);
}

bool mesh_v3_frame_serialize(const mesh_v3_frame_t *f, uint8_t *out, size_t cap, size_t *out_len)
{
    if (!f || !out || !out_len) return false;
    if (!v3_type_valid(f->type) || (f->flags & (uint8_t)~MESH_V3_FLAG_BROADCAST)) return false;
    if (f->destination_node > 9999) return false;
    if (((f->flags & MESH_V3_FLAG_BROADCAST) != 0) != (f->destination_node == 0)) return false;
    if (f->type == MESH_TYPE_ACK && f->destination_node == 0) return false;
    if (!v3_node_valid(f->origin_node) || !v3_node_valid(f->tx_node)) return false;
    if (!f->origin_hop_limit || f->origin_hop_limit > MESH_V3_MAX_HOP_LIMIT) return false;
    if (!f->remaining_hops || f->remaining_hops > f->origin_hop_limit) return false;
    if (f->payload_length > MESH_V3_MAX_PAYLOAD ||
        !v3_payload_valid(f->type, f->payload, f->payload_length)) return false;
    size_t n = (size_t)MESH_V3_FRAME_SIZE(f->payload_length);
    if (cap < n) return false;
    out[MESH_V3_OFF_VERSION] = MESH_V3_VERSION;
    out[MESH_V3_OFF_TYPE] = f->type;
    out[MESH_V3_OFF_FLAGS] = f->flags;
    v3_put16(&out[MESH_V3_OFF_DESTINATION], f->destination_node);
    v3_put16(&out[MESH_V3_OFF_ORIGIN_NODE], f->origin_node);
    v3_put64(&out[MESH_V3_OFF_ORIGIN_SEQ], f->origin_seq);
    out[MESH_V3_OFF_ORIGIN_HOP_LIMIT] = f->origin_hop_limit;
    out[MESH_V3_OFF_REMAINING_HOPS] = f->remaining_hops;
    v3_put16(&out[MESH_V3_OFF_TX_NODE], f->tx_node);
    v3_put32(&out[MESH_V3_OFF_NONCE_PREFIX], f->nonce_prefix);
    v3_put64(&out[MESH_V3_OFF_NONCE_COUNTER], f->nonce_counter);
    out[MESH_V3_OFF_PAYLOAD_LENGTH] = f->payload_length;
    memcpy(&out[MESH_V3_OFF_PAYLOAD], f->payload, f->payload_length);
    memcpy(&out[MESH_V3_OFF_TAG(f->payload_length)], f->tag, MESH_V3_TAG_SIZE);
    *out_len = n;
    return true;
}

static mesh_v3_result_t v3_parse(const uint8_t *buf, size_t n, mesh_v3_frame_t *out,
                                 bool sealed)
{
    if (!buf || !out || n < (size_t)MESH_V3_FRAME_SIZE(0) || n > (size_t)MESH_V3_MAX_FRAME)
        return MESH_V3_ERR_LENGTH;
    if (buf[MESH_V3_OFF_VERSION] != MESH_V3_VERSION) return MESH_V3_ERR_VERSION;
    uint8_t type = buf[MESH_V3_OFF_TYPE];
    if (!v3_type_valid(type)) return MESH_V3_ERR_TYPE;
    if (buf[MESH_V3_OFF_FLAGS] & (uint8_t)~MESH_V3_FLAG_BROADCAST) return MESH_V3_ERR_FLAGS;
    uint16_t destination_node = v3_get16(&buf[MESH_V3_OFF_DESTINATION]);
    if (((buf[MESH_V3_OFF_FLAGS] & MESH_V3_FLAG_BROADCAST) != 0) != (destination_node == 0))
        return MESH_V3_ERR_FLAGS;
    uint16_t origin_node = v3_get16(&buf[MESH_V3_OFF_ORIGIN_NODE]);
    uint16_t tx_node = v3_get16(&buf[MESH_V3_OFF_TX_NODE]);
    if (destination_node > 9999 || !v3_node_valid(origin_node) || !v3_node_valid(tx_node))
        return MESH_V3_ERR_NODE;
    if (type == MESH_TYPE_ACK && destination_node == 0) return MESH_V3_ERR_NODE;
    uint8_t hop_limit = buf[MESH_V3_OFF_ORIGIN_HOP_LIMIT];
    uint8_t hops = buf[MESH_V3_OFF_REMAINING_HOPS];
    if (!hop_limit || hop_limit > MESH_V3_MAX_HOP_LIMIT || !hops || hops > hop_limit)
        return MESH_V3_ERR_HOPS;
    uint8_t plen = buf[MESH_V3_OFF_PAYLOAD_LENGTH];
    if (plen > MESH_V3_MAX_PAYLOAD) return MESH_V3_ERR_PAYLOAD;
    if (n != (size_t)MESH_V3_FRAME_SIZE(plen)) return MESH_V3_ERR_LENGTH;
    if (type == MESH_TYPE_ACK && plen != MESH_V3_ACK_PAYLOAD_SIZE) return MESH_V3_ERR_PAYLOAD;
    if (!sealed && !v3_payload_valid(type, &buf[MESH_V3_OFF_PAYLOAD], plen)) return MESH_V3_ERR_PAYLOAD;
    memset(out, 0, sizeof(*out));
    out->type = type;
    out->flags = buf[MESH_V3_OFF_FLAGS];
    out->destination_node = destination_node;
    out->origin_node = origin_node;
    out->origin_seq = v3_get64(&buf[MESH_V3_OFF_ORIGIN_SEQ]);
    out->origin_hop_limit = hop_limit;
    out->remaining_hops = hops;
    out->tx_node = tx_node;
    out->nonce_prefix = v3_get32(&buf[MESH_V3_OFF_NONCE_PREFIX]);
    out->nonce_counter = v3_get64(&buf[MESH_V3_OFF_NONCE_COUNTER]);
    out->payload_length = plen;
    memcpy(out->payload, &buf[MESH_V3_OFF_PAYLOAD], plen);
    memcpy(out->tag, &buf[MESH_V3_OFF_TAG(plen)], MESH_V3_TAG_SIZE);
    return MESH_V3_OK;
}

mesh_v3_result_t mesh_v3_frame_parse(const uint8_t *buf, size_t n, mesh_v3_frame_t *out)
{
    return v3_parse(buf, n, out, false);
}

mesh_v3_result_t mesh_v3_frame_parse_wire(const uint8_t *buf, size_t n, mesh_v3_frame_t *out)
{
    return v3_parse(buf, n, out, true);
}

/* Names that imply an authority this AP cannot back: a node calling itself
 * "admin" would be indistinguishable from the future shared admin account. */
static const char *const s_reserved_names[] = {
    "admin", "administrator", "system", "meshroom", "moderator",
};

bool mesh_name_reserved(const char *name, size_t length)
{
    if (name == NULL) return false;
    for (size_t i = 0; i < sizeof(s_reserved_names) / sizeof(s_reserved_names[0]); ++i)
        if (strlen(s_reserved_names[i]) == length && strncasecmp(name, s_reserved_names[i], length) == 0)
            return true;
    return false;
}

/* Nonce prefix for this transmitter: 'MR' in the high half and the node id in
 * the low half, so two nodes with different ids can never share a prefix and
 * no provisioning step has to compare them. */
uint32_t mesh_nonce_prefix(uint16_t node_id)
{
    return 0x4D520000u | (uint32_t)node_id;
}

/* Another transmitter using this node's identity and nonce prefix. Two nodes
 * that share a prefix also share counter space, so their frames are
 * indistinguishable: that is a forgery, not traffic. A relay re-seals with its
 * own prefix, so a relayed copy of our own frame is not a conflict. */
bool mesh_nonce_conflict(const mesh_v3_frame_t *frame, uint16_t self_node, uint32_t self_prefix)
{
    return frame != NULL && frame->origin_node == self_node &&
           frame->nonce_prefix == self_prefix && frame->tx_node != self_node;
}
