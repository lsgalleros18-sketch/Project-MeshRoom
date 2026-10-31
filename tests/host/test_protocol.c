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
    return 0;
}
