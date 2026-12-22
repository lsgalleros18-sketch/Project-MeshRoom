#include "mesh_dns.h"
#include <assert.h>
#include <string.h>

int main(void)
{
    const uint8_t ip[]={192,168,4,1};
    const uint8_t query[]={0x12,0x34,0x01,0x00,0,1,0,0,0,0,0,0,3,'a','p','i',7,'e','x','a','m','p','l','e',0,0,1,0,1};
    uint8_t out[512];
    size_t n=mesh_dns_response(query,sizeof(query),out,sizeof(out),ip);
    assert(n==sizeof(query)+16&&out[0]==0x12&&out[1]==0x34&&out[7]==1);
    assert(memcmp(out+n-4,ip,4)==0);
    uint8_t bad[sizeof(query)];memcpy(bad,query,sizeof(bad));bad[5]=0;assert(!mesh_dns_response(bad,sizeof(bad),out,sizeof(out),ip));
    assert(!mesh_dns_response(query,11,out,sizeof(out),ip));
    memcpy(bad,query,sizeof(bad));bad[12]=0xC0;assert(!mesh_dns_response(bad,sizeof(bad),out,sizeof(out),ip));
    memcpy(bad,query,sizeof(bad));bad[12]=64;assert(!mesh_dns_response(bad,sizeof(bad),out,sizeof(out),ip));
    memcpy(bad,query,sizeof(bad));bad[sizeof(bad)-4]=0;bad[sizeof(bad)-3]=28;
    n=mesh_dns_response(bad,sizeof(bad),out,sizeof(out),ip);assert(n==sizeof(query)&&out[7]==0);
    assert(!mesh_dns_response(query,sizeof(query),out,16,ip));
    uint8_t oversized[513]={0};assert(!mesh_dns_response(oversized,sizeof(oversized),out,sizeof(out),ip));
    return 0;
}
