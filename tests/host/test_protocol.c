#include "mesh_protocol.h"
#include <assert.h>
#include <string.h>
static void seal(uint8_t *p){size_t o=MESH_OFFSET_CRC(p[MESH_OFFSET_PAYLOAD_LENGTH]);uint16_t c=mesh_crc16(p,o);p[o]=(uint8_t)c;p[o+1]=(uint8_t)(c>>8);}
int main(void) {
    assert(mesh_crc16((const uint8_t *)"123456789",9)==0x29B1);
    assert(mesh_node_id_numeric_valid("1") && mesh_node_id_numeric_valid("9999"));
    assert(!mesh_node_id_numeric_valid("") && !mesh_node_id_numeric_valid("0") && !mesh_node_id_numeric_valid("01") && !mesh_node_id_numeric_valid("+1") && !mesh_node_id_numeric_valid("-1") && !mesh_node_id_numeric_valid("10000") && !mesh_node_id_numeric_valid("node"));
    assert(mesh_node_id_is_broadcast("*") && !mesh_node_id_numeric_valid("*"));
    assert(mesh_max_message_bytes(24)==190);
    uint8_t payload[MESH_MAX_PAYLOAD]; size_t plen=0; mesh_data_view_t view;
    assert(mesh_data_payload_encode("Lloyd","hello",payload,sizeof(payload),&plen));
    assert(mesh_data_payload_decode(payload,plen,&view) && view.name_length==5 && view.text_length==5);
    assert(!mesh_data_payload_encode("bad\nname","hello",payload,sizeof(payload),&plen));
    assert(!mesh_data_payload_encode("A","bad\001text",payload,sizeof(payload),&plen));
    assert(mesh_data_payload_encode("A","line1\nline2\t",payload,sizeof(payload),&plen));
    const uint8_t overlong[]={0xC0,0x80};assert(!mesh_utf8_valid(overlong,sizeof(overlong),true));
    const uint8_t nul[]={0};const uint8_t surrogate[]={0xED,0xA0,0x80};const uint8_t too_high[]={0xF4,0x90,0x80,0x80};
    assert(!mesh_utf8_valid(nul,sizeof(nul),true)&&!mesh_utf8_valid(surrogate,sizeof(surrogate),true)&&!mesh_utf8_valid(too_high,sizeof(too_high),true));
    assert(mesh_utf8_valid((const uint8_t *)"A\xE2\x98\x83",4,false));
    char too_long[192];memset(too_long,'x',sizeof(too_long)-1);too_long[sizeof(too_long)-1]=0;
    assert(!mesh_data_payload_encode("abcdefghijklmnopqrstuvwx",too_long,payload,sizeof(payload),&plen));
    char max_text[191];memset(max_text,'x',190);max_text[190]=0;
    assert(mesh_data_payload_encode("abcdefghijklmnopqrstuvwx",max_text,payload,sizeof(payload),&plen)&&plen==MESH_MAX_PAYLOAD);
    mesh_packet_t p={.type=MESH_TYPE_DATA,.message_id=42}, q; strcpy(p.source,"1"); strcpy(p.destination,"2");
    assert(mesh_data_payload_encode("Lloyd","hello",p.payload,sizeof(p.payload),&plen)); p.payload_length=(uint8_t)plen;
    uint8_t bytes[MESH_MAX_PACKET_SIZE]; size_t n;
    assert(mesh_packet_serialize(&p,bytes,sizeof(bytes),&n));
    assert(mesh_packet_parse(bytes,n,&q)==MESH_PARSE_OK && q.payload_length==plen);
    bytes[MESH_OFFSET_VERSION]=1; assert(mesh_packet_parse(bytes,n,&q)==MESH_PARSE_VERSION);
    assert(mesh_packet_serialize(&p,bytes,sizeof(bytes),&n));
    bytes[MESH_OFFSET_PAYLOAD+6]=6;seal(bytes);assert(mesh_packet_parse(bytes,n,&q)==MESH_PARSE_PAYLOAD_LENGTH);
    assert(mesh_packet_serialize(&p,bytes,sizeof(bytes),&n));bytes[MESH_OFFSET_PAYLOAD+1]=0xC0;seal(bytes);assert(mesh_packet_parse(bytes,n,&q)==MESH_PARSE_PAYLOAD_LENGTH);
    assert(mesh_packet_serialize(&p,bytes,sizeof(bytes),&n));bytes[n-1]^=1;assert(mesh_packet_parse(bytes,n,&q)==MESH_PARSE_CRC);
    p.type=MESH_TYPE_ACK;p.payload_length=0;assert(mesh_packet_serialize(&p,bytes,sizeof(bytes),&n));
    assert(mesh_packet_parse(bytes,n,&q)==MESH_PARSE_OK&&q.type==MESH_TYPE_ACK&&q.payload_length==0);
    /* Protocol v3 frame, frozen layout in MASTERLIST C.1 */
    char v3_name20[21], v3_name21[22], v3_text120[121], v3_text121[122];
    memset(v3_name20, 'a', 20); v3_name20[20] = 0;
    memset(v3_name21, 'a', 21); v3_name21[21] = 0;
    memset(v3_text120, 'b', 120); v3_text120[120] = 0;
    memset(v3_text121, 'b', 121); v3_text121[121] = 0;
    uint8_t v3p[MESH_V3_MAX_PAYLOAD]; size_t v3plen = 0;
    assert(mesh_v3_payload_encode("Lloyd", "hello", v3p, sizeof(v3p), &v3plen) && v3plen == 14);
    assert(mesh_v3_payload_decode(v3p, v3plen, &view) && view.name_length == 5 && view.text_length == 5);
    assert(!mesh_v3_payload_encode("", "hello", v3p, sizeof(v3p), &v3plen));
    assert(!mesh_v3_payload_encode("Lloyd", "", v3p, sizeof(v3p), &v3plen));
    assert(!mesh_v3_payload_encode(v3_name21, "hello", v3p, sizeof(v3p), &v3plen));
    assert(mesh_v3_payload_encode(v3_name20, "x", v3p, sizeof(v3p), &v3plen) && v3plen == 25);
    assert(mesh_v3_payload_encode("A", v3_text120, v3p, sizeof(v3p), &v3plen) && v3plen == 125);
    assert(!mesh_v3_payload_encode("A", v3_text121, v3p, sizeof(v3p), &v3plen));
    assert(!mesh_v3_payload_encode("bad\nname", "hi", v3p, sizeof(v3p), &v3plen));
    /* The display-name limit is the v3 limit, so a stored name can always be
     * sent and /api/state never reports zero deliverable bytes for it. */
    assert(mesh_v3_max_message_bytes(MESH_V3_MAX_NAME_BYTES) == MESH_V3_MAX_TEXT_BYTES);
    assert(mesh_v3_max_message_bytes(MESH_V3_MAX_NAME_BYTES + 1) == 0);
    assert(mesh_v3_max_message_bytes(0) == 0);
    /* Sender account tail and DM length budget. */
    assert(mesh_v3_payload_encode_to_from("Lloyd", "hello", "bob", "alice", v3p, sizeof(v3p), &v3plen));
    assert(mesh_v3_payload_decode(v3p, v3plen, &view) && view.to_length == 3 &&
           view.from_length == 5 && !memcmp(view.to, "bob", 3) && !memcmp(view.from, "alice", 5));
    assert(mesh_v3_payload_encode_to_from("Lloyd", "hi", NULL, "alice", v3p, sizeof(v3p), &v3plen));
    assert(mesh_v3_payload_decode(v3p, v3plen, &view) && !view.to_length && view.from_length == 5);
    assert(mesh_v3_max_dm_message_bytes(MESH_V3_MAX_NAME_BYTES) == 108);
    assert(mesh_v3_max_dm_message_bytes(4) == MESH_V3_MAX_TEXT_BYTES);
    assert(mesh_v3_max_dm_message_bytes(0) == 0);
    assert(mesh_v3_max_dm_message_bytes(MESH_V3_MAX_NAME_BYTES + 1) == 0);
    /* Visibility: signed out sees nothing; private rows only for sender or
     * recipient; admin gets no bypass. */
    assert(!mesh_message_visible(NULL, true, false, "", ""));
    assert(!mesh_message_visible("", true, false, "", ""));
    assert(mesh_message_visible("alice", true, false, "", ""));
    assert(mesh_message_visible("alice", false, true, "alice", "bob"));
    assert(!mesh_message_visible("bob", false, true, "alice", "bob"));
    assert(mesh_message_visible("bob", false, false, "alice", "bob"));
    assert(!mesh_message_visible("alice", false, false, "alice", "bob"));
    assert(!mesh_message_visible("admin", false, false, "alice", "bob"));
    assert(mesh_v3_payload_encode(v3_name20, v3_text120, v3p, sizeof(v3p), &v3plen) && v3plen == 144);
    assert(mesh_utf8_prefix_bytes(v3_name20, MESH_V3_MAX_NAME_BYTES) == 20);
    assert(mesh_utf8_prefix_bytes(v3_name21, MESH_V3_MAX_NAME_BYTES) == 20);
    assert(mesh_utf8_prefix_bytes("short", MESH_V3_MAX_NAME_BYTES) == 5);
    /* Never split a multi-byte character: 19 bytes plus a 2-byte character
     * cannot be cut at 20, so the prefix stops at 19. */
    char v3_wide[22]; memset(v3_wide, 'a', 19); v3_wide[19] = (char)0xC3;
    v3_wide[20] = (char)0xA9; v3_wide[21] = 0;
    assert(mesh_utf8_prefix_bytes(v3_wide, MESH_V3_MAX_NAME_BYTES) == 19);
    assert(!mesh_v3_payload_decode(v3p, v3plen - 1, &view));
    uint8_t v3ack[MESH_V3_ACK_PAYLOAD_SIZE]; uint16_t v3ack_node = 0; uint64_t v3ack_seq = 0;
    assert(mesh_v3_ack_encode(321, 0x0102030405060708ULL, v3ack));
    assert(mesh_v3_ack_decode(v3ack, sizeof(v3ack), &v3ack_node, &v3ack_seq) &&
           v3ack_node == 321 && v3ack_seq == 0x0102030405060708ULL);
    assert(!mesh_v3_ack_encode(0, 1, v3ack));
    assert(!mesh_v3_ack_decode(v3ack, sizeof(v3ack) - 1, &v3ack_node, &v3ack_seq));
    /* Mailbox query: op, sender and message id round-trip; bad ops and short
     * payloads are refused so a malformed query cannot be answered. */
    uint8_t v3mb[MESH_MAILBOX_QUERY_SIZE], v3mb_op = 0xFF; uint16_t v3mb_node = 0;
    uint32_t v3mb_id = 0;
    assert(mesh_v3_mailbox_encode(MESH_MAILBOX_OP_PRESENT, 321, 0xDEADBEEF, v3mb));
    assert(mesh_v3_mailbox_decode(v3mb, sizeof(v3mb), &v3mb_op, &v3mb_node, &v3mb_id) &&
           v3mb_op == MESH_MAILBOX_OP_PRESENT && v3mb_node == 321 && v3mb_id == 0xDEADBEEFU);
    assert(mesh_v3_mailbox_encode(MESH_MAILBOX_OP_READ, 321, 7, v3mb));
    assert(mesh_v3_mailbox_decode(v3mb, sizeof(v3mb), &v3mb_op, &v3mb_node, &v3mb_id) &&
           v3mb_op == MESH_MAILBOX_OP_READ && v3mb_id == 7);
    assert(!mesh_v3_mailbox_encode(MESH_MAILBOX_OP_READ + 1, 321, 1, v3mb));
    assert(!mesh_v3_mailbox_encode(MESH_MAILBOX_OP_QUERY, 0, 1, v3mb));
    assert(!mesh_v3_mailbox_decode(v3mb, sizeof(v3mb) - 1, &v3mb_op, &v3mb_node, &v3mb_id));
    v3mb[0] = 9;
    assert(!mesh_v3_mailbox_decode(v3mb, sizeof(v3mb), &v3mb_op, &v3mb_node, &v3mb_id));
    mesh_v3_frame_t vf = {0}, vg;
    uint8_t v3f[MESH_V3_MAX_FRAME], v3bad[MESH_V3_MAX_FRAME]; size_t v3n = 0;
    assert(mesh_v3_payload_encode("Lloyd", "hello", vf.payload, sizeof(vf.payload), &v3plen));
    vf.type = MESH_TYPE_DATA; vf.flags = MESH_V3_FLAG_BROADCAST;
    vf.origin_node = 1; vf.origin_seq = 7;
    vf.origin_hop_limit = MESH_V3_MAX_HOP_LIMIT; vf.remaining_hops = MESH_V3_MAX_HOP_LIMIT;
    vf.tx_node = 42; vf.nonce_prefix = 0x11223344; vf.nonce_counter = 9;
    vf.payload_length = (uint8_t)v3plen; vf.tag[0] = 0xA5; vf.tag[15] = 0x5A;
    assert(mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n));
    assert(v3n == MESH_V3_FRAME_SIZE(14) && v3n == 62);
    assert(v3f[MESH_V3_OFF_VERSION] == MESH_V3_VERSION && v3f[MESH_V3_OFF_TYPE] == MESH_TYPE_DATA &&
           v3f[MESH_V3_OFF_FLAGS] == MESH_V3_FLAG_BROADCAST);
    assert(v3f[MESH_V3_OFF_DESTINATION] == 0 && v3f[MESH_V3_OFF_DESTINATION + 1] == 0);
    assert(v3f[MESH_V3_OFF_ORIGIN_NODE] == 1 && v3f[MESH_V3_OFF_ORIGIN_NODE + 1] == 0 &&
           v3f[MESH_V3_OFF_ORIGIN_SEQ] == 7);
    assert(v3f[MESH_V3_OFF_TX_NODE] == 42 && v3f[MESH_V3_OFF_TX_NODE + 1] == 0);
    assert(v3f[MESH_V3_OFF_NONCE_PREFIX] == 0x44 && v3f[MESH_V3_OFF_NONCE_PREFIX + 3] == 0x11);
    assert(v3f[MESH_V3_OFF_NONCE_COUNTER] == 9 && v3f[MESH_V3_OFF_NONCE_COUNTER + 1] == 0);
    assert(v3f[MESH_V3_OFF_PAYLOAD_LENGTH] == 14 && v3f[MESH_V3_OFF_TAG(14)] == 0xA5 &&
           v3f[MESH_V3_OFF_TAG(14) + 15] == 0x5A);
    assert(mesh_v3_frame_parse(v3f, v3n, &vg) == MESH_V3_OK);
    assert(vg.type == MESH_TYPE_DATA && vg.flags == MESH_V3_FLAG_BROADCAST &&
           vg.destination_node == 0 && vg.origin_node == 1 && vg.origin_seq == 7);
    assert(vg.origin_hop_limit == 4 && vg.remaining_hops == 4 && vg.tx_node == 42);
    assert(vg.nonce_prefix == 0x11223344 && vg.nonce_counter == 9 && vg.payload_length == 14);
    assert(memcmp(vg.payload, vf.payload, 14) == 0 && vg.tag[0] == 0xA5 && vg.tag[15] == 0x5A);
    memcpy(v3bad, v3f, v3n); assert(mesh_v3_frame_parse(v3bad, v3n - 1, &vg) == MESH_V3_ERR_LENGTH);
    assert(mesh_v3_frame_parse(v3bad, v3n + 1, &vg) == MESH_V3_ERR_LENGTH);
    memcpy(v3bad, v3f, v3n); v3bad[MESH_V3_OFF_VERSION] = 2;
    assert(mesh_v3_frame_parse(v3bad, v3n, &vg) == MESH_V3_ERR_VERSION);
    memcpy(v3bad, v3f, v3n); v3bad[MESH_V3_OFF_TYPE] = 0x7F;
    assert(mesh_v3_frame_parse(v3bad, v3n, &vg) == MESH_V3_ERR_TYPE);
    memcpy(v3bad, v3f, v3n); v3bad[MESH_V3_OFF_FLAGS] = 0x02;
    assert(mesh_v3_frame_parse(v3bad, v3n, &vg) == MESH_V3_ERR_FLAGS);
    memcpy(v3bad, v3f, v3n); v3bad[MESH_V3_OFF_ORIGIN_NODE] = 0; v3bad[MESH_V3_OFF_ORIGIN_NODE + 1] = 0;
    assert(mesh_v3_frame_parse(v3bad, v3n, &vg) == MESH_V3_ERR_NODE);
    memcpy(v3bad, v3f, v3n); v3bad[MESH_V3_OFF_REMAINING_HOPS] = 5;
    assert(mesh_v3_frame_parse(v3bad, v3n, &vg) == MESH_V3_ERR_HOPS);
    memcpy(v3bad, v3f, v3n); v3bad[MESH_V3_OFF_REMAINING_HOPS] = 0;
    assert(mesh_v3_frame_parse(v3bad, v3n, &vg) == MESH_V3_ERR_HOPS);
    memcpy(v3bad, v3f, v3n); v3bad[MESH_V3_OFF_ORIGIN_HOP_LIMIT] = 0;
    assert(mesh_v3_frame_parse(v3bad, v3n, &vg) == MESH_V3_ERR_HOPS);
    memcpy(v3bad, v3f, v3n); v3bad[MESH_V3_OFF_PAYLOAD_LENGTH] = 210;
    assert(mesh_v3_frame_parse(v3bad, v3n, &vg) == MESH_V3_ERR_PAYLOAD);
    memcpy(v3bad, v3f, v3n); v3bad[MESH_V3_OFF_PAYLOAD_LENGTH] = 13;
    assert(mesh_v3_frame_parse(v3bad, v3n, &vg) == MESH_V3_ERR_LENGTH);
    memcpy(v3bad, v3f, v3n); v3bad[MESH_V3_OFF_PAYLOAD] = 0;
    assert(mesh_v3_frame_parse(v3bad, v3n, &vg) == MESH_V3_ERR_PAYLOAD);
    memcpy(v3bad, v3f, v3n); v3bad[MESH_V3_OFF_PAYLOAD + 6] = 99;
    assert(mesh_v3_frame_parse(v3bad, v3n, &vg) == MESH_V3_ERR_PAYLOAD);
    vf.flags = 0x02; assert(!mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n));
    vf.flags = MESH_V3_FLAG_BROADCAST;
    vf.origin_node = 0; assert(!mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n));
    vf.origin_node = 1;
    vf.tx_node = 10000; assert(!mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n));
    vf.tx_node = 42;
    vf.origin_hop_limit = 5; assert(!mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n));
    vf.origin_hop_limit = MESH_V3_MAX_HOP_LIMIT;
    vf.remaining_hops = 0; assert(!mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n));
    vf.remaining_hops = MESH_V3_MAX_HOP_LIMIT;
    vf.type = MESH_TYPE_ACK; assert(!mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n));
    vf.flags = 0; vf.destination_node = 42;
    memcpy(vf.payload, v3ack, MESH_V3_ACK_PAYLOAD_SIZE); vf.payload_length = MESH_V3_ACK_PAYLOAD_SIZE;
    assert(mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n) &&
           v3n == MESH_V3_FRAME_SIZE(MESH_V3_ACK_PAYLOAD_SIZE));
    assert(mesh_v3_frame_parse(v3f, v3n, &vg) == MESH_V3_OK && vg.type == MESH_TYPE_ACK &&
           vg.payload_length == MESH_V3_ACK_PAYLOAD_SIZE);
    vf.type = MESH_TYPE_HELLO; vf.payload_length = 0;
    vf.flags = MESH_V3_FLAG_BROADCAST; vf.destination_node = 0;
    assert(mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n) && v3n == 48);
    assert(!mesh_v3_frame_serialize(&vf, v3f, v3n - 1, &v3n));
    assert(mesh_v3_frame_parse(v3f, v3n, &vg) == MESH_V3_OK && vg.type == MESH_TYPE_HELLO &&
           vg.payload_length == 0);
    /* A route request is an empty-payload broadcast; payload bytes are refused. */
    vf.type = MESH_TYPE_ROUTE_REQ; vf.flags = MESH_V3_FLAG_BROADCAST; vf.destination_node = 0;
    vf.payload_length = 0;
    assert(mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n));
    assert(mesh_v3_frame_parse(v3f, v3n, &vg) == MESH_V3_OK && vg.type == MESH_TYPE_ROUTE_REQ &&
           vg.payload_length == 0);
    vf.payload_length = 1;
    assert(!mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n));
    vf.type = MESH_TYPE_DATA;
    assert(mesh_v3_payload_encode(v3_name20, v3_text120, vf.payload, sizeof(vf.payload), &v3plen) &&
           v3plen == 144);
    vf.payload_length = (uint8_t)v3plen;
    assert(mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n) && v3n == 192);
    assert(mesh_v3_frame_parse(v3f, v3n, &vg) == MESH_V3_OK && vg.payload_length == 144);
    /* Unicast: destination_node set, broadcast flag clear. */
    vf.flags = 0; vf.destination_node = 321;
    assert(mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n));
    assert(v3f[MESH_V3_OFF_DESTINATION] == 0x41 && v3f[MESH_V3_OFF_DESTINATION + 1] == 0x01);
    assert(mesh_v3_frame_parse(v3f, v3n, &vg) == MESH_V3_OK && vg.destination_node == 321 &&
           vg.flags == 0);
    memcpy(v3bad, v3f, v3n); v3bad[MESH_V3_OFF_DESTINATION] = 0; v3bad[MESH_V3_OFF_DESTINATION + 1] = 0;
    assert(mesh_v3_frame_parse(v3bad, v3n, &vg) == MESH_V3_ERR_FLAGS);
    memcpy(v3bad, v3f, v3n); v3bad[MESH_V3_OFF_DESTINATION] = 0x10; v3bad[MESH_V3_OFF_DESTINATION + 1] = 0x27;
    assert(mesh_v3_frame_parse(v3bad, v3n, &vg) == MESH_V3_ERR_NODE);
    vf.destination_node = 0; assert(!mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n));
    vf.flags = MESH_V3_FLAG_BROADCAST; vf.destination_node = 5;
    assert(!mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n));
    vf.destination_node = 0; vf.type = MESH_TYPE_ACK;
    assert(!mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n));
    vf.type = MESH_TYPE_DATA; vf.destination_node = 10000;
    assert(!mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n));

    /* Recipient addressing adds an optional tail, so payloads from a node that
     * predates it still decode. */
    uint8_t pl[MESH_V3_MAX_PAYLOAD]; size_t pn = 0; mesh_data_view_t dv;
    assert(mesh_v3_payload_encode_to("Mesh", "hello", "alice", pl, sizeof pl, &pn));
    assert(mesh_v3_payload_decode(pl, pn, &dv) && dv.to_length == 5 && !memcmp(dv.to, "alice", 5));
    assert(mesh_v3_payload_encode_to("Mesh", "hello", NULL, pl, sizeof pl, &pn));
    assert(mesh_v3_payload_decode(pl, pn, &dv) && dv.to == NULL && dv.to_length == 0);
    assert(mesh_v3_payload_encode_to("Mesh", "hello", "01234567890123456789023", pl, sizeof pl, &pn));
    assert(!mesh_v3_payload_encode_to("Mesh", "hello", "012345678901234567890234", pl, sizeof pl, &pn));

    /* Only signed records exist: an unsigned claim could never be pinned. */
    mesh_identity_view_t iv;
    const uint8_t unsigned_record[7] = { 0, 5, 'a', 'l', 'i', 'c', 'e' };
    assert(!mesh_v3_identity_decode(unsigned_record, sizeof unsigned_record, &iv));

    /* A signed record binds node, account, issue time, public key and signature;
     * the signed bytes cover all of them, so none can be swapped alone. */
    uint8_t pub[MESH_IDENTITY_PUBKEY_SIZE], sig[MESH_IDENTITY_SIGNATURE_SIZE];
    for (unsigned i = 0; i < sizeof pub; ++i) { pub[i] = (uint8_t)(i + 1); sig[i] = (uint8_t)(200 - i); }
    assert(mesh_v3_identity_encode_signed(1234, "alice", 0xA1B2C3D4u, pub, sig, pl, sizeof pl, &pn));
    assert(mesh_v3_identity_decode(pl, pn, &iv));
    assert(iv.node == 1234 && iv.issued == 0xA1B2C3D4u && iv.user_length == 5 &&
           !memcmp(iv.user, "alice", 5));
    assert(iv.pubkey && !memcmp(iv.pubkey, pub, sizeof pub));
    assert(iv.signature && !memcmp(iv.signature, sig, sizeof sig));
    assert(!mesh_v3_identity_decode(pl, pn - 1, &iv));
    assert(!mesh_v3_identity_encode_signed(0, "alice", 1, pub, sig, pl, sizeof pl, &pn));
    assert(!mesh_v3_identity_encode_signed(1234, "", 1, pub, sig, pl, sizeof pl, &pn));
    uint8_t signed_bytes[64]; size_t sbn = 0;
    assert(mesh_identity_signed_bytes(1234, "alice", 5, 7, signed_bytes, sizeof signed_bytes, &sbn));
    assert(sbn == strlen(MESH_IDENTITY_DOMAIN) + 2 + 1 + 5 + 4 &&
           !memcmp(signed_bytes, MESH_IDENTITY_DOMAIN, strlen(MESH_IDENTITY_DOMAIN)));
    assert(!mesh_identity_signed_bytes(1234, "alice", 5, 7, signed_bytes, 8, &sbn));

    /* A sealed DM replaces the readable fields with marker, nonce and ciphertext,
     * and a DATA frame carrying it still serialises and parses. */
    uint8_t sealed_dm[MESH_V3_MAX_PAYLOAD], snonce[MESH_V3_NONCE_SIZE], body[40];
    size_t sdn = 0, dsl = 0;
    for (unsigned i = 0; i < sizeof snonce; ++i) snonce[i] = (uint8_t)(i + 5);
    for (unsigned i = 0; i < sizeof body; ++i) body[i] = (uint8_t)(255 - i);
    assert(mesh_v3_sealed_dm_encode(snonce, body, sizeof body, sealed_dm, sizeof sealed_dm, &sdn, 0));
    const uint8_t *dn = NULL, *ds = NULL;
    assert(mesh_v3_sealed_dm_decode(sealed_dm, sdn, &dn, &ds, &dsl, 0));
    assert(dn && !memcmp(dn, snonce, sizeof snonce) && dsl == sizeof body && !memcmp(ds, body, dsl));
    assert(!mesh_v3_sealed_dm_decode(sealed_dm, MESH_DM_SEALED_MIN - 1, &dn, &ds, &dsl, 0));
    sealed_dm[0] = 0;
    assert(!mesh_v3_sealed_dm_decode(sealed_dm, sdn, &dn, &ds, &dsl, 0));
    sealed_dm[0] = MESH_DM_SEALED;
    mesh_v3_frame_t sf = { .type = MESH_TYPE_DATA, .destination_node = 1234, .origin_node = 1,
        .tx_node = 1, .origin_hop_limit = 2, .remaining_hops = 2, .origin_seq = 1,
        .nonce_prefix = 1, .nonce_counter = 1, .payload_length = (uint8_t)sdn };
    memset(sf.payload, 0, sizeof sf.payload);
    memcpy(sf.payload, sealed_dm, sdn);
    uint8_t sframe[300]; size_t sframe_len = 0;
    assert(mesh_v3_frame_serialize(&sf, sframe, sizeof sframe, &sframe_len));
    assert(mesh_v3_frame_parse(sframe, sframe_len, &vg) == MESH_V3_OK);
    assert(!mesh_v3_identity_decode(pl, pn, NULL) && !mesh_v3_identity_decode(NULL, pn, &iv));

    /* "user@node" splits into the node and the account; bare ids have no user. */
    char rnode[MESH_NODE_ID_LEN + 1], ruser[MESH_V3_MAX_TO_BYTES + 1];
    assert(mesh_recipient_split("alice@1234", rnode, ruser) && !strcmp(rnode, "1234") && !strcmp(ruser, "alice"));
    assert(mesh_recipient_split("1234", rnode, ruser) && !strcmp(rnode, "1234") && !ruser[0]);
    assert(mesh_recipient_split("*", rnode, ruser) && !strcmp(rnode, "*") && !ruser[0]);
    assert(!mesh_recipient_split("alice@", rnode, ruser));
    assert(!mesh_recipient_split("@1234", rnode, ruser));
    assert(!mesh_recipient_split("alice@abc", rnode, ruser));
    assert(!mesh_recipient_split("alice@0", rnode, ruser));
    assert(!mesh_recipient_split("10000", rnode, ruser));
    assert(!mesh_recipient_split(NULL, rnode, ruser));

    /* Nonce prefixes are derived from the node id: the id occupies the low
     * half, so two nodes cannot share one. */
    for (uint16_t id = 1; id < 10000; ++id)
        assert(mesh_nonce_prefix(id) == (0x4D520000u | id));
    assert(mesh_nonce_prefix(1234) != mesh_nonce_prefix(1235));
    assert(mesh_nonce_prefix(0xFFFF) == 0x4D52FFFFu);

    /* A frame carrying our identity under our prefix from another radio is a
     * collision; a relayed copy of our own frame is not (relay re-seals). */
    mesh_v3_frame_t idf = { .type = MESH_TYPE_DATA, .origin_node = 1234, .tx_node = 1234,
                            .nonce_prefix = mesh_nonce_prefix(1234) };
    assert(!mesh_nonce_conflict(&idf, 1234, mesh_nonce_prefix(1234)));   /* our own send */
    idf.tx_node = 5678; idf.nonce_prefix = mesh_nonce_prefix(5678);
    assert(!mesh_nonce_conflict(&idf, 1234, mesh_nonce_prefix(1234)));   /* our frame, relayed */
    idf.nonce_prefix = mesh_nonce_prefix(1234);
    assert(mesh_nonce_conflict(&idf, 1234, mesh_nonce_prefix(1234)));    /* id reused */
    assert(!mesh_nonce_conflict(&idf, 4321, mesh_nonce_prefix(4321)));   /* not our identity */
    assert(!mesh_nonce_conflict(NULL, 1234, mesh_nonce_prefix(1234)));

    /* Reserved nicknames are rejected whatever the case. */
    assert(mesh_name_reserved("admin", 5) && mesh_name_reserved("ADMIN", 5) && mesh_name_reserved("AdMiN", 5));
    assert(mesh_name_reserved("administrator", 13) && mesh_name_reserved("System", 6));
    assert(mesh_name_reserved("MESHROOM", 8) && mesh_name_reserved("moderator", 9));
    assert(!mesh_name_reserved("admin2", 6) && !mesh_name_reserved("administrator ", 14));
    assert(!mesh_name_reserved("buffy", 5) && !mesh_name_reserved("", 0) && !mesh_name_reserved(NULL, 0));
    return 0;
}
