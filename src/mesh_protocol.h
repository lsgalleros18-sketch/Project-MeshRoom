#ifndef MESH_PROTOCOL_H
#define MESH_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MESH_NODE_ID_LEN 15
#define MESH_RADIO_PACKET_LIMIT 255
#define MESH_VERSION 2
#define MESH_MAX_NAME_BYTES 24
#define MESH_TYPE_DATA 0x01
#define MESH_TYPE_ACK 0x02
#define MESH_BROADCAST_ID "*"
#define MESH_VERSION_SIZE 1
#define MESH_PACKET_TYPE_SIZE 1
#define MESH_MESSAGE_ID_SIZE 4
#define MESH_PAYLOAD_LENGTH_SIZE 1
#define MESH_CRC_SIZE 2
#define MESH_OFFSET_VERSION 0
#define MESH_OFFSET_TYPE (MESH_OFFSET_VERSION + MESH_VERSION_SIZE)
#define MESH_OFFSET_SOURCE (MESH_OFFSET_TYPE + MESH_PACKET_TYPE_SIZE)
#define MESH_OFFSET_DESTINATION (MESH_OFFSET_SOURCE + MESH_NODE_ID_LEN)
#define MESH_OFFSET_MESSAGE_ID (MESH_OFFSET_DESTINATION + MESH_NODE_ID_LEN)
#define MESH_OFFSET_PAYLOAD_LENGTH (MESH_OFFSET_MESSAGE_ID + MESH_MESSAGE_ID_SIZE)
#define MESH_HEADER_SIZE (MESH_OFFSET_PAYLOAD_LENGTH + MESH_PAYLOAD_LENGTH_SIZE)
#define MESH_OFFSET_PAYLOAD MESH_HEADER_SIZE
#define MESH_OFFSET_CRC(payload_length) (MESH_OFFSET_PAYLOAD + (payload_length))
#define MESH_MIN_PACKET_SIZE (MESH_HEADER_SIZE + MESH_CRC_SIZE)
#define MESH_PACKET_SIZE(payload_length) (MESH_OFFSET_CRC(payload_length) + MESH_CRC_SIZE)
#define MESH_MAX_PAYLOAD (MESH_RADIO_PACKET_LIMIT - MESH_MIN_PACKET_SIZE)
#define MESH_MAX_PACKET_SIZE MESH_PACKET_SIZE(MESH_MAX_PAYLOAD)

_Static_assert(MESH_HEADER_SIZE == 37, "15-byte node IDs require a 37-byte header");
_Static_assert(MESH_MAX_PAYLOAD == 216, "SX1278 packet limit requires a 216-byte payload");

typedef struct {
    uint8_t type;
    char source[MESH_NODE_ID_LEN + 1];
    char destination[MESH_NODE_ID_LEN + 1];
    uint32_t message_id;
    uint8_t payload_length;
    uint8_t payload[MESH_MAX_PAYLOAD];
} mesh_packet_t;

typedef struct { const char *name; size_t name_length; const char *text; size_t text_length; } mesh_data_view_t;

typedef enum {
    MESH_PARSE_OK, MESH_PARSE_LENGTH, MESH_PARSE_VERSION,
    MESH_PARSE_TYPE, MESH_PARSE_SOURCE, MESH_PARSE_DESTINATION,
    MESH_PARSE_ID, MESH_PARSE_PAYLOAD_LENGTH, MESH_PARSE_CRC
} mesh_parse_result_t;

bool mesh_node_id_valid(const char *id);
bool mesh_node_id_is_broadcast(const char *id);
bool mesh_node_id_equal(const char *a, const char *b);
bool mesh_node_id_encode(const char *id, uint8_t out[MESH_NODE_ID_LEN]);
bool mesh_node_id_numeric_valid(const char *id);
bool mesh_utf8_valid(const uint8_t *text, size_t length, bool allow_message_controls);
size_t mesh_max_message_bytes(size_t name_length);
bool mesh_data_payload_encode(const char *name, const char *text, uint8_t *out, size_t capacity, size_t *length);
bool mesh_data_payload_decode(const uint8_t *payload, size_t length, mesh_data_view_t *out);
uint16_t mesh_crc16(const uint8_t *data, size_t length);
bool mesh_packet_serialize(const mesh_packet_t *packet, uint8_t *out,
                           size_t capacity, size_t *out_length);
mesh_parse_result_t mesh_packet_parse(const uint8_t *buf, size_t length,
                                      mesh_packet_t *out);

#endif
