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

/* `to` names the account on the destination node that a message is for, or is
 * NULL/empty when the message is addressed to the node as a whole. */
typedef struct { const char *name; size_t name_length; const char *text; size_t text_length;
                 const char *to; size_t to_length;
                 const char *from; size_t from_length; } mesh_data_view_t;
/* An identity record: algorithm byte, then node + issued + public key +
 * signature. Only the signed form exists; an unsigned claim could never be
 * pinned to a node, so it would not be addressable. */
#define MESH_IDENTITY_ALG_ECDSA_P256 1
#define MESH_IDENTITY_PUBKEY_SIZE 64
#define MESH_IDENTITY_SIGNATURE_SIZE 64
#define MESH_IDENTITY_DOMAIN "MeshRoom-id-1"
typedef struct {
    const char *user;
    size_t user_length;
    uint16_t node;
    uint32_t issued;
    const uint8_t *pubkey;
    const uint8_t *signature;
} mesh_identity_view_t;

typedef enum {
    MESH_PARSE_OK, MESH_PARSE_LENGTH, MESH_PARSE_VERSION,
    MESH_PARSE_TYPE, MESH_PARSE_SOURCE, MESH_PARSE_DESTINATION,
    MESH_PARSE_ID, MESH_PARSE_PAYLOAD_LENGTH, MESH_PARSE_CRC
} mesh_parse_result_t;

bool mesh_node_id_valid(const char *id);
bool mesh_node_id_is_broadcast(const char *id);

/* How many times a group address is delivered on this node. One, always: the
 * accounts here share one log, and a per-account fan-out would store and show
 * the same message again for each of them. */
unsigned mesh_group_deliveries(const char *to);
bool mesh_node_id_equal(const char *a, const char *b);
/* A signed-in viewer sees broadcasts and only the private messages it sent or
 * received. Admins get no extra visibility. */
bool mesh_message_visible(const char *viewer, bool broadcast, bool outgoing,
                          const char *owner, const char *to);
bool mesh_node_id_encode(const char *id, uint8_t out[MESH_NODE_ID_LEN]);
bool mesh_node_id_numeric_valid(const char *id);
bool mesh_utf8_valid(const uint8_t *text, size_t length, bool allow_message_controls);
size_t mesh_max_message_bytes(size_t name_length);
/* Longest prefix that fits max_bytes without splitting a UTF-8 sequence. */
size_t mesh_utf8_prefix_bytes(const char *text, size_t max_bytes);
bool mesh_data_payload_encode(const char *name, const char *text, uint8_t *out, size_t capacity, size_t *length);
bool mesh_data_payload_decode(const uint8_t *payload, size_t length, mesh_data_view_t *out);
uint16_t mesh_crc16(const uint8_t *data, size_t length);
bool mesh_packet_serialize(const mesh_packet_t *packet, uint8_t *out,
                           size_t capacity, size_t *out_length);
mesh_parse_result_t mesh_packet_parse(const uint8_t *buf, size_t length,
                                      mesh_packet_t *out);

/* Protocol v3 frame, frozen in MASTERLIST.md C.1. The 16-byte tag is opaque to
 * this layer: the AEAD layer seals and verifies it. Until the firmware path
 * migrates, v2 above is still what main.c transmits. */
#define MESH_V3_VERSION 3
#define MESH_TYPE_HELLO 0x03
/* Announces which local accounts live on the sending node, so a peer can address
 * user@node. Carries no key material: see the D2 decision in MASTERLIST.md. */
#define MESH_TYPE_IDENTITY 0x04
#define MESH_TYPE_ROUTE 0x05
/* Empty-payload one-hop broadcast asking neighbours to send their ROUTE record. */
#define MESH_TYPE_ROUTE_REQ 0x07
/* Sender query against the recipient's mailbox: did this message arrive?
 * Payload is [op][sender u16][message id u32]. A node that has never heard of
 * the message answers absent; silence means it never got the query. */
#define MESH_TYPE_MAILBOX 0x06
#define MESH_MAILBOX_QUERY_SIZE 7
#define MESH_MAILBOX_OP_QUERY 0
#define MESH_MAILBOX_OP_PRESENT 1
#define MESH_MAILBOX_OP_ABSENT 2
#define MESH_MAILBOX_OP_READ 3
#define MESH_V3_HEADER_SIZE 32
#define MESH_V3_TAG_SIZE 16
#define MESH_V3_MAX_PAYLOAD 207
#define MESH_V3_MAX_FRAME (MESH_V3_HEADER_SIZE + MESH_V3_MAX_PAYLOAD + MESH_V3_TAG_SIZE)
#define MESH_V3_MAX_NAME_BYTES 20
/* Account names are bounded by the accounts code (24 bytes), not by the node
 * name limit, so the recipient field gets its own bound. */
#define MESH_V3_MAX_TO_BYTES 23
/* A sealed DM replaces the readable payload with [marker][nonce][cipher+tag];
 * the name, text and account only exist inside the ciphertext. 0xF0 cannot be a
 * name length, so a node without sealed DMs drops it instead of misreading it. */
#define MESH_DM_SEALED 0xF0
#define MESH_DM_SEALED_AAD "mr-dm"
#define MESH_DM_SEALED_AAD_SIZE 5
#define MESH_DM_SEALED_HEADER (1 + MESH_V3_NONCE_SIZE)
#define MESH_DM_SEALED_MIN (MESH_DM_SEALED_HEADER + MESH_V3_TAG_SIZE + 4)
#define MESH_V3_MAX_TEXT_BYTES 120
#define MESH_V3_MAX_HOP_LIMIT 4
#define MESH_V3_ACK_PAYLOAD_SIZE 10
#define MESH_V3_FLAG_BROADCAST 0x01
#define MESH_V3_FLAG_EPHEMERAL 0x02
#define MESH_V3_OFF_VERSION 0
#define MESH_V3_OFF_TYPE 1
#define MESH_V3_OFF_FLAGS 2
#define MESH_V3_OFF_DESTINATION 3
#define MESH_V3_OFF_ORIGIN_NODE 5
#define MESH_V3_OFF_ORIGIN_SEQ 7
#define MESH_V3_OFF_ORIGIN_HOP_LIMIT 15
#define MESH_V3_OFF_REMAINING_HOPS 16
#define MESH_V3_OFF_TX_NODE 17
#define MESH_V3_OFF_NONCE_PREFIX 19
#define MESH_V3_OFF_NONCE_COUNTER 23
#define MESH_V3_OFF_PAYLOAD_LENGTH 31
#define MESH_V3_NONCE_SIZE 12
#define MESH_V3_OFF_PAYLOAD MESH_V3_HEADER_SIZE
#define MESH_V3_OFF_TAG(payload_length) (MESH_V3_OFF_PAYLOAD + (payload_length))
#define MESH_V3_FRAME_SIZE(payload_length) (MESH_V3_OFF_TAG(payload_length) + MESH_V3_TAG_SIZE)

_Static_assert(MESH_V3_OFF_PAYLOAD_LENGTH + 1 == MESH_V3_HEADER_SIZE,
               "C.1 header is 32 bytes");
_Static_assert(MESH_V3_MAX_FRAME == MESH_RADIO_PACKET_LIMIT,
               "C.1 frame is at most 255 bytes");

typedef struct {
    uint8_t type;
    uint8_t flags;
    uint16_t destination_node; /* 0 broadcasts; flag bit0 must agree */
    uint16_t origin_node;
    uint64_t origin_seq;
    uint8_t origin_hop_limit;
    uint8_t remaining_hops;
    uint16_t tx_node;
    uint32_t nonce_prefix;
    uint64_t nonce_counter;
    uint8_t payload_length;
    uint8_t payload[MESH_V3_MAX_PAYLOAD];
    uint8_t tag[MESH_V3_TAG_SIZE];
} mesh_v3_frame_t;

typedef enum {
    MESH_V3_OK, MESH_V3_ERR_LENGTH, MESH_V3_ERR_VERSION, MESH_V3_ERR_TYPE, MESH_V3_ERR_FLAGS,
    MESH_V3_ERR_NODE, MESH_V3_ERR_HOPS, MESH_V3_ERR_PAYLOAD
} mesh_v3_result_t;

bool mesh_v3_payload_encode(const char *name, const char *text, uint8_t *out,
                            size_t capacity, size_t *out_length);
/* Same, with the optional recipient account appended as <to_len><to>. */
bool mesh_v3_payload_encode_to(const char *name, const char *text, const char *to,
                               uint8_t *out, size_t capacity, size_t *out_length);
/* Same, with sender account appended after the recipient tail. */
bool mesh_v3_payload_encode_to_from(const char *name, const char *text, const char *to,
                                    const char *from, uint8_t *out, size_t capacity,
                                    size_t *out_length);
bool mesh_v3_identity_decode(const uint8_t *payload, size_t length,
                             mesh_identity_view_t *out);
bool mesh_v3_sealed_dm_encode(const uint8_t nonce[MESH_V3_NONCE_SIZE],
                             const uint8_t *sealed, size_t sealed_length,
                             uint8_t *out, size_t cap, size_t *out_len, uint8_t flags);
bool mesh_v3_sealed_dm_decode(const uint8_t *payload, size_t n,
                              const uint8_t **nonce, const uint8_t **sealed,
                              size_t *sealed_len, uint8_t flags);

bool mesh_v3_identity_encode_signed(uint16_t node, const char *user, uint32_t issued,
                                    const uint8_t pubkey[MESH_IDENTITY_PUBKEY_SIZE],
                                    const uint8_t signature[MESH_IDENTITY_SIGNATURE_SIZE],
                                    uint8_t *out, size_t capacity, size_t *out_length);
/* The bytes a signed record signs, so sender and verifier cannot drift. */
bool mesh_identity_signed_bytes(uint16_t node, const char *user, size_t user_length,
                                uint32_t issued, uint8_t *out, size_t capacity,
                                size_t *out_length);
/* Splits "user@1234" into the node and the account; "*" and "1234" give an
 * empty user. False on anything malformed. */
bool mesh_recipient_split(const char *address, char node[MESH_NODE_ID_LEN + 1],
                          char user[MESH_V3_MAX_TO_BYTES + 1]);
bool mesh_v3_payload_decode(const uint8_t *payload, size_t length,
                            mesh_data_view_t *out);
/* Longest text that fits beside a name of this length, capped by C.1. */
size_t mesh_v3_max_message_bytes(size_t name_length);
/* Longest text that fits a sealed DM with the largest account names. */
size_t mesh_v3_max_dm_message_bytes(size_t name_length);
bool mesh_v3_mailbox_encode(uint8_t op, uint16_t sender_node, uint32_t message_id,
                            uint8_t out[MESH_MAILBOX_QUERY_SIZE]);
bool mesh_v3_mailbox_decode(const uint8_t *payload, size_t length, uint8_t *op,
                            uint16_t *sender_node, uint32_t *message_id);
bool mesh_v3_ack_encode(uint16_t origin_node, uint64_t origin_seq,
                        uint8_t out[MESH_V3_ACK_PAYLOAD_SIZE]);
bool mesh_v3_ack_decode(const uint8_t *payload, size_t length,
                        uint16_t *origin_node, uint64_t *origin_seq);
void mesh_v3_nonce(uint32_t prefix, uint64_t counter,
                   uint8_t out[MESH_V3_NONCE_SIZE]);
bool mesh_v3_frame_serialize(const mesh_v3_frame_t *frame, uint8_t *out,
                             size_t capacity, size_t *out_length);
mesh_v3_result_t mesh_v3_frame_parse(const uint8_t *buf, size_t length,
                                     mesh_v3_frame_t *out);
/* Wire form is sealed, so its payload cannot be read before the AEAD opens it;
 * this skips the payload-content checks and keeps the length checks. */
mesh_v3_result_t mesh_v3_frame_parse_wire(const uint8_t *buf, size_t length,
                                          mesh_v3_frame_t *out);

/* Reserved nicknames (admin, administrator, system, meshroom, moderator),
 * matched case-insensitively against the trimmed name. */
bool mesh_name_reserved(const char *name, size_t length);

/* Derived from the node id, never stored: uniqueness follows from identities
 * the mesh already requires to be distinct. */
uint32_t mesh_nonce_prefix(uint16_t node_id);

/* True when a frame claims this node's identity under this node's nonce
 * prefix but was sealed by somebody else. */
bool mesh_nonce_conflict(const mesh_v3_frame_t *frame, uint16_t self_node, uint32_t self_prefix);

#endif
