#include "mesh_storage.h"
#include "mesh_protocol.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
static bool appendf(char *out,size_t cap,size_t *used,const char *fmt,...){if(*used>=cap)return false;va_list ap;va_start(ap,fmt);int n=vsnprintf(out+*used,cap-*used,fmt,ap);va_end(ap);if(n<0||(size_t)n>=cap-*used)return false;*used+=(size_t)n;return true;}
static bool append_json_string(char *out,size_t cap,size_t *used,const char *s){if(!s||!appendf(out,cap,used,"\""))return false;for(const unsigned char *p=(const unsigned char *)s;*p;++p){if(*p=='"'||*p=='\\'){if(!appendf(out,cap,used,"\\%c",*p))return false;}else if(*p<0x20){if(!appendf(out,cap,used,"\\u%04x",(unsigned)*p))return false;}else if(!appendf(out,cap,used,"%c",*p))return false;}return appendf(out,cap,used,"\"");}
static size_t bounded_length(const char *s,size_t cap){size_t n=0;while(n<cap&&s[n])++n;return n;}
bool mesh_storage_reset_entry_valid(const char *name)
{
    if(!name||!name[0]||!strcmp(name,".")||!strcmp(name,".."))return false;
    for(;*name;++name)if(*name=='/'||*name=='\\')return false;
    return true;
}
uint32_t mesh_storage_crc32(const uint8_t *data, size_t length)
{
    uint32_t crc = 0xFFFFFFFFU;
    if (!data && length) return 0;
    for (size_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
    return ~crc;
}

bool mesh_storage_serialize(const mesh_storage_message_t *e, uint32_t boot_id,
                            uint32_t seq, uint64_t t_us, char *out, size_t cap,
                            size_t *out_length)
{
    if (!e || !out || !out_length || cap < 12) return false;
    size_t source_len=bounded_length(e->source,sizeof(e->source)),dest_len=bounded_length(e->destination,sizeof(e->destination));
    size_t kind_len=bounded_length(e->kind,sizeof(e->kind)),dir_len=bounded_length(e->direction,sizeof(e->direction));
    size_t status_len=bounded_length(e->status,sizeof(e->status)),name_len=bounded_length(e->name,sizeof(e->name)),text_len=bounded_length(e->text,sizeof(e->text));
    size_t to_len=bounded_length(e->recipient,sizeof(e->recipient));
    size_t from_len=bounded_length(e->sender,sizeof(e->sender)),owner_len=bounded_length(e->owner,sizeof(e->owner));
    bool status_ok=!strcmp(e->status,"Sending")||!strcmp(e->status,"Sent, awaiting confirmation")||
        !strcmp(e->status,"Sent")||!strcmp(e->status,"Delivered")||!strcmp(e->status,"Failed")||!strcmp(e->status,"Received");
    if (source_len==sizeof(e->source)||dest_len==sizeof(e->destination)||kind_len==sizeof(e->kind)||dir_len==sizeof(e->direction)||
        status_len==sizeof(e->status)||name_len==sizeof(e->name)||text_len==sizeof(e->text)||!e->name[0]||!e->text[0]||
        !e->msg_id||mesh_node_id_is_broadcast(e->source)||!mesh_node_id_valid(e->source) || !mesh_node_id_valid(e->destination) ||
        (strcmp(e->kind, "private") && strcmp(e->kind, "broadcast")) ||
        ((!strcmp(e->destination,MESH_BROADCAST_ID))!=(!strcmp(e->kind,"broadcast"))) ||
        (strcmp(e->direction, "outgoing") && strcmp(e->direction, "incoming")) ||
        !status_ok || name_len>MESH_MAX_NAME_BYTES||text_len>mesh_max_message_bytes(name_len)||
        !mesh_utf8_valid((const uint8_t *)e->name, name_len, false) ||
        to_len==sizeof(e->recipient)||to_len>MESH_V3_MAX_TO_BYTES||
        (to_len&&!mesh_utf8_valid((const uint8_t *)e->recipient,to_len,false))||
        from_len==sizeof(e->sender)||from_len>MESH_V3_MAX_TO_BYTES||
        (from_len&&!mesh_utf8_valid((const uint8_t *)e->sender,from_len,false))||
        owner_len==sizeof(e->owner)||owner_len>MESH_V3_MAX_TO_BYTES||
        (owner_len&&!mesh_utf8_valid((const uint8_t *)e->owner,owner_len,false))||
        !mesh_utf8_valid((const uint8_t *)e->text, text_len, true)) return false;
    char json[MESH_STORAGE_RECORD_MAX]; size_t used = 0;
    if (!appendf(json, sizeof(json), &used,
                 "{\"v\":1,\"boot_id\":%u,\"seq\":%u,\"t_us\":%llu,\"type\":\"message\",\"msg_id\":%u,\"src\":",
                 (unsigned)boot_id, (unsigned)seq, (unsigned long long)t_us, (unsigned)e->msg_id) ||
        !append_json_string(json, sizeof(json), &used, e->source) || !appendf(json, sizeof(json), &used, ",\"dst\":") ||
        !append_json_string(json, sizeof(json), &used, e->destination) || !appendf(json, sizeof(json), &used, ",\"kind\":") ||
        !append_json_string(json, sizeof(json), &used, e->kind) || !appendf(json, sizeof(json), &used, ",\"dir\":") ||
        !append_json_string(json, sizeof(json), &used, e->direction) || !appendf(json, sizeof(json), &used, ",\"status\":") ||
        !append_json_string(json, sizeof(json), &used, e->status) || !appendf(json, sizeof(json), &used, ",\"name\":") ||
        !append_json_string(json, sizeof(json), &used, e->name) || !appendf(json, sizeof(json), &used, ",\"text\":") ||
        !append_json_string(json, sizeof(json), &used, e->text) ||
        (to_len && (!appendf(json, sizeof(json), &used, ",\"to\":") ||
                    !append_json_string(json, sizeof(json), &used, e->recipient))) ||
        (from_len && (!appendf(json, sizeof(json), &used, ",\"from\":") ||
                      !append_json_string(json, sizeof(json), &used, e->sender))) ||
        (owner_len && (!appendf(json, sizeof(json), &used, ",\"owner\":") ||
                       !append_json_string(json, sizeof(json), &used, e->owner))) ||
        !appendf(json, sizeof(json), &used, "}")) return false;
    if (used + 10 > cap || used + 10 > MESH_STORAGE_RECORD_MAX) return false;
    uint32_t crc = mesh_storage_crc32((const uint8_t *)json, used);
    int n = snprintf(out, cap, "%08X %s\n", (unsigned)crc, json);
    if (n < 0 || (size_t)n >= cap || (size_t)n > MESH_STORAGE_RECORD_MAX) return false;
    *out_length = (size_t)n;
    return true;
}

static bool expect_text(const char **p,const char *end,const char *text)
{
    size_t n=strlen(text);if((size_t)(end-*p)<n||memcmp(*p,text,n))return false;*p+=n;return true;
}

static bool read_number(const char **p,const char *end,uint64_t *value)
{
    if(*p>=end||**p<'0'||**p>'9')return false;
    uint64_t n=0;
    do{unsigned digit=(unsigned)(**p-'0');if(n>(UINT64_MAX-digit)/10U)return false;n=n*10U+digit;++*p;}while(*p<end&&**p>='0'&&**p<='9');
    *value=n;return true;
}

static bool read_hex4(const char **p,const char *end,uint32_t *v)
{
    if((size_t)(end-*p)<4)return false;
    uint32_t n=0;
    for(unsigned i=0;i<4;++i){char c=(*p)[i];unsigned d=c>='0'&&c<='9'?(unsigned)(c-'0'):c>='a'&&c<='f'?(unsigned)(c-'a'+10):c>='A'&&c<='F'?(unsigned)(c-'A'+10):16U;if(d>15)return false;n=(n<<4)|d;}
    *p+=4;*v=n;return true;
}

static bool put_utf8(char *out,size_t cap,size_t *used,uint32_t cp)
{
    size_t n=cp<0x80?1:cp<0x800?2:cp<0x10000?3:4;if(*used+n>=cap)return false;
    if(n==1)out[(*used)++]=(char)cp;
    else if(n==2){out[(*used)++]=(char)(0xC0|(cp>>6));out[(*used)++]=(char)(0x80|(cp&63));}
    else if(n==3){out[(*used)++]=(char)(0xE0|(cp>>12));out[(*used)++]=(char)(0x80|((cp>>6)&63));out[(*used)++]=(char)(0x80|(cp&63));}
    else{out[(*used)++]=(char)(0xF0|(cp>>18));out[(*used)++]=(char)(0x80|((cp>>12)&63));out[(*used)++]=(char)(0x80|((cp>>6)&63));out[(*used)++]=(char)(0x80|(cp&63));}
    return true;
}

static bool read_json_string(const char **p,const char *end,char *out,size_t cap);

/* Records written before recipient addressing exist have no "to" field. */
static bool read_optional_to(const char **p,const char *end,char *out,size_t cap)
{
    if(!out||cap<1)return false;
    out[0]=0;
    if((size_t)(end-*p)>=6&&memcmp(*p,",\"to\":",6)==0){*p+=6;return read_json_string(p,end,out,cap);}
    return true;
}
static bool read_optional_log_field(const char **p,const char *end,const char *key,char *out,size_t cap)
{
    if(!out||cap<1)return false;
    out[0]=0;
    size_t k=strlen(key);
    if((size_t)(end-*p)>=k&&memcmp(*p,key,k)==0){*p+=k;return read_json_string(p,end,out,cap);}
    return true;
}

static bool read_json_string(const char **p,const char *end,char *out,size_t cap)
{
    if(*p>=end||*(*p)++!='"')return false;
    size_t used=0;
    while(*p<end&&**p!='"'){
        uint32_t cp=(uint8_t)*(*p)++;bool escaped=cp=='\\';
        if(escaped){
            if(*p>=end)return false;
            char c=*(*p)++;
            if(c=='"'||c=='\\'||c=='/')cp=(uint8_t)c;
            else if(c=='b')cp='\b';else if(c=='f')cp='\f';else if(c=='n')cp='\n';else if(c=='r')cp='\r';else if(c=='t')cp='\t';
            else if(c=='u'){if(!read_hex4(p,end,&cp))return false;if(cp>=0xD800&&cp<=0xDBFF){uint32_t low;if((size_t)(end-*p)<6||(*p)[0]!='\\'||(*p)[1]!='u')return false;*p+=2;if(!read_hex4(p,end,&low)||low<0xDC00||low>0xDFFF)return false;cp=0x10000+((cp-0xD800)<<10)+(low-0xDC00);}else if(cp>=0xDC00&&cp<=0xDFFF)return false;}
            else return false;
        } else if(cp<0x20)return false;
        if(!escaped&&cp>=0x80){if(used+1>=cap)return false;out[used++]=(char)cp;}
        else if(!put_utf8(out,cap,&used,cp))return false;
    }
    if(*p>=end||*(*p)++!='"')return false;
    out[used]=0;return true;
}

bool mesh_storage_parse(const char *line,size_t length,mesh_storage_message_t *out,uint32_t *boot,uint32_t *seq,uint64_t *time_us)
{
    if(!line||!out||length<12||length>MESH_STORAGE_RECORD_MAX||line[8]!=' '||line[length-1]!='\n')return false;
    uint32_t expected=0;for(size_t i=0;i<8;++i){char c=line[i];unsigned d=c>='0'&&c<='9'?(unsigned)(c-'0'):c>='a'&&c<='f'?(unsigned)(c-'a'+10):c>='A'&&c<='F'?(unsigned)(c-'A'+10):16U;if(d>15)return false;expected=(expected<<4)|d;}
    size_t json_len=length-10;if(mesh_storage_crc32((const uint8_t *)line+9,json_len)!=expected)return false;
    const char *p=line+9,*end=p+json_len;uint64_t v,b,s,t,id;
    mesh_storage_message_t e={0};
    if(!expect_text(&p,end,"{\"v\":" )||!read_number(&p,end,&v)||v!=1||!expect_text(&p,end,",\"boot_id\":" )||!read_number(&p,end,&b)||b>UINT32_MAX||!expect_text(&p,end,",\"seq\":" )||!read_number(&p,end,&s)||s>UINT32_MAX||!expect_text(&p,end,",\"t_us\":" )||!read_number(&p,end,&t)||!expect_text(&p,end,",\"type\":\"message\",\"msg_id\":" )||!read_number(&p,end,&id)||id>UINT32_MAX||!expect_text(&p,end,",\"src\":" )||!read_json_string(&p,end,e.source,sizeof(e.source))||!expect_text(&p,end,",\"dst\":" )||!read_json_string(&p,end,e.destination,sizeof(e.destination))||!expect_text(&p,end,",\"kind\":" )||!read_json_string(&p,end,e.kind,sizeof(e.kind))||!expect_text(&p,end,",\"dir\":" )||!read_json_string(&p,end,e.direction,sizeof(e.direction))||!expect_text(&p,end,",\"status\":" )||!read_json_string(&p,end,e.status,sizeof(e.status))||!expect_text(&p,end,",\"name\":" )||!read_json_string(&p,end,e.name,sizeof(e.name))||!expect_text(&p,end,",\"text\":" )||!read_json_string(&p,end,e.text,sizeof(e.text))||!read_optional_to(&p,end,e.recipient,sizeof(e.recipient))||!read_optional_log_field(&p,end,",\"from\":",e.sender,sizeof(e.sender))||!read_optional_log_field(&p,end,",\"owner\":",e.owner,sizeof(e.owner))||!expect_text(&p,end,"}" )||p!=end)return false;
    e.msg_id=(uint32_t)id;e.record_boot_id=(uint32_t)b;
    char check[MESH_STORAGE_RECORD_MAX];size_t check_len;
    if(!mesh_storage_serialize(&e,(uint32_t)b,(uint32_t)s,t,check,sizeof(check),&check_len)||check_len!=length||memcmp(check,line,length))return false;
    *out=e;if(boot)*boot=(uint32_t)b;if(seq)*seq=(uint32_t)s;if(time_us)*time_us=t;return true;
}

