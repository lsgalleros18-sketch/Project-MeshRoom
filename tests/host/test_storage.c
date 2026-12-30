#include "mesh_storage.h"
#include "mesh_protocol.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    assert(mesh_storage_reset_entry_valid("msg_00000001.jsonl"));
    assert(!mesh_storage_reset_entry_valid("."));
    assert(!mesh_storage_reset_entry_valid(".."));
    assert(!mesh_storage_reset_entry_valid("../outside"));
    assert(!mesh_storage_reset_entry_valid("..\\outside"));
    assert(mesh_storage_crc32((const uint8_t *)"123456789",9)==0xCBF43926U);
    mesh_storage_message_t in={.msg_id=71};
    strcpy(in.source,"12");strcpy(in.destination,"*");strcpy(in.kind,"broadcast");
    strcpy(in.direction,"incoming");strcpy(in.status,"Received");strcpy(in.name,"Mēsh");
    strcpy(in.text,"line 1\n\"quoted\" ☃");
    char line[MESH_STORAGE_RECORD_MAX];size_t length=0;uint32_t boot=0,seq=0;uint64_t t_us=0;
    assert(mesh_storage_serialize(&in,0x12345678,9,987654,line,sizeof(line),&length));
    mesh_storage_message_t out;
    assert(mesh_storage_parse(line,length,&out,&boot,&seq,&t_us));
    assert(boot==0x12345678&&seq==9&&t_us==987654&&out.msg_id==71);
    assert(!strcmp(out.name,in.name)&&!strcmp(out.text,in.text));
    line[10]^=1;assert(!mesh_storage_parse(line,length,&out,NULL,NULL,NULL));
    assert(!mesh_storage_parse(line,length-1,&out,NULL,NULL,NULL));
    strcpy(in.source,"0001");assert(!mesh_storage_serialize(&in,1,1,1,line,sizeof(line),&length));

    strcpy(in.source,"12");strcpy(in.name,"Mesh");strcpy(in.text,"");
    memset(in.text,'x',mesh_max_message_bytes(strlen(in.name)));
    in.text[mesh_max_message_bytes(strlen(in.name))]=0;
    assert(mesh_storage_serialize(&in,2,3,4,line,sizeof(line),&length));
    assert(length<=MESH_STORAGE_RECORD_MAX&&line[length-1]=='\n');
    assert(mesh_storage_parse(line,length,&out,NULL,NULL,NULL));

    /* A recipient is stored when there is one, and a record written before
     * recipient addressing existed still parses (the field is optional). */
    strcpy(in.recipient,"alice");
    assert(mesh_storage_serialize(&in,2,3,4,line,sizeof(line),&length));
    assert(mesh_storage_parse(line,length,&out,NULL,NULL,NULL)&&!strcmp(out.recipient,"alice"));
    /* Sender and owner survive a reboot, so recovered DMs stay private. */
    strcpy(in.recipient,"bob");strcpy(in.sender,"alice");strcpy(in.owner,"alice");
    in.direction[0]=0;strcpy(in.direction,"outgoing");
    assert(mesh_storage_serialize(&in,2,3,4,line,sizeof(line),&length));
    assert(mesh_storage_parse(line,length,&out,NULL,NULL,NULL)&&
           !strcmp(out.recipient,"bob")&&!strcmp(out.sender,"alice")&&!strcmp(out.owner,"alice"));
    assert(mesh_message_visible("alice",false,true,out.owner,out.recipient));
    assert(!mesh_message_visible("bob",false,true,out.owner,out.recipient));
    assert(!mesh_message_visible("admin",false,true,out.owner,out.recipient));
    strcpy(in.sender,"");strcpy(in.owner,"");in.direction[0]=0;strcpy(in.direction,"incoming");
    strcpy(in.recipient,"alice");
    assert(mesh_storage_serialize(&in,2,3,4,line,sizeof(line),&length));
    char *field=strstr(line,",\"to\":");assert(field);
    char *close=strchr(field,'}');assert(close);
    size_t head=(size_t)(field-line),tail=length-head-(size_t)(close-field);
    memmove(field,close,tail);length=head+tail;
    uint32_t legacy_crc=mesh_storage_crc32((const uint8_t *)line+9,length-10);
    char crc_hex[9];snprintf(crc_hex,sizeof crc_hex,"%08X",(unsigned)legacy_crc);memcpy(line,crc_hex,8);
    assert(mesh_storage_parse(line,length,&out,NULL,NULL,NULL)&&!out.recipient[0]);
    strcpy(in.recipient,"");

    strcpy(in.text,"ok");assert(mesh_storage_serialize(&in,2,3,4,line,sizeof(line),&length));
    char *version=strstr(line,"\"v\":1");assert(version);version[4]='2';
    uint32_t crc=mesh_storage_crc32((const uint8_t *)line+9,length-10);
    snprintf(line,9,"%08X",(unsigned)crc);
    assert(!mesh_storage_parse(line,length,&out,NULL,NULL,NULL));
    return 0;
}
