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
    assert(mesh_v3_payload_encode("Lloyd", "hello", v3p, sizeof(v3p), &v3plen) && v3plen == 12);
    assert(mesh_v3_payload_decode(v3p, v3plen, &view) && view.name_length == 5 && view.text_length == 5);
    assert(!mesh_v3_payload_encode("", "hello", v3p, sizeof(v3p), &v3plen));
    assert(!mesh_v3_payload_encode("Lloyd", "", v3p, sizeof(v3p), &v3plen));
    assert(!mesh_v3_payload_encode(v3_name21, "hello", v3p, sizeof(v3p), &v3plen));
    assert(mesh_v3_payload_encode(v3_name20, "x", v3p, sizeof(v3p), &v3plen) && v3plen == 23);
    assert(mesh_v3_payload_encode("A", v3_text120, v3p, sizeof(v3p), &v3plen) && v3plen == 123);
    assert(!mesh_v3_payload_encode("A", v3_text121, v3p, sizeof(v3p), &v3plen));
    assert(!mesh_v3_payload_encode("bad\nname", "hi", v3p, sizeof(v3p), &v3plen));
    /* The display-name limit is the v3 limit, so a stored name can always be
     * sent and /api/state never reports zero deliverable bytes for it. */
    assert(mesh_v3_max_message_bytes(MESH_V3_MAX_NAME_BYTES) == MESH_V3_MAX_TEXT_BYTES);
    assert(mesh_v3_max_message_bytes(MESH_V3_MAX_NAME_BYTES + 1) == 0);
    assert(mesh_v3_max_message_bytes(0) == 0);
    assert(mesh_v3_payload_encode(v3_name20, v3_text120, v3p, sizeof(v3p), &v3plen) && v3plen == 142);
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
    mesh_v3_frame_t vf = {0}, vg;
    uint8_t v3f[MESH_V3_MAX_FRAME], v3bad[MESH_V3_MAX_FRAME]; size_t v3n = 0;
    assert(mesh_v3_payload_encode("Lloyd", "hello", vf.payload, sizeof(vf.payload), &v3plen));
    vf.type = MESH_TYPE_DATA; vf.flags = MESH_V3_FLAG_BROADCAST;
    vf.origin_node = 1; vf.origin_seq = 7;
    vf.origin_hop_limit = MESH_V3_MAX_HOP_LIMIT; vf.remaining_hops = MESH_V3_MAX_HOP_LIMIT;
    vf.tx_node = 42; vf.nonce_prefix = 0x11223344; vf.nonce_counter = 9;
    vf.payload_length = (uint8_t)v3plen; vf.tag[0] = 0xA5; vf.tag[15] = 0x5A;
    assert(mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n));
    assert(v3n == MESH_V3_FRAME_SIZE(12) && v3n == 60);
    assert(v3f[MESH_V3_OFF_VERSION] == MESH_V3_VERSION && v3f[MESH_V3_OFF_TYPE] == MESH_TYPE_DATA &&
           v3f[MESH_V3_OFF_FLAGS] == MESH_V3_FLAG_BROADCAST);
    assert(v3f[MESH_V3_OFF_DESTINATION] == 0 && v3f[MESH_V3_OFF_DESTINATION + 1] == 0);
    assert(v3f[MESH_V3_OFF_ORIGIN_NODE] == 1 && v3f[MESH_V3_OFF_ORIGIN_NODE + 1] == 0 &&
           v3f[MESH_V3_OFF_ORIGIN_SEQ] == 7);
    assert(v3f[MESH_V3_OFF_TX_NODE] == 42 && v3f[MESH_V3_OFF_TX_NODE + 1] == 0);
    assert(v3f[MESH_V3_OFF_NONCE_PREFIX] == 0x44 && v3f[MESH_V3_OFF_NONCE_PREFIX + 3] == 0x11);
    assert(v3f[MESH_V3_OFF_NONCE_COUNTER] == 9 && v3f[MESH_V3_OFF_NONCE_COUNTER + 1] == 0);
    assert(v3f[MESH_V3_OFF_PAYLOAD_LENGTH] == 12 && v3f[MESH_V3_OFF_TAG(12)] == 0xA5 &&
           v3f[MESH_V3_OFF_TAG(12) + 15] == 0x5A);
    assert(mesh_v3_frame_parse(v3f, v3n, &vg) == MESH_V3_OK);
    assert(vg.type == MESH_TYPE_DATA && vg.flags == MESH_V3_FLAG_BROADCAST &&
           vg.destination_node == 0 && vg.origin_node == 1 && vg.origin_seq == 7);
    assert(vg.origin_hop_limit == 4 && vg.remaining_hops == 4 && vg.tx_node == 42);
    assert(vg.nonce_prefix == 0x11223344 && vg.nonce_counter == 9 && vg.payload_length == 12);
    assert(memcmp(vg.payload, vf.payload, 12) == 0 && vg.tag[0] == 0xA5 && vg.tag[15] == 0x5A);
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
    memcpy(v3bad, v3f, v3n); v3bad[MESH_V3_OFF_PAYLOAD_LENGTH] = 11;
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
    vf.type = MESH_TYPE_DATA;
    assert(mesh_v3_payload_encode(v3_name20, v3_text120, vf.payload, sizeof(vf.payload), &v3plen) &&
           v3plen == 142);
    vf.payload_length = (uint8_t)v3plen;
    assert(mesh_v3_frame_serialize(&vf, v3f, sizeof(v3f), &v3n) && v3n == 190);
    assert(mesh_v3_frame_parse(v3f, v3n, &vg) == MESH_V3_OK && vg.payload_length == 142);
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
