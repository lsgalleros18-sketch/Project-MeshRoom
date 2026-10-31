#include "mesh_protocol.h"

#include <string.h>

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
