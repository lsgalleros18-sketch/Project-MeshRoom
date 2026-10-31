#include "mesh_dns.h"
#include <stdbool.h>
#include <string.h>

#define DNS_HEADER_SIZE 12
#define DNS_MAX_PACKET 512

static uint16_t read_u16(const uint8_t *p){return (uint16_t)((uint16_t)p[0]<<8|p[1]);}
static void write_u16(uint8_t *p,uint16_t v){p[0]=(uint8_t)(v>>8);p[1]=(uint8_t)v;}

size_t mesh_dns_response(const uint8_t *q,size_t qlen,uint8_t *out,size_t cap,const uint8_t ip[4])
{
    if(!q||!out||!ip||qlen<DNS_HEADER_SIZE||qlen>DNS_MAX_PACKET||cap<DNS_HEADER_SIZE)return 0;
    uint16_t flags=read_u16(q+2);
    if((flags&0x8000)||(flags&0x7800)||(flags&0x0240)||read_u16(q+4)!=1||read_u16(q+6)||read_u16(q+8)||read_u16(q+10))return 0;
    size_t p=DNS_HEADER_SIZE,total_name=0;
    for(;;){
        if(p>=qlen)return 0;
        uint8_t n=q[p++];
        if((n&0xC0)||n>63)return 0;
        if(!n)break;
        if(p+n>qlen||total_name+(size_t)n+1>255)return 0;
        total_name+=(size_t)n+1;p+=n;
    }
    if(qlen-p<4)return 0;
    uint16_t type=read_u16(q+p),class_=read_u16(q+p+2);p+=4;
    if(p!=qlen||class_!=1)return 0;
    bool answer=type==1;
    size_t needed=p+(answer?16:0);
    if(needed>cap||needed>DNS_MAX_PACKET)return 0;
    memcpy(out,q,p);write_u16(out+2,(uint16_t)(0x8000|0x0080|(flags&0x0100)));
    write_u16(out+4,1);write_u16(out+6,answer?1:0);write_u16(out+8,0);write_u16(out+10,0);
    if(!answer)return p;
    static const uint8_t record_prefix[]={0xC0,0x0C,0,1,0,1,0,0,0,60,0,4};
    memcpy(out+p,record_prefix,sizeof(record_prefix));memcpy(out+p+sizeof(record_prefix),ip,4);
    return needed;
}
