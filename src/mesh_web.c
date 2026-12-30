#include "mesh_web.h"
#include "mesh_protocol.h"
#include "mesh_manager.h"
#include "mesh_ratelimit.h"
#include "mesh_auth.h"
#include "mesh_airtime.h"
#include "mesh_dns.h"
#include "mesh_storage.h"
#include "mesh_memory.h"
#include "mesh_rtc.h"
#include "builtin_admin.h"
#include <stdio.h>
#include <strings.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include <errno.h>
#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "freertos/task.h"

extern const unsigned char web_app_gz[];
extern const size_t web_app_gz_size;
#define NVS_NS "meshroom"
#define MAX_BODY 512
#define MAX_CLIENTS 4
#define HISTORY_CAPACITY 100
#define STORE_EVENT_CAPACITY 16
#define STATUS_CAPACITY 16
static const char *TAG="mesh_web";
static httpd_handle_t s_server;
static esp_netif_t *s_ap_netif;
static SemaphoreHandle_t s_storage_lock;
static mesh_boot_state_t s_boot_state;
static char s_node_id[5], s_name[MESH_MAX_NAME_BYTES+1], s_radio[40]="Not started (setup required)";
static char s_ssid[33];
static uint8_t s_radio_version;
static uint32_t s_boot_id;
static bool s_time_from_rtc, s_time_synced;
static uint32_t s_time_epoch;
static uint64_t s_time_base_us;
static bool s_factory_reset_pending;
static char s_factory_reset_state[12]="idle";
typedef struct {bool used,visible,outgoing,broadcast,recovered,read;uint32_t id,handle,seq,origin_boot_id;uint64_t time_ms;char source[5],destination[5],name[MESH_MAX_NAME_BYTES+1],text[MESH_MAX_PAYLOAD];char status[24];char to[MESH_V3_MAX_TO_BYTES+1],owner[MESH_AUTH_NAME],from[MESH_AUTH_NAME];} history_record_t;
typedef enum {STATUS_QUEUED,STATUS_AWAITING,STATUS_SENT,STATUS_DELIVERED,STATUS_FAILED} outbound_state_t;
typedef struct {bool used,broadcast;uint32_t handle,id;outbound_state_t state;} outbound_status_t;
typedef enum {STORE_INCOMING,STORE_TX,STORE_DELIVERED} store_event_type_t;
typedef struct {store_event_type_t type;uint32_t id;bool success,awaiting_ack;char source[5],destination[5],name[MESH_MAX_NAME_BYTES+1],text[MESH_MAX_PAYLOAD];char to[MESH_V3_MAX_TO_BYTES+1],owner[MESH_AUTH_NAME],from[MESH_AUTH_NAME];} store_event_t;
static history_record_t s_history[HISTORY_CAPACITY];
static QueueHandle_t s_store_events;
static mesh_web_sender_t s_sender;
static uint32_t s_sequence;
static volatile uint32_t s_dropped_incoming,s_dropped_status,s_history_drops;
static volatile uint32_t s_last_poll_s;
static outbound_status_t s_outbound[STATUS_CAPACITY];
static uint32_t s_next_handle;
static char s_key_fingerprint[9];
static mesh_radio_settings_t s_radio_settings = { MESH_RADIO_DEFAULT_FREQ, MESH_RADIO_DEFAULT_POWER };
/* Off unless an admin turns it on: open registration lets anyone on the AP make
 * an account, which is a deliberate trade an operator has to opt into. */
static volatile bool s_registration_open = true;
static volatile unsigned s_waiting_retry;
/* The last queue write failed, so the retry count is not what a reboot sees. */
static volatile bool s_queue_persist_failed;
static volatile unsigned s_mailbox_held;
static volatile unsigned s_outbox_stale,s_outbox_stale_hours;
static bool s_read_receipts=true;
static mesh_rl_t s_ratelimit;
/* Renames get their own buckets so chat cannot spend a rename allowance and a
 * rename flood cannot silence the chat. */
static mesh_rl_t s_name_ratelimit;
static mesh_rl_t s_login_challenge_ratelimit,s_login_ratelimit;
static uint32_t peer_station(httpd_req_t *r);
static bool auth_require(httpd_req_t *r,char user[MESH_AUTH_NAME],bool *admin);
static bool auth_admin(httpd_req_t *r,char user[MESH_AUTH_NAME]);
static bool auth_cookie(httpd_req_t *r,char token[MESH_AUTH_TOKEN_CHARS+1]);
static bool auth_hex_decode(const char *hex,uint8_t *out,size_t bytes);
static portMUX_TYPE s_status_mux=portMUX_INITIALIZER_UNLOCKED;

static bool submit_history_record(const history_record_t *m)
{
    mesh_storage_message_t event={0};
    event.msg_id=m->id;snprintf(event.source,sizeof(event.source),"%s",m->source);
    snprintf(event.destination,sizeof(event.destination),"%s",m->destination);
    snprintf(event.kind,sizeof(event.kind),"%s",m->broadcast?"broadcast":"private");
    snprintf(event.direction,sizeof(event.direction),"%s",m->outgoing?"outgoing":"incoming");
    snprintf(event.status,sizeof(event.status),"%s",m->status);
    snprintf(event.name,sizeof(event.name),"%s",m->name);snprintf(event.text,sizeof(event.text),"%s",m->text);
    snprintf(event.recipient,sizeof(event.recipient),"%s",m->to);
    snprintf(event.sender,sizeof(event.sender),"%s",m->from);
    snprintf(event.owner,sizeof(event.owner),"%s",m->owner);
    return mesh_storage_submit_message_event(&event);
}

static uint32_t read_utf8_cp(const uint8_t *s,size_t *width)
{
    uint8_t c=s[0];if(c<0x80){*width=1;return c;}if(c<0xE0){*width=2;return((uint32_t)(c&0x1F)<<6)|(s[1]&0x3F);}if(c<0xF0){*width=3;return((uint32_t)(c&0x0F)<<12)|((uint32_t)(s[1]&0x3F)<<6)|(s[2]&0x3F);}*width=4;return((uint32_t)(c&7)<<18)|((uint32_t)(s[1]&0x3F)<<12)|((uint32_t)(s[2]&0x3F)<<6)|(s[3]&0x3F);
}
static bool unicode_space(uint32_t cp){return cp==0x20||cp==0xA0||cp==0x1680||(cp>=0x2000&&cp<=0x200A)||cp==0x202F||cp==0x205F||cp==0x3000;}
static bool message_has_content(const char *text){size_t n=strlen(text),i=0,w;while(i<n){uint32_t cp=read_utf8_cp((const uint8_t *)text+i,&w);if(!unicode_space(cp)&&cp!='\n'&&cp!='\t'&&cp!='\r')return true;i+=w;}return false;}
/* Shape only: the reserved-word policy is in mesh_protocol.c, where the host
 * suite can reach it; this file is firmware-only. */
static bool name_shape_ok(const char *name, size_t n)
{
    /* The v3 payload carries at most 20 name bytes; validating against the
     * larger v2 constant let a node accept a name it could never transmit. */
    if (!name || n == 0 || n > MESH_V3_MAX_NAME_BYTES || !mesh_utf8_valid((const uint8_t *)name,n,false)) return false;
    size_t a=0,b=n,w;while(a<b&&unicode_space(read_utf8_cp((const uint8_t *)name+a,&w)))a+=w;
    while(b>a){size_t start=b-1;while(start>a&&(((uint8_t)name[start]&0xC0)==0x80))--start;uint32_t cp=read_utf8_cp((const uint8_t *)name+start,&w);if(start+w!=b||!unicode_space(cp))break;b=start;}
    return b>a;
}
/* Reserved words are rejected on the way in; a name already stored keeps the
 * node bootable, so the load path checks the shape only. */
static bool name_valid(const char *name, size_t n)
{
    return name_shape_ok(name, n) && !mesh_name_reserved(name, n);
}
/* Names stored before the 20-byte limit are shortened, not rejected, so an
 * updated node keeps its identity instead of landing in storage error. */
static void name_clamp(char *name){size_t n=mesh_utf8_prefix_bytes(name,MESH_V3_MAX_NAME_BYTES);name[n]=0;}
static void trim_name(char *name){size_t a=0,b=strlen(name),w;while(a<b&&unicode_space(read_utf8_cp((const uint8_t *)name+a,&w)))a+=w;while(b>a){size_t start=b-1;while(start>a&&(((uint8_t)name[start]&0xC0)==0x80))--start;uint32_t cp=read_utf8_cp((const uint8_t *)name+start,&w);if(start+w!=b||!unicode_space(cp))break;b=start;}if(a)memmove(name,name+a,b-a);name[b-a]=0;}
static void skip_ws(const char **p,const char *end){while(*p<end&&(**p==' '||**p=='\r'||**p=='\n'||**p=='\t'))++*p;}
static int hex_value(char c){if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;return -1;}
static bool json_hex4(const char **p,const char *end,uint32_t *value){if((size_t)(end-*p)<4)return false;uint32_t v=0;for(unsigned i=0;i<4;++i){int d=hex_value((*p)[i]);if(d<0)return false;v=(v<<4)|(unsigned)d;}*p+=4;*value=v;return true;}
static bool json_string(const char **p,const char *end,char *out,size_t cap)
{
    if(*p>=end||*(*p)++!='"')return false;
    size_t n=0;
    while(*p<end&&**p!='"'){
        unsigned char c=(unsigned char)*(*p)++;
        uint32_t cp=c;
        if(c=='\\'){
            if(*p>=end)return false;
            char e=*(*p)++;
            if(e=='"'||e=='\\'||e=='/')cp=(unsigned char)e;
            else if(e=='b')cp='\b';else if(e=='f')cp='\f';else if(e=='n')cp='\n';else if(e=='r')cp='\r';else if(e=='t')cp='\t';
            else if(e=='u'){
                if(!json_hex4(p,end,&cp))return false;
                if(cp>=0xD800&&cp<=0xDBFF){uint32_t low;if((size_t)(end-*p)<6||(*p)[0]!='\\'||(*p)[1]!='u')return false;*p+=2;if(!json_hex4(p,end,&low)||low<0xDC00||low>0xDFFF)return false;cp=0x10000+((cp-0xD800)<<10)+(low-0xDC00);}
                else if(cp>=0xDC00&&cp<=0xDFFF)return false;
            }else return false;
        }
        if(cp==0||(cp<0x20&&c!='\\'))return false;
        size_t bytes=cp<0x80?1:cp<0x800?2:cp<0x10000?3:4;if(n+bytes>=cap)return false;
        if(bytes==1)out[n++]=(char)cp;else if(bytes==2){out[n++]=(char)(0xC0|(cp>>6));out[n++]=(char)(0x80|(cp&0x3F));}else if(bytes==3){out[n++]=(char)(0xE0|(cp>>12));out[n++]=(char)(0x80|((cp>>6)&0x3F));out[n++]=(char)(0x80|(cp&0x3F));}else{out[n++]=(char)(0xF0|(cp>>18));out[n++]=(char)(0x80|((cp>>12)&0x3F));out[n++]=(char)(0x80|((cp>>6)&0x3F));out[n++]=(char)(0x80|(cp&0x3F));}
    }
    if(*p>=end||*(*p)++!='"')return false;
    out[n]=0;return true;
}
static bool json_field_parse(const char *body,size_t length,const char *wanted,char *out,size_t cap,bool *found)
{
    const char *p=body,*end=body+length;char key[32],value[MAX_BODY+1];bool matched=false;*found=false;skip_ws(&p,end);if(p>=end||*p++!='{')return false;
    for(;;){skip_ws(&p,end);if(p<end&&*p=='}'){++p;break;}if(!json_string(&p,end,key,sizeof(key)))return false;skip_ws(&p,end);if(p>=end||*p++!=':')return false;skip_ws(&p,end);if(!json_string(&p,end,value,sizeof(value)))return false;
        if(strcmp(key,wanted)==0){if(matched||strlen(value)>=cap)return false;strcpy(out,value);matched=true;}skip_ws(&p,end);if(p<end&&*p==','){++p;continue;}if(p<end&&*p=='}'){++p;break;}return false;}
    skip_ws(&p,end);if(p!=end)return false;*found=matched;return true;
}
static bool json_field(const char *body,size_t length,const char *wanted,char *out,size_t cap)
{
    bool found=false;return json_field_parse(body,length,wanted,out,cap,&found)&&found;
}
static bool json_append_string(char *out,size_t cap,size_t *used,const char *s)
{
    if(*used>=cap)return false;
    out[(*used)++]='"';
    for(;*s;++s){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\'){if(*used+2>=cap)return false;out[(*used)++]='\\';out[(*used)++]=(char)c;}else if(c<0x20){if(*used+6>=cap)return false;int n=snprintf(out+*used,cap-*used,"\\u%04x",c);*used+=(size_t)n;}else{if(*used+1>=cap)return false;out[(*used)++]=(char)c;}}
    if(*used+1>=cap)return false;
    out[(*used)++]='"';out[*used]=0;return true;
}
static bool appendf(char *out,size_t cap,size_t *used,const char *fmt,...)
{
    if(*used>=cap)return false;
    va_list ap;va_start(ap,fmt);int n=vsnprintf(out+*used,cap-*used,fmt,ap);va_end(ap);
    if(n<0||(size_t)n>=cap-*used)return false;
    *used+=(size_t)n;return true;
}
static void restart_task(void *unused) { (void)unused; vTaskDelay(pdMS_TO_TICKS(500)); esp_restart(); }
static const char *status_text(outbound_state_t s){switch(s){case STATUS_QUEUED:return "Sending";case STATUS_AWAITING:return "Sent, awaiting confirmation";case STATUS_SENT:return "Sent";case STATUS_DELIVERED:return "Delivered";default:return "Unconfirmed (will retry)";}}
static uint32_t next_sequence_locked(void){if(++s_sequence==0)++s_sequence;return s_sequence;}
static void reconcile_statuses_locked(void)
{
    outbound_status_t statuses[STATUS_CAPACITY];portENTER_CRITICAL(&s_status_mux);memcpy(statuses,s_outbound,sizeof(statuses));portEXIT_CRITICAL(&s_status_mux);
    for(size_t i=0;i<STATUS_CAPACITY;++i)if(statuses[i].used&&statuses[i].id){for(size_t j=0;j<HISTORY_CAPACITY;++j){history_record_t *m=&s_history[j];if(m->used&&m->handle==statuses[i].handle){const char *text=status_text(statuses[i].state);if(strcmp(m->status,text)!=0){snprintf(m->status,sizeof(m->status),"%s",text);m->seq=next_sequence_locked();}break;}}
        bool final=statuses[i].state==STATUS_SENT||statuses[i].state==STATUS_DELIVERED||statuses[i].state==STATUS_FAILED;
        if(final){portENTER_CRITICAL(&s_status_mux);if(s_outbound[i].used&&s_outbound[i].handle==statuses[i].handle)memset(&s_outbound[i],0,sizeof(s_outbound[i]));portEXIT_CRITICAL(&s_status_mux);}
    }
}
static esp_err_t send_json(httpd_req_t *r, int status, const char *json)
{
    httpd_resp_set_type(r,"application/json; charset=utf-8");
    if(status!=200){char value[48];snprintf(value,sizeof value,"%d %s",status,status==400?"Bad Request":status==409?"Conflict":status==500?"Internal Server Error":"Error");httpd_resp_set_status(r,value);}
    return httpd_resp_send(r,json,HTTPD_RESP_USE_STRLEN);
}
static esp_err_t send_status_json(httpd_req_t *r, int status, const char *label, const char *json)
{
    httpd_resp_set_type(r, "application/json; charset=utf-8");
    char value[40]; snprintf(value, sizeof(value), "%d %s", status, label);
    httpd_resp_set_status(r, value);
    return httpd_resp_send(r, json, HTTPD_RESP_USE_STRLEN);
}
static esp_err_t storage_test_status_handler(httpd_req_t *r)
{
    if(!auth_require(r,NULL,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"login_required\"}");
    mesh_storage_test_status_t status; mesh_storage_test_status(&status);
    char json[4096]; size_t used=0;
    int n=snprintf(json,sizeof(json),"{\"state\":\"%s\",\"mode\":\"%s\",\"result\":\"%s\",\"test_id\":%u,\"summary\":",status.state,status.mode,status.result,(unsigned)status.test_id);
    if(n<0||(size_t)n>=sizeof(json))return ESP_ERR_NO_MEM;
    used=(size_t)n;
    if(!json_append_string(json,sizeof(json),&used,status.summary))return ESP_ERR_NO_MEM;
    if(!appendf(json,sizeof(json),&used,",\"hint\":" )||!json_append_string(json,sizeof(json),&used,status.hint)||
       !appendf(json,sizeof(json),&used,",\"progress\":{\"index\":%u,\"total\":%u},\"metrics\":{\"write_kbps\":%u,\"read_kbps\":%u,\"card\":{\"type\":",(unsigned)status.progress,(unsigned)status.total_steps,(unsigned)status.write_kbps,(unsigned)status.read_kbps)||
       !json_append_string(json,sizeof(json),&used,status.card_type)||!appendf(json,sizeof(json),&used,",\"capacity_bytes\":%llu,\"clock_khz\":%u,\"product_name\":",(unsigned long long)status.card_bytes,(unsigned)status.negotiated_clock_khz)||!json_append_string(json,sizeof(json),&used,status.product_name)||!appendf(json,sizeof(json),&used,"},\"fs\":{\"type\":")||!json_append_string(json,sizeof(json),&used,status.filesystem)||!appendf(json,sizeof(json),&used,",\"cluster_bytes\":%u,\"total_bytes\":%llu,\"free_bytes\":%llu}},\"steps\":[",(unsigned)status.cluster_bytes,(unsigned long long)status.fs_total_bytes,(unsigned long long)status.fs_free_bytes))return ESP_ERR_NO_MEM;
    for(size_t i=0;i<status.step_count&&i<MESH_STORAGE_TEST_STEPS;++i){mesh_storage_test_step_t *s=&status.steps[i];if(i&&!appendf(json,sizeof(json),&used,","))return ESP_ERR_NO_MEM;
        if(!appendf(json,sizeof(json),&used,"{\"name\":")||!json_append_string(json,sizeof(json),&used,s->name)||!appendf(json,sizeof(json),&used,",\"result\":")||!json_append_string(json,sizeof(json),&used,s->result)||!appendf(json,sizeof(json),&used,",\"detail\":")||!json_append_string(json,sizeof(json),&used,s->detail)||!appendf(json,sizeof(json),&used,",\"duration_ms\":%u}",(unsigned)s->duration_ms))return ESP_ERR_NO_MEM;
    }
    if(!appendf(json,sizeof(json),&used,"]}"))return ESP_ERR_NO_MEM;
    return send_json(r,200,json);
}
static esp_err_t logs_handler(httpd_req_t *r)
{
    if(!auth_require(r,NULL,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"login_required\"}");
    mesh_storage_diag_t logs[24];size_t count=mesh_storage_recent_diagnostics(logs,24);
    char json[4096];size_t used=0;
    if(!appendf(json,sizeof(json),&used,"{\"logs\":["))return ESP_ERR_NO_MEM;
    for(size_t i=0;i<count;++i){if(i&&!appendf(json,sizeof(json),&used,","))return ESP_ERR_NO_MEM;
        if(!appendf(json,sizeof(json),&used,"{\"code\":")||!json_append_string(json,sizeof(json),&used,logs[i].code)||!appendf(json,sizeof(json),&used,",\"detail\":")||!json_append_string(json,sizeof(json),&used,logs[i].detail)||!appendf(json,sizeof(json),&used,"}"))return ESP_ERR_NO_MEM;}
    if(!appendf(json,sizeof(json),&used,"]}"))return ESP_ERR_NO_MEM;
    return send_json(r,200,json);
}
static esp_err_t storage_test_start_handler(httpd_req_t *r)
{
    if(!auth_admin(r,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"admin_required\"}");
    char body[65]; if(r->content_len<=0||r->content_len>=sizeof(body))return send_json(r,400,"{\"error\":\"invalid_mode\"}");
    size_t got=0;while(got<(size_t)r->content_len){int n=httpd_req_recv(r,body+got,(size_t)r->content_len-got);if(n<=0)return send_json(r,400,"{\"error\":\"invalid_mode\"}");got+=(size_t)n;}body[got]=0;
    char *p=body;while(*p==' '||*p=='\t'||*p=='\r'||*p=='\n')++p;
    if(*p++!='{')return send_json(r,400,"{\"error\":\"invalid_mode\"}");
    while(*p==' '||*p=='\t'||*p=='\r'||*p=='\n')++p;
    if(strncmp(p,"\"mode\"",6))return send_json(r,400,"{\"error\":\"invalid_mode\"}");
    p+=6;while(*p==' '||*p=='\t'||*p=='\r'||*p=='\n')++p;
    if(*p++!=':')return send_json(r,400,"{\"error\":\"invalid_mode\"}");
    while(*p==' '||*p=='\t'||*p=='\r'||*p=='\n')++p;
    mesh_storage_test_mode_t mode;if(!strncmp(p,"\"quick\"",7)){mode=MESH_STORAGE_TEST_QUICK;p+=7;}else if(!strncmp(p,"\"full\"",6)){mode=MESH_STORAGE_TEST_FULL;p+=6;}else return send_json(r,400,"{\"error\":\"invalid_mode\"}");
    while(*p==' '||*p=='\t'||*p=='\r'||*p=='\n')++p;
    if(*p++!='}')return send_json(r,400,"{\"error\":\"invalid_mode\"}");
    while(*p==' '||*p=='\t'||*p=='\r'||*p=='\n')++p;
    if(*p)return send_json(r,400,"{\"error\":\"invalid_mode\"}");
    uint32_t id=0,retry=0;esp_err_t e=mesh_storage_test_start(mode,&id,&retry);
    if(e==ESP_OK){char json[64];snprintf(json,sizeof(json),"{\"test_id\":%u}",(unsigned)id);return send_status_json(r,202,"Accepted",json);}
    if(e==ESP_ERR_TIMEOUT){char value[16],json[80];snprintf(value,sizeof(value),"%u",(unsigned)retry);httpd_resp_set_hdr(r,"Retry-After",value);snprintf(json,sizeof(json),"{\"error\":\"cooldown\",\"retry_after_s\":%u}",(unsigned)retry);return send_status_json(r,429,"Too Many Requests",json);}
    if(e==ESP_ERR_INVALID_STATE)return send_status_json(r,409,"Conflict","{\"error\":\"busy_or_recovering\"}");
    if(e==ESP_ERR_NOT_SUPPORTED||e==ESP_ERR_NO_MEM)return send_status_json(r,503,"Service Unavailable","{\"error\":\"storage_unavailable_or_busy\"}");
    return send_json(r,400,"{\"error\":\"invalid_mode\"}");
}
static int receive_body(httpd_req_t *r,char body[MAX_BODY+1])
{
    if(r->content_len<=0||r->content_len>MAX_BODY)return -1;
    size_t got=0;
    while(got<(size_t)r->content_len){int n=httpd_req_recv(r,body+got,(size_t)r->content_len-got);if(n<=0)return -1;got+=(size_t)n;}
    body[got]=0;return (int)got;
}
static esp_err_t state_handler(httpd_req_t *r)
{
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);mesh_boot_state_t boot_state=s_boot_state;xSemaphoreGive(s_storage_lock);
    /* Signed-out clients only get what the login and setup screens need. */
    if(boot_state==MESH_BOOT_CONFIGURED&&!auth_require(r,NULL,NULL)){
        char json[160];snprintf(json,sizeof json,"{\"setup_state\":\"configured\",\"project_name\":\"Project Meshroom\",\"boot_id\":%u}",(unsigned)s_boot_id);
        return send_json(r,200,json);
    }
    if(boot_state==MESH_BOOT_CONFIGURED)s_last_poll_s=(uint32_t)(esp_timer_get_time()/1000000);
    wifi_sta_list_t stations={0}; uint8_t count=0; esp_err_t w=esp_wifi_ap_get_sta_list(&stations); if(w==ESP_OK)count=stations.num;
    char json[2560];int n;
    mesh_storage_status_t storage;mesh_storage_status(&storage);
    if(boot_state==MESH_BOOT_CONFIGURED){
        char id[5],name[MESH_MAX_NAME_BYTES+1],radio[40],fingerprint[sizeof(s_key_fingerprint)];uint8_t radio_version;xSemaphoreTake(s_storage_lock,portMAX_DELAY);strcpy(id,s_node_id);strcpy(name,s_name);strcpy(radio,s_radio);strcpy(fingerprint,s_key_fingerprint);radio_version=s_radio_version;xSemaphoreGive(s_storage_lock);
        size_t u=0;strcpy(json,"{\"setup_state\":\"configured\",\"project_name\":\"Project Meshroom\",\"node_id\":");u=strlen(json);
        if(!json_append_string(json,sizeof(json),&u,id))return ESP_ERR_NO_MEM;
        strcat(json+u,",\"display_name\":");u+=strlen(",\"display_name\":");
        if(!json_append_string(json,sizeof(json),&u,name))return ESP_ERR_NO_MEM;
        strcat(json+u,",\"key_fingerprint\":");u+=strlen(",\"key_fingerprint\":");
        if(!json_append_string(json,sizeof(json),&u,fingerprint))return ESP_ERR_NO_MEM;
        /* No fingerprint means no stored key, so the radio was not started. */
        n=snprintf(json+u,sizeof(json)-u,",\"key_stored\":%s",fingerprint[0]?"true":"false");
        if(n<0||(size_t)n>=sizeof(json)-u)return ESP_ERR_NO_MEM;
        u+=(size_t)n;
        strcat(json+u,",\"ssid\":");u+=strlen(",\"ssid\":");
        if(!json_append_string(json,sizeof(json),&u,s_ssid))return ESP_ERR_NO_MEM;
        strcat(json+u,",\"ap\":\"Running\",\"stations\":");u+=strlen(",\"ap\":\"Running\",\"stations\":");
        n=snprintf(json+u,sizeof(json)-u,"%u,\"radio\":",count);u+=(size_t)n;if(!json_append_string(json,sizeof(json),&u,radio))return ESP_ERR_NO_MEM;
        size_t history_used=0,awaiting=0,pending_used=0;xSemaphoreTake(s_storage_lock,portMAX_DELAY);for(size_t i=0;i<HISTORY_CAPACITY;++i)if(s_history[i].used){++history_used;if(strcmp(s_history[i].status,"Sent, awaiting confirmation")==0)++awaiting;}xSemaphoreGive(s_storage_lock);
        portENTER_CRITICAL(&s_status_mux);for(size_t i=0;i<STATUS_CAPACITY;++i)if(s_outbound[i].used&&s_outbound[i].id&&!s_outbound[i].broadcast&&(s_outbound[i].state==STATUS_QUEUED||s_outbound[i].state==STATUS_AWAITING))++pending_used;portEXIT_CRITICAL(&s_status_mux);
        n=snprintf(json+u,sizeof(json)-u,",\"radio_version\":%u,\"max_message_bytes\":%u,\"max_name_bytes\":%u,\"boot_id\":%u,\"history_capacity\":%u,\"history_used\":%u,\"awaiting_confirmation\":%u,\"pending_used\":%u,\"pending_capacity\":%u,\"dropped_incoming_events\":%u,\"dropped_status_events\":%u,\"history_drops\":%u,\"web_polling\":\"%s\",\"storage\":{\"state\":\"%s\",\"mounted\":%s,\"writable\":%s,\"free_bytes\":%llu,\"dropped_message_events\":%u,\"dropped_diag_events\":%u,\"write_errors\":%u,\"recovered_count\":%u,\"recovered_skipped\":%u,\"persistence_gap\":%s,\"queued_events\":%u,\"inflight_events\":%u,\"persisted_events\":%u,\"failed_events\":%u,\"waiting_retry\":%u,\"queue_persist_failed\":%s,\"mailbox_held\":%u,\"outbox_stale\":%u,\"outbox_stale_hours\":%u,\"read_receipts\":%s}}",(unsigned)radio_version,(unsigned)mesh_v3_max_dm_message_bytes(strlen(name)),(unsigned)MESH_V3_MAX_NAME_BYTES,(unsigned)s_boot_id,HISTORY_CAPACITY,(unsigned)history_used,(unsigned)awaiting,(unsigned)pending_used,MESH_PENDING_CAPACITY,(unsigned)s_dropped_incoming,(unsigned)s_dropped_status,(unsigned)s_history_drops,((uint32_t)(esp_timer_get_time()/1000000)-s_last_poll_s<10)?"Connected":"Reconnecting",storage.state,storage.mounted?"true":"false",storage.writable?"true":"false",(unsigned long long)storage.free_bytes,(unsigned)storage.dropped_message_events,(unsigned)storage.dropped_diag_events,(unsigned)storage.write_errors,(unsigned)storage.recovered_count,(unsigned)storage.recovered_skipped,storage.persistence_gap?"true":"false",(unsigned)storage.queued_events,(unsigned)storage.inflight_events,(unsigned)storage.persisted_events,(unsigned)storage.failed_events,(unsigned)s_waiting_retry,s_queue_persist_failed?"true":"false",(unsigned)s_mailbox_held,(unsigned)s_outbox_stale,(unsigned)s_outbox_stale_hours,s_read_receipts?"true":"false");if(n<0||(size_t)n>=sizeof(json)-u)return ESP_ERR_NO_MEM;
    }else n=snprintf(json,sizeof(json),"{\"setup_state\":\"%s\",\"project_name\":\"Project Meshroom\",\"ssid\":\"%s\",\"ap\":\"Running\",\"stations\":%u,\"radio\":\"Not started (setup required)\",\"key_stored\":false,\"suggested_node_id\":%u,\"boot_id\":%u,\"storage\":{\"state\":\"%s\",\"mounted\":%s,\"writable\":%s,\"free_bytes\":%llu,\"dropped_message_events\":%u,\"dropped_diag_events\":%u,\"write_errors\":%u,\"recovered_count\":%u,\"recovered_skipped\":%u,\"persistence_gap\":%s}}",s_boot_state==MESH_BOOT_STORAGE_ERROR?"storage_error":"unconfigured",s_ssid,count,(unsigned)(esp_random()%9999U+1U),(unsigned)s_boot_id,storage.state,storage.mounted?"true":"false",storage.writable?"true":"false",(unsigned long long)storage.free_bytes,(unsigned)storage.dropped_message_events,(unsigned)storage.dropped_diag_events,(unsigned)storage.write_errors,(unsigned)storage.recovered_count,(unsigned)storage.recovered_skipped,storage.persistence_gap?"true":"false");
    if(n<0||(size_t)n>=sizeof(json))return ESP_ERR_NO_MEM;
    char reset_state[sizeof(s_factory_reset_state)];xSemaphoreTake(s_storage_lock,portMAX_DELAY);snprintf(reset_state,sizeof(reset_state),"%s",s_factory_reset_state);xSemaphoreGive(s_storage_lock);
    size_t used=strlen(json);n=snprintf(json+used-1,sizeof(json)-used+1,",\"factory_reset\":\"%s\"}",reset_state);if(n<0||(size_t)n>=sizeof(json)-used+1)return ESP_ERR_NO_MEM;
    char memory[1024];
    if(mesh_memory_json(memory,sizeof(memory))<0)return ESP_ERR_NO_MEM;
    used=strlen(json);
    if(!used||json[used-1]!='}')return ESP_FAIL;
    n=snprintf(json+used-1,sizeof(json)-used+1,",\"memory\":%s}",memory);
    if(n<0||(size_t)n>=sizeof(json)-used+1)return ESP_ERR_NO_MEM;
    return send_json(r,200,json);
}
static esp_err_t setup_handler(httpd_req_t *r)
{
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);bool setup_allowed=s_boot_state==MESH_BOOT_UNCONFIGURED;xSemaphoreGive(s_storage_lock);
    if(!setup_allowed)return send_json(r,409,"{\"error\":\"setup_locked\"}");
    char body[MAX_BODY+1],new_id[5],new_name[MESH_MAX_NAME_BYTES+1];int got=receive_body(r,body);if(got<0)return send_json(r,400,"{\"error\":\"request_too_large_or_empty\"}");
    if(!json_field(body,(size_t)got,"node_id",new_id,sizeof(new_id))||!json_field(body,(size_t)got,"display_name",new_name,sizeof(new_name))||!mesh_node_id_numeric_valid(new_id))return send_json(r,400,"{\"error\":\"invalid_node_id_or_display_name\"}");
    /* Setup runs with LoRa disabled, so the routing table cannot prove global
     * uniqueness here; keep the existing 1-9999 contract until a startup
     * discovery handshake can safely reserve an ID. */
    trim_name(new_name);
    if(mesh_name_reserved(new_name,strlen(new_name)))return send_json(r,400,"{\"error\":\"reserved_name\"}");
    if(!name_valid(new_name,strlen(new_name)))return send_json(r,400,"{\"error\":\"invalid_node_id_or_display_name\"}");
    char admin_user[MESH_AUTH_NAME]="",salt_hex[MESH_AUTH_SALT*2+1]="",verifier_hex[MESH_AUTH_VERIFIER*2+1]="";bool has_user=false,has_salt=false,has_verifier=false;
    if(!json_field_parse(body,(size_t)got,"user",admin_user,sizeof admin_user,&has_user)||
       !json_field_parse(body,(size_t)got,"salt",salt_hex,sizeof salt_hex,&has_salt)||
       !json_field_parse(body,(size_t)got,"verifier",verifier_hex,sizeof verifier_hex,&has_verifier))return send_json(r,400,"{\"error\":\"invalid_admin_account\"}");
    /* All three empty skips the optional admin account. */
    bool want_admin=admin_user[0]||salt_hex[0]||verifier_hex[0];
    uint8_t salt[MESH_AUTH_SALT],verifier[MESH_AUTH_VERIFIER];
    if(want_admin){
        if(!admin_user[0]||!salt_hex[0]||!verifier_hex[0])return send_json(r,400,"{\"error\":\"invalid_admin_account\"}");
        if(strcasecmp(admin_user,"admin")==0)return send_json(r,400,"{\"error\":\"admin_username_reserved\"}");
        if(!mesh_auth_name_valid(admin_user)||!auth_hex_decode(salt_hex,salt,sizeof salt)||!auth_hex_decode(verifier_hex,verifier,sizeof verifier))return send_json(r,400,"{\"error\":\"invalid_admin_account\"}");
    }
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    if(s_boot_state!=MESH_BOOT_UNCONFIGURED){xSemaphoreGive(s_storage_lock);return send_json(r,409,"{\"error\":\"setup_locked\"}");}
    int slot=-1;
    if(want_admin){
        if(mesh_auth_user(&s_auth,admin_user)){xSemaphoreGive(s_storage_lock);return send_json(r,409,"{\"error\":\"user_exists\"}");}
        for(unsigned i=0;i<MESH_AUTH_MAX_USERS;++i){const mesh_auth_user_t *u=mesh_auth_user_at(&s_auth,i);if(u&&!u->used){slot=(int)i;break;}}
        if(slot<0){xSemaphoreGive(s_storage_lock);return send_json(r,409,"{\"error\":\"user_limit_or_invalid_name\"}");}
    }
    nvs_handle_t h=0; esp_err_t e=nvs_open(NVS_NS,NVS_READWRITE,&h);
    if(e==ESP_OK)e=nvs_set_str(h,"node_id",new_id);
    if(e==ESP_OK)e=nvs_set_str(h,"display_name",new_name);
    if(e==ESP_OK&&want_admin){
        char key[16];
        snprintf(key,sizeof key,"u%d_n",slot);e=nvs_set_str(h,key,admin_user);
        if(e==ESP_OK){snprintf(key,sizeof key,"u%d_s",slot);e=nvs_set_blob(h,key,salt,sizeof salt);}
        if(e==ESP_OK){snprintf(key,sizeof key,"u%d_v",slot);e=nvs_set_blob(h,key,verifier,sizeof verifier);}
        if(e==ESP_OK){snprintf(key,sizeof key,"u%d_a",slot);e=nvs_set_u8(h,key,1);}
        if(e==ESP_OK){snprintf(key,sizeof key,"u%d_e",slot);e=nvs_set_u8(h,key,1);}
        if(e==ESP_OK){snprintf(key,sizeof key,"u%d_d",slot);e=nvs_set_str(h,key,"");}
    }
    if(e==ESP_OK)e=nvs_set_u8(h,"setup_complete",1);
    if(e==ESP_OK)e=nvs_commit(h);
    if(h)nvs_close(h);
    if(e==ESP_OK){
        snprintf(s_node_id,sizeof(s_node_id),"%s",new_id);snprintf(s_name,sizeof(s_name),"%s",new_name);s_boot_state=MESH_BOOT_CONFIGURED;
        if(want_admin)(void)mesh_auth_add_user(&s_auth,admin_user,true,salt,verifier);
    }
    xSemaphoreGive(s_storage_lock);
    if(e!=ESP_OK){ESP_LOGE(TAG,"setup persistence failed: %s",esp_err_to_name(e));return send_json(r,500,"{\"error\":\"storage_write_failed\"}");}
    esp_err_t sent=send_json(r,200,"{\"ok\":true,\"restarting\":true}");
    if(sent==ESP_OK)xTaskCreate(restart_task,"mesh_restart",2048,NULL,5,NULL);
    return sent;
}
static void factory_reset_task(void *unused)
{
    (void)unused;
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_err_t e=mesh_storage_factory_clear(120000);
    if(e==ESP_ERR_NOT_SUPPORTED)ESP_LOGW(TAG,"factory reset: SD unavailable; card contents were not cleared");
    else if(e!=ESP_OK){ESP_LOGE(TAG,"factory reset SD cleanup failed: %s",esp_err_to_name(e));xSemaphoreTake(s_storage_lock,portMAX_DELAY);snprintf(s_factory_reset_state,sizeof(s_factory_reset_state),"failed");s_factory_reset_pending=false;xSemaphoreGive(s_storage_lock);vTaskDelete(NULL);}
    /* NVS is open in every task by now, so the erase happens on the next boot
     * in mesh_web_start(). Here only the marker is written. */
    nvs_handle_t h=0;e=nvs_open(NVS_NS,NVS_READWRITE,&h);
    if(e==ESP_OK){e=nvs_set_u8(h,"factory_reset",1);if(e==ESP_OK)e=nvs_commit(h);nvs_close(h);}
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    if(e==ESP_OK)snprintf(s_factory_reset_state,sizeof(s_factory_reset_state),"done");
    else{snprintf(s_factory_reset_state,sizeof(s_factory_reset_state),"failed");s_factory_reset_pending=false;}
    xSemaphoreGive(s_storage_lock);
    if(e!=ESP_OK){ESP_LOGE(TAG,"factory reset marker failed: %s",esp_err_to_name(e));vTaskDelete(NULL);}
    ESP_LOGW(TAG,"factory reset armed; restarting to erase NVS");
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_restart();
}
esp_err_t mesh_web_factory_reset_physical(void)
{
    if(!s_storage_lock)return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    if(s_factory_reset_pending){xSemaphoreGive(s_storage_lock);return ESP_ERR_INVALID_STATE;}
    s_factory_reset_pending=true;snprintf(s_factory_reset_state,sizeof(s_factory_reset_state),"running");
    xSemaphoreGive(s_storage_lock);
    if(xTaskCreate(factory_reset_task,"mesh_reset",4096,NULL,5,NULL)!=pdPASS){xSemaphoreTake(s_storage_lock,portMAX_DELAY);s_factory_reset_pending=false;snprintf(s_factory_reset_state,sizeof(s_factory_reset_state),"failed");xSemaphoreGive(s_storage_lock);return ESP_ERR_NO_MEM;}
    return ESP_OK;
}
/* ---- accounts and sessions (MASTERLIST section 8) ---- */
mesh_auth_t s_auth;

static uint32_t auth_now_ms(void){return (uint32_t)(esp_timer_get_time()/1000);}
/* Unknown names get a normal-looking challenge with a salt derived from a
 * per-boot secret, so the salt is stable for the name during a boot and does
 * not reveal which accounts exist. */
static void unknown_user_salt(const char *name,uint8_t out[MESH_AUTH_SALT])
{
    static uint8_t seed[MESH_AUTH_SALT];static bool ready;
    if(!ready){esp_fill_random(seed,sizeof seed);ready=true;}
    uint8_t buffer[MESH_AUTH_SALT+MESH_AUTH_NAME],hash[32];
    size_t n=0;while(n<MESH_AUTH_NAME-1&&name[n])++n;
    memcpy(buffer,seed,MESH_AUTH_SALT);memcpy(buffer+MESH_AUTH_SALT,name,n);
    mesh_auth_sha256(buffer,MESH_AUTH_SALT+n,hash);
    memcpy(out,hash,MESH_AUTH_SALT);
}
static esp_err_t login_rate_limit(httpd_req_t *r,mesh_rl_t *limit)
{
    uint32_t retry_ms=0;
    if(mesh_rl_allow(limit,peer_station(r),(uint32_t)(esp_timer_get_time()/1000),&retry_ms))return ESP_OK;
    unsigned wait=(retry_ms+999u)/1000u;if(!wait)wait=1;
    char value[16],json[96];snprintf(value,sizeof(value),"%u",wait);
    snprintf(json,sizeof(json),"{\"error\":\"rate_limited\",\"retry_after_s\":%u}",wait);
    httpd_resp_set_hdr(r,"Retry-After",value);return send_status_json(r,429,"Too Many Requests",json);
}
static void auth_hex_encode(const uint8_t *in,size_t bytes,char *out)
{
    static const char digits[]="0123456789abcdef";
    for(size_t i=0;i<bytes;++i){out[i*2]=digits[in[i]>>4];out[i*2+1]=digits[in[i]&0x0F];}
    out[bytes*2]=0;
}
static bool auth_hex_decode(const char *hex,uint8_t *out,size_t bytes)
{
    if(!hex||strlen(hex)!=bytes*2)return false;
    for(size_t i=0;i<bytes;++i){int hi=hex_value(hex[i*2]),lo=hex_value(hex[i*2+1]);if(hi<0||lo<0)return false;out[i]=(uint8_t)((hi<<4)|lo);}
    return true;
}
/* The session token travels in a cookie; nothing but a browser talks to these
 * routes, so there is no second header-token path to keep in step. */
static bool auth_cookie(httpd_req_t *r,char token[MESH_AUTH_TOKEN_CHARS+1])
{
    char header[192];
    if(httpd_req_get_hdr_value_str(r,"Cookie",header,sizeof header)!=ESP_OK)return false;
    const char *p=header;
    while(*p){
        while(*p==' '||*p==';')++p;
        if(!strncmp(p,"mr_session=",11)){p+=11;size_t n=0;while(*p&&*p!=';'&&n<MESH_AUTH_TOKEN_CHARS)token[n++]=*p++;token[n]=0;return n==MESH_AUTH_TOKEN_CHARS;}
        while(*p&&*p!=';')++p;
    }
    return false;
}
static void auth_send_cookie(httpd_req_t *r,const char *token)
{
    char cookie[96];
    snprintf(cookie,sizeof cookie,"mr_session=%s; Path=/; Max-Age=%u; HttpOnly; SameSite=Strict",token,(unsigned)(MESH_AUTH_IDLE_MS/1000));
    httpd_resp_set_hdr(r,"Set-Cookie",cookie);
}
/* Every authenticated call slides the idle timer and re-sends the cookie, so
 * active polling keeps both the session and the browser cookie alive. */
static bool auth_require(httpd_req_t *r,char user[MESH_AUTH_NAME],bool *admin)
{
    char token[MESH_AUTH_TOKEN_CHARS+1];
    if(!auth_cookie(r,token))return false;
    bool is_admin=false;char who[MESH_AUTH_NAME]="";
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    bool ok=mesh_auth_session(&s_auth,token,auth_now_ms(),&is_admin,who);
    xSemaphoreGive(s_storage_lock);
    if(!ok)return false;
    auth_send_cookie(r,token);
    if(user)snprintf(user,MESH_AUTH_NAME,"%s",who);
    if(admin)*admin=is_admin;
    return true;
}
static bool auth_admin(httpd_req_t *r,char user[MESH_AUTH_NAME])
{
    bool admin=false;
    return auth_require(r,user,&admin)&&admin;
}
static esp_err_t auth_save_locked(void)
{
    nvs_handle_t h=0;esp_err_t e=nvs_open(NVS_NS,NVS_READWRITE,&h);
    if(e!=ESP_OK)return e;
    const mesh_auth_user_t *builtin=NULL;
    for(unsigned i=0;i<MESH_AUTH_MAX_USERS&&e==ESP_OK;++i){
        const mesh_auth_user_t *u=mesh_auth_user_at(&s_auth,i);char key[16];
        if(u&&u->used&&u->builtin)builtin=u;
        if(!u||!u->used||u->builtin){
            /* A removed account must not return on the next boot. */
            static const char *const suffix[]={"n","s","v","a","d","e"};
            for(unsigned k=0;k<6;++k){snprintf(key,sizeof key,"u%u_%s",i,suffix[k]);esp_err_t r=nvs_erase_key(h,key);if(r!=ESP_OK&&r!=ESP_ERR_NVS_NOT_FOUND)e=r;}
            continue;
        }
        snprintf(key,sizeof key,"u%u_n",i);e=nvs_set_str(h,key,u->name);
        if(e==ESP_OK){snprintf(key,sizeof key,"u%u_s",i);e=nvs_set_blob(h,key,u->salt,sizeof u->salt);}
        if(e==ESP_OK){snprintf(key,sizeof key,"u%u_v",i);e=nvs_set_blob(h,key,u->verifier,sizeof u->verifier);}
        if(e==ESP_OK){snprintf(key,sizeof key,"u%u_a",i);e=nvs_set_u8(h,key,u->admin?1:0);}
        if(e==ESP_OK){snprintf(key,sizeof key,"u%u_e",i);e=nvs_set_u8(h,key,u->enabled?1:0);}
        if(e==ESP_OK){snprintf(key,sizeof key,"u%u_d",i);e=nvs_set_str(h,key,u->display);}
    }
    /* A built-in password change survives reboots; factory reset erases it.
     * The compiled default is not stored, so a reflash can still override it. */
    if(e==ESP_OK&&builtin){
        if(memcmp(builtin->salt,builtin_admin_salt,sizeof builtin->salt)==0&&
           memcmp(builtin->verifier,builtin_admin_verifier,sizeof builtin->verifier)==0){
            esp_err_t r1=nvs_erase_key(h,"admin_s"),r2=nvs_erase_key(h,"admin_v");
            if(r1!=ESP_OK&&r1!=ESP_ERR_NVS_NOT_FOUND)e=r1;
            if(r2!=ESP_OK&&r2!=ESP_ERR_NVS_NOT_FOUND&&e==ESP_OK)e=r2;
        }else{
            e=nvs_set_blob(h,"admin_s",builtin->salt,sizeof builtin->salt);
            if(e==ESP_OK)e=nvs_set_blob(h,"admin_v",builtin->verifier,sizeof builtin->verifier);
        }
    }
    if(e==ESP_OK)e=nvs_commit(h);
    nvs_close(h);
    return e;
}
/* shortcut: auth_save_locked writes many keys, so a failed save can leave NVS partly updated; one versioned blob is the full fix. */
static mesh_auth_t s_auth_checkpoint;
/* Called under s_storage_lock after a mutation. On save failure the RAM state
 * goes back to the snapshot and one save attempt restores the old NVS keys. */
static esp_err_t auth_save_or_rollback_locked(bool changed)
{
    if(!changed)return ESP_OK;
    esp_err_t e=auth_save_locked();
    if(e!=ESP_OK){
        s_auth=s_auth_checkpoint;
        esp_err_t restore=auth_save_locked();
        if(restore!=ESP_OK)ESP_LOGE(TAG,"account rollback save failed: %s",esp_err_to_name(restore));
    }
    return e;
}
/* Users live in NVS beside the node identity: a factory reset removes them, and
 * re-provisioning re-enters the same credentials rather than inventing a new
 * password. Only the salted verifier is stored; the password never arrives. */
static void auth_load(void)
{
    mesh_auth_init(&s_auth,7);
    uint8_t admin_salt[MESH_AUTH_SALT],admin_verifier[MESH_AUTH_VERIFIER];bool admin_custom=false;
    nvs_handle_t h=0;bool opened=nvs_open(NVS_NS,NVS_READONLY,&h)==ESP_OK;
    if(opened){
        uint8_t cap=7,self_reg=1;
        if(nvs_get_u8(h,"session_cap",&cap)==ESP_OK)(void)mesh_auth_set_cap(&s_auth,cap);
        if(nvs_get_u8(h,"self_reg",&self_reg)==ESP_OK)s_registration_open=self_reg!=0;
    }
    if(opened){
        for(unsigned i=0;i<MESH_AUTH_MAX_USERS;++i){
            char key[16],name[MESH_AUTH_NAME],display[MESH_AUTH_DISPLAY]="";uint8_t salt[MESH_AUTH_SALT],verifier[MESH_AUTH_VERIFIER],admin=0,enabled=1;
            size_t n=sizeof name,s=sizeof salt,v=sizeof verifier,d=sizeof display;
            snprintf(key,sizeof key,"u%u_n",i);if(nvs_get_str(h,key,name,&n)!=ESP_OK)continue;
            snprintf(key,sizeof key,"u%u_s",i);if(nvs_get_blob(h,key,salt,&s)!=ESP_OK)continue;
            snprintf(key,sizeof key,"u%u_v",i);if(nvs_get_blob(h,key,verifier,&v)!=ESP_OK)continue;
            snprintf(key,sizeof key,"u%u_a",i);(void)nvs_get_u8(h,key,&admin);
            snprintf(key,sizeof key,"u%u_e",i);if(nvs_get_u8(h,key,&enabled)!=ESP_OK)enabled=1;
            snprintf(key,sizeof key,"u%u_d",i);(void)nvs_get_str(h,key,display,&d);
            if(!mesh_auth_add_user(&s_auth,name,admin!=0,salt,verifier))continue;
            (void)mesh_auth_set_display(&s_auth,name,display);
            /* Apply enabled state directly: the built-in admin is added below and
             * always leaves at least one enabled admin. */
            mesh_auth_user_t *loaded=mesh_auth_find(&s_auth,name);
            if(loaded)loaded->enabled=enabled!=0;
        }
        size_t as=sizeof admin_salt,av=sizeof admin_verifier;
        if(nvs_get_blob(h,"admin_s",admin_salt,&as)==ESP_OK&&nvs_get_blob(h,"admin_v",admin_verifier,&av)==ESP_OK&&
           as==sizeof admin_salt&&av==sizeof admin_verifier)admin_custom=true;
        nvs_close(h);
    }
    /* Load old NVS slots first so their users keep their slot numbers. An old
     * NVS user named "admin" is replaced in place by the built-in admin, whose
     * compiled default is overridden by a saved password until factory reset. */
    const uint8_t *bs=admin_custom?admin_salt:builtin_admin_salt;
    const uint8_t *bv=admin_custom?admin_verifier:builtin_admin_verifier;
    if(!mesh_auth_add_builtin_admin(&s_auth,bs,bv)){
        ESP_LOGW(TAG,"built-in admin replaces account slot %u (account limit)",(unsigned)(MESH_AUTH_MAX_USERS-1));
        memset(&s_auth.users[MESH_AUTH_MAX_USERS-1],0,sizeof s_auth.users[MESH_AUTH_MAX_USERS-1]);
        if(!mesh_auth_add_builtin_admin(&s_auth,bs,bv))
            ESP_LOGE(TAG,"built-in admin could not be added");
    }
}
static esp_err_t auth_state_handler(httpd_req_t *r)
{
    char who[MESH_AUTH_NAME]="";bool admin=false;
    bool signed_in=auth_require(r,who,&admin);
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    bool provisioned=mesh_auth_provisioned(&s_auth);unsigned in_use=mesh_auth_sessions_in_use(&s_auth),cap=s_auth.cap;
    xSemaphoreGive(s_storage_lock);
    char json[224];
    snprintf(json,sizeof json,"{\"provisioned\":%s,\"signed_in\":%s,\"user\":\"%s\",\"admin\":%s,\"sessions\":%u,\"cap\":%u,\"registration_open\":%s}",
        provisioned?"true":"false",signed_in?"true":"false",signed_in?who:"",admin?"true":"false",in_use,cap,s_registration_open?"true":"false");
    return send_json(r,200,json);
}
static esp_err_t login_challenge_handler(httpd_req_t *r)
{
    esp_err_t limited=login_rate_limit(r,&s_login_challenge_ratelimit);if(limited!=ESP_OK)return limited;
    char query[64],name[MESH_AUTH_NAME]="admin";
    if(httpd_req_get_url_query_str(r,query,sizeof query)==ESP_OK){char value[MESH_AUTH_NAME];if(httpd_query_key_value(query,"user",value,sizeof value)==ESP_OK)snprintf(name,sizeof name,"%s",value);}
    uint8_t random[MESH_AUTH_CHALLENGE];esp_fill_random(random,sizeof random);
    char salt_hex[MESH_AUTH_SALT*2+1],challenge_hex[MESH_AUTH_CHALLENGE*2+1];
    uint32_t retry=0;bool provisioned,locked=false;uint32_t station=peer_station(r);
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    provisioned=mesh_auth_provisioned(&s_auth);
    const mesh_auth_user_t *u=provisioned?mesh_auth_user(&s_auth,name):NULL;
    uint32_t now=auth_now_ms(),locked_ms=0;
    if(provisioned&&mesh_auth_login_locked(&s_auth,name,station,now,&locked_ms)){locked=true;retry=(locked_ms+999u)/1000u;}
    if(provisioned&&!locked){
        uint8_t salt[MESH_AUTH_SALT];
        if(u){mesh_auth_new_challenge(&s_auth,name,random,now);memcpy(salt,u->salt,MESH_AUTH_SALT);}
        else unknown_user_salt(name,salt);
        auth_hex_encode(salt,MESH_AUTH_SALT,salt_hex);auth_hex_encode(random,MESH_AUTH_CHALLENGE,challenge_hex);
    }
    xSemaphoreGive(s_storage_lock);
    if(!provisioned)return send_status_json(r,409,"Conflict","{\"error\":\"not_provisioned\"}");
    if(locked){char value[16],json[80];snprintf(value,sizeof value,"%u",(unsigned)retry);httpd_resp_set_hdr(r,"Retry-After",value);snprintf(json,sizeof json,"{\"error\":\"locked\",\"retry_after_s\":%u}",(unsigned)retry);return send_status_json(r,423,"Locked",json);}
    char json[192];size_t used=0;
    if(!appendf(json,sizeof json,&used,"{\"user\":")||!json_append_string(json,sizeof json,&used,name)||
       !appendf(json,sizeof json,&used,",\"salt\":\"%s\",\"iterations\":%u,\"challenge\":\"%s\"}",salt_hex,(unsigned)MESH_AUTH_ITERATIONS,challenge_hex))
        return send_status_json(r,500,"Internal Server Error","{\"error\":\"internal_error\"}");
    return send_json(r,200,json);
}
static esp_err_t login_handler(httpd_req_t *r)
{
    esp_err_t limited=login_rate_limit(r,&s_login_ratelimit);if(limited!=ESP_OK)return limited;
    char body[MAX_BODY+1],name[MESH_AUTH_NAME],proof_hex[65];int got=receive_body(r,body);
    if(got<0||!json_field(body,(size_t)got,"user",name,sizeof name)||!json_field(body,(size_t)got,"proof",proof_hex,sizeof proof_hex))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_request\"}");
    uint8_t proof[32],token[16];if(!auth_hex_decode(proof_hex,proof,sizeof proof))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_request\"}");
    esp_fill_random(token,sizeof token);
    unsigned position=0;mesh_auth_result_t res;
    uint32_t station=peer_station(r),now=auth_now_ms(),locked_ms=0;
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    res=mesh_auth_login_station(&s_auth,name,proof,token,station,now,&position);
    if(res==MESH_AUTH_LOCKED)(void)mesh_auth_login_locked(&s_auth,name,station,now,&locked_ms);
    xSemaphoreGive(s_storage_lock);
    if(res==MESH_AUTH_OK){
        char token_hex[MESH_AUTH_TOKEN_CHARS+1];auth_hex_encode(token,sizeof token,token_hex);
        auth_send_cookie(r,token_hex);
        bool admin=false;char who[MESH_AUTH_NAME]="";
        xSemaphoreTake(s_storage_lock,portMAX_DELAY);(void)mesh_auth_session(&s_auth,token_hex,auth_now_ms(),&admin,who);xSemaphoreGive(s_storage_lock);
        char json[96];snprintf(json,sizeof json,"{\"ok\":true,\"user\":\"%s\",\"admin\":%s}",who,admin?"true":"false");
        return send_json(r,200,json);
    }
    if(res==MESH_AUTH_QUEUED){char json[64];snprintf(json,sizeof json,"{\"error\":\"queued\",\"position\":%u}",position);return send_status_json(r,202,"Accepted",json);}
    if(res==MESH_AUTH_FULL)return send_status_json(r,503,"Service Unavailable","{\"error\":\"login_queue_full\"}");
    if(res==MESH_AUTH_LOCKED){unsigned wait=(locked_ms?(locked_ms+999u)/1000u:(MESH_AUTH_LOCK_MS/1000u));if(!wait)wait=1;char value[16],json[96];snprintf(value,sizeof value,"%u",wait);httpd_resp_set_hdr(r,"Retry-After",value);snprintf(json,sizeof json,"{\"error\":\"locked\",\"retry_after_s\":%u}",wait);return send_status_json(r,423,"Locked",json);}
    if(res==MESH_AUTH_NO_CHALLENGE)return send_status_json(r,409,"Conflict","{\"error\":\"challenge_required\"}");
    ESP_LOGW(TAG,"failed login for user %.16s",name);
    return send_status_json(r,401,"Unauthorized","{\"error\":\"invalid_credentials\"}");
}
static esp_err_t logout_handler(httpd_req_t *r)
{
    char token[MESH_AUTH_TOKEN_CHARS+1];
    if(auth_cookie(r,token)){xSemaphoreTake(s_storage_lock,portMAX_DELAY);mesh_auth_logout(&s_auth,token);xSemaphoreGive(s_storage_lock);}
    httpd_resp_set_hdr(r,"Set-Cookie","mr_session=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict");
    return send_json(r,200,"{\"ok\":true}");
}
/* Admin-only: add a normal account. There is no sessionless first-claim; the
 * built-in admin and the optional setup admin cover first-run access. */
static esp_err_t users_handler(httpd_req_t *r)
{
    if(!auth_admin(r,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"admin_required\"}");
    char body[MAX_BODY+1],name[MESH_AUTH_NAME],salt_hex[MESH_AUTH_SALT*2+1],verifier_hex[MESH_AUTH_VERIFIER*2+1];int got=receive_body(r,body);
    if(got<0||!json_field(body,(size_t)got,"user",name,sizeof name)||!json_field(body,(size_t)got,"salt",salt_hex,sizeof salt_hex)||!json_field(body,(size_t)got,"verifier",verifier_hex,sizeof verifier_hex))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_request\"}");
    uint8_t salt[MESH_AUTH_SALT],verifier[MESH_AUTH_VERIFIER];
    if(!auth_hex_decode(salt_hex,salt,sizeof salt)||!auth_hex_decode(verifier_hex,verifier,sizeof verifier))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_request\"}");
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    s_auth_checkpoint=s_auth;
    /* An existing name is a password change, not a create: letting add_user
     * overwrite it here would silently flip its admin flag. */
    bool exists=mesh_auth_user(&s_auth,name)!=NULL;
    bool ok=!exists&&mesh_auth_add_user(&s_auth,name,false,salt,verifier);
    esp_err_t e=auth_save_or_rollback_locked(ok);
    xSemaphoreGive(s_storage_lock);
    if(exists)return send_status_json(r,409,"Conflict","{\"error\":\"user_exists\"}");
    if(!ok)return send_status_json(r,409,"Conflict","{\"error\":\"user_limit_or_invalid_name\"}");
    if(e!=ESP_OK){ESP_LOGE(TAG,"user persistence failed: %s",esp_err_to_name(e));return send_json(r,500,"{\"error\":\"storage_write_failed\"}");}
    return send_json(r,200,"{\"ok\":true,\"admin\":false}");
}
/* Admin-only: who exists, so a factory reset is not the only way to find out.
 * Creation validates the name, so it needs no JSON escaping here. */
static esp_err_t users_list_handler(httpd_req_t *r)
{
    if(!auth_admin(r,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"admin_required\"}");
    /* 8 accounts at about 140 bytes each fit comfortably in 2 KiB. */
    char json[2048];size_t used=0;bool first=true;
    if(!appendf(json,sizeof json,&used,"{\"users\":["))return ESP_ERR_NO_MEM;
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    for(unsigned i=0;i<MESH_AUTH_MAX_USERS;++i){
        const mesh_auth_user_t *u=mesh_auth_user_at(&s_auth,i);
        if(!u||!u->used)continue;
        if(used+200>=sizeof json)break;
        if(!appendf(json,sizeof json,&used,"%s{\"user\":",first?"":",")||
           !json_append_string(json,sizeof json,&used,u->name)||
           !appendf(json,sizeof json,&used,",\"admin\":%s,\"enabled\":%s,\"builtin\":%s,\"display\":",u->admin?"true":"false",u->enabled?"true":"false",u->builtin?"true":"false")||
           !json_append_string(json,sizeof json,&used,u->display)||
           !appendf(json,sizeof json,&used,"}"))break;
        first=false;
    }
    xSemaphoreGive(s_storage_lock);
    if(!appendf(json,sizeof json,&used,"]}"))return ESP_ERR_NO_MEM;
    return send_json(r,200,json);
}
/* Admin-only. The last admin is kept, so this cannot lock the node out of its
 * own admin actions; the removed account loses its sessions immediately. */
static esp_err_t users_remove_handler(httpd_req_t *r)
{
    if(!auth_admin(r,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"admin_required\"}");
    char body[MAX_BODY+1],name[MESH_AUTH_NAME];int got=receive_body(r,body);
    if(got<0||!json_field(body,(size_t)got,"user",name,sizeof name))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_request\"}");
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    s_auth_checkpoint=s_auth;
    const mesh_auth_user_t *u=mesh_auth_user(&s_auth,name);
    bool known=u!=NULL,builtin=known&&u->builtin;
    bool ok=known&&mesh_auth_remove_user(&s_auth,name);
    esp_err_t e=auth_save_or_rollback_locked(ok);
    xSemaphoreGive(s_storage_lock);
    if(!known)return send_status_json(r,404,"Not Found","{\"error\":\"unknown_user\"}");
    if(builtin)return send_status_json(r,409,"Conflict","{\"error\":\"builtin_admin\"}");
    if(!ok)return send_status_json(r,409,"Conflict","{\"error\":\"last_admin\"}");
    if(e!=ESP_OK){ESP_LOGE(TAG,"user removal persistence failed: %s",esp_err_to_name(e));return send_json(r,500,"{\"error\":\"storage_write_failed\"}");}
    return send_json(r,200,"{\"ok\":true}");
}
/* Admin-only: rotate a password. The client sends a fresh salt and verifier, so
 * the password still never crosses the network, and the lockout is cleared. */
static esp_err_t users_password_handler(httpd_req_t *r)
{
    if(!auth_admin(r,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"admin_required\"}");
    char body[MAX_BODY+1],name[MESH_AUTH_NAME],salt_hex[MESH_AUTH_SALT*2+1],verifier_hex[MESH_AUTH_VERIFIER*2+1];int got=receive_body(r,body);
    if(got<0||!json_field(body,(size_t)got,"user",name,sizeof name)||!json_field(body,(size_t)got,"salt",salt_hex,sizeof salt_hex)||!json_field(body,(size_t)got,"verifier",verifier_hex,sizeof verifier_hex))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_request\"}");
    uint8_t salt[MESH_AUTH_SALT],verifier[MESH_AUTH_VERIFIER];
    if(!auth_hex_decode(salt_hex,salt,sizeof salt)||!auth_hex_decode(verifier_hex,verifier,sizeof verifier))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_request\"}");
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    s_auth_checkpoint=s_auth;
    const mesh_auth_user_t *u=mesh_auth_user(&s_auth,name);
    bool known=u!=NULL;
    /* The built-in admin can change its password; the change is saved in NVS. */
    bool ok=known&&mesh_auth_set_verifier(&s_auth,name,salt,verifier);
    esp_err_t e=auth_save_or_rollback_locked(ok);
    xSemaphoreGive(s_storage_lock);
    if(!known)return send_status_json(r,404,"Not Found","{\"error\":\"unknown_user\"}");
    if(e!=ESP_OK){ESP_LOGE(TAG,"password persistence failed: %s",esp_err_to_name(e));return send_json(r,500,"{\"error\":\"storage_write_failed\"}");}
    return send_json(r,200,"{\"ok\":true}");
}

static esp_err_t registration_save_locked(void)
{
    nvs_handle_t h=0;esp_err_t e=nvs_open(NVS_NS,NVS_READWRITE,&h);
    if(e==ESP_OK)e=nvs_set_u8(h,"self_reg",s_registration_open?1:0);
    if(e==ESP_OK)e=nvs_commit(h);
    if(h)nvs_close(h);
    return e;
}
/* Admin-only: open or close self-registration. */
static esp_err_t registration_handler(httpd_req_t *r)
{
    if(!auth_admin(r,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"admin_required\"}");
    char body[MAX_BODY+1],value[8];int got=receive_body(r,body);
    if(got<0||!json_field(body,(size_t)got,"open",value,sizeof value))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_request\"}");
    bool open=!strcmp(value,"true")||!strcmp(value,"1");
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    bool previous=s_registration_open;s_registration_open=open;
    esp_err_t e=registration_save_locked();
    if(e!=ESP_OK)s_registration_open=previous;   /* never report a setting NVS refused */
    xSemaphoreGive(s_storage_lock);
    if(e!=ESP_OK){ESP_LOGE(TAG,"registration setting persistence failed: %s",esp_err_to_name(e));return send_json(r,500,"{\"error\":\"storage_write_failed\"}");}
    return send_json(r,200,open?"{\"ok\":true,\"open\":true}":"{\"ok\":true,\"open\":false}");
}
/* Self-service signup, only while an admin has it open. The new account is a
 * plain user: an admin role is never granted without an admin session. */
static esp_err_t register_handler(httpd_req_t *r)
{
    char body[MAX_BODY+1],name[MESH_AUTH_NAME],salt_hex[MESH_AUTH_SALT*2+1],verifier_hex[MESH_AUTH_VERIFIER*2+1];int got=receive_body(r,body);
    if(got<0||!json_field(body,(size_t)got,"user",name,sizeof name)||!json_field(body,(size_t)got,"salt",salt_hex,sizeof salt_hex)||!json_field(body,(size_t)got,"verifier",verifier_hex,sizeof verifier_hex))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_request\"}");
    uint8_t salt[MESH_AUTH_SALT],verifier[MESH_AUTH_VERIFIER];
    if(!auth_hex_decode(salt_hex,salt,sizeof salt)||!auth_hex_decode(verifier_hex,verifier,sizeof verifier))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_request\"}");
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    s_auth_checkpoint=s_auth;
    bool open=s_registration_open;
    bool exists=mesh_auth_user(&s_auth,name)!=NULL;
    bool ok=open&&!exists&&mesh_auth_add_user(&s_auth,name,false,salt,verifier);
    esp_err_t e=auth_save_or_rollback_locked(ok);
    xSemaphoreGive(s_storage_lock);
    if(!open)return send_status_json(r,403,"Forbidden","{\"error\":\"registration_closed\"}");
    if(exists)return send_status_json(r,409,"Conflict","{\"error\":\"user_exists\"}");
    if(!ok)return send_status_json(r,409,"Conflict","{\"error\":\"user_limit_or_invalid_name\"}");
    if(e!=ESP_OK){ESP_LOGE(TAG,"account persistence failed: %s",esp_err_to_name(e));return send_json(r,500,"{\"error\":\"storage_write_failed\"}");}
    return send_json(r,200,"{\"ok\":true,\"admin\":false}");
}
/* Admin-only: disable or re-enable an account. Disabling ends its sessions. */
static esp_err_t users_enable_handler(httpd_req_t *r)
{
    if(!auth_admin(r,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"admin_required\"}");
    char body[MAX_BODY+1],name[MESH_AUTH_NAME],value[8];int got=receive_body(r,body);
    if(got<0||!json_field(body,(size_t)got,"user",name,sizeof name)||!json_field(body,(size_t)got,"enabled",value,sizeof value))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_request\"}");
    bool enable=!strcmp(value,"true")||!strcmp(value,"1");
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    s_auth_checkpoint=s_auth;
    const mesh_auth_user_t *u=mesh_auth_user(&s_auth,name);
    bool known=u!=NULL,builtin=known&&u->builtin;
    bool ok=known&&mesh_auth_set_enabled(&s_auth,name,enable);
    esp_err_t e=auth_save_or_rollback_locked(ok);
    xSemaphoreGive(s_storage_lock);
    if(!known)return send_status_json(r,404,"Not Found","{\"error\":\"unknown_user\"}");
    if(builtin)return send_status_json(r,409,"Conflict","{\"error\":\"builtin_admin\"}");
    if(!ok)return send_status_json(r,409,"Conflict","{\"error\":\"last_admin\"}");
    if(e!=ESP_OK){ESP_LOGE(TAG,"account enable persistence failed: %s",esp_err_to_name(e));return send_json(r,500,"{\"error\":\"storage_write_failed\"}");}
    return send_json(r,200,"{\"ok\":true}");
}
/* Admin-only: promote or demote. The change ends that account's sessions so no
 * live token keeps the role it was opened with. */
static esp_err_t users_role_handler(httpd_req_t *r)
{
    if(!auth_admin(r,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"admin_required\"}");
    char body[MAX_BODY+1],name[MESH_AUTH_NAME],value[8];int got=receive_body(r,body);
    if(got<0||!json_field(body,(size_t)got,"user",name,sizeof name)||!json_field(body,(size_t)got,"admin",value,sizeof value))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_request\"}");
    bool make_admin=!strcmp(value,"true")||!strcmp(value,"1");
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    s_auth_checkpoint=s_auth;
    const mesh_auth_user_t *u=mesh_auth_user(&s_auth,name);
    bool known=u!=NULL,builtin=known&&u->builtin;
    bool ok=known&&mesh_auth_set_admin(&s_auth,name,make_admin);
    esp_err_t e=auth_save_or_rollback_locked(ok);
    xSemaphoreGive(s_storage_lock);
    if(!known)return send_status_json(r,404,"Not Found","{\"error\":\"unknown_user\"}");
    if(builtin)return send_status_json(r,409,"Conflict","{\"error\":\"builtin_admin\"}");
    if(!ok)return send_status_json(r,409,"Conflict","{\"error\":\"last_admin\"}");
    if(e!=ESP_OK){ESP_LOGE(TAG,"role persistence failed: %s",esp_err_to_name(e));return send_json(r,500,"{\"error\":\"storage_write_failed\"}");}
    return send_json(r,200,"{\"ok\":true}");
}
/* Admin-only: the name an account sends under, validated like a node name. */
static esp_err_t users_display_handler(httpd_req_t *r)
{
    if(!auth_admin(r,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"admin_required\"}");
    char body[MAX_BODY+1],name[MESH_AUTH_NAME],display[MESH_AUTH_DISPLAY];int got=receive_body(r,body);
    if(got<0||!json_field(body,(size_t)got,"user",name,sizeof name)||!json_field(body,(size_t)got,"display_name",display,sizeof display))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_request\"}");
    trim_name(display);
    if(*display&&!name_valid(display,strlen(display)))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_display_name\"}");
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    s_auth_checkpoint=s_auth;
    const mesh_auth_user_t *u=mesh_auth_user(&s_auth,name);
    bool known=u!=NULL,builtin=known&&u->builtin;
    bool ok=known&&mesh_auth_set_display(&s_auth,name,display);
    esp_err_t e=auth_save_or_rollback_locked(ok);
    xSemaphoreGive(s_storage_lock);
    if(!known)return send_status_json(r,404,"Not Found","{\"error\":\"unknown_user\"}");
    if(builtin)return send_status_json(r,409,"Conflict","{\"error\":\"builtin_admin\"}");
    if(e!=ESP_OK){ESP_LOGE(TAG,"display name persistence failed: %s",esp_err_to_name(e));return send_json(r,500,"{\"error\":\"storage_write_failed\"}");}
    return send_json(r,200,"{\"ok\":true}");
}
/* Read-only radio configuration. Frequency and power are changed over USB only:
 * a wrong value set over Wi-Fi could take the node off the mesh unnoticed. */
static esp_err_t radio_handler(httpd_req_t *r)
{
    if(!auth_require(r,NULL,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"login_required\"}");
    mesh_radio_settings_t cfg;char fingerprint[sizeof(s_key_fingerprint)];
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    cfg=s_radio_settings;snprintf(fingerprint,sizeof fingerprint,"%s",s_key_fingerprint);
    xSemaphoreGive(s_storage_lock);
    char json[192];
    snprintf(json,sizeof json,"{\"frequency_hz\":%u,\"power_dbm\":%u,\"spreading_factor\":7,\"bandwidth_khz\":125,\"key_fingerprint\":\"%s\"}",
        (unsigned)cfg.frequency_hz,(unsigned)cfg.power_dbm,fingerprint);
    return send_json(r,200,json);
}
/* Admin-only: the session cap is configurable 4-8 and survives a reboot. */
static esp_err_t auth_cap_handler(httpd_req_t *r)
{
    if(!auth_admin(r,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"admin_required\"}");
    char body[MAX_BODY+1],value[8];int got=receive_body(r,body);
    if(got<0||!json_field(body,(size_t)got,"cap",value,sizeof value))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_request\"}");
    char *end=NULL;unsigned long cap=strtoul(value,&end,10);
    if(!end||*end||cap<4||cap>MESH_AUTH_MAX_SESSIONS)return send_status_json(r,400,"Bad Request","{\"error\":\"cap_out_of_range\"}");
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    unsigned previous=s_auth.cap;
    unsigned applied=mesh_auth_set_cap(&s_auth,(unsigned)cap);
    nvs_handle_t h=0;esp_err_t e=nvs_open(NVS_NS,NVS_READWRITE,&h);
    if(e==ESP_OK){e=nvs_set_u8(h,"session_cap",(uint8_t)applied);if(e==ESP_OK)e=nvs_commit(h);nvs_close(h);}
    if(e!=ESP_OK)(void)mesh_auth_set_cap(&s_auth,previous);
    xSemaphoreGive(s_storage_lock);
    if(e!=ESP_OK){ESP_LOGE(TAG,"session cap persistence failed: %s",esp_err_to_name(e));return send_json(r,500,"{\"error\":\"storage_write_failed\"}");}
    char json[48];snprintf(json,sizeof json,"{\"ok\":true,\"cap\":%u}",applied);
    return send_json(r,200,json);
}
/* Admin-only: clears the RAM chat log every browser sees. The SD archive is
 * left alone, because deleting that is a separate and irreversible decision. */
static esp_err_t history_clear_handler(httpd_req_t *r)
{
    if(!auth_admin(r,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"admin_required\"}");
    char body[MAX_BODY+1];
    if(r->content_len>MAX_BODY||(r->content_len>0&&receive_body(r,body)<0))return send_status_json(r,400,"Bad Request","{\"error\":\"invalid_request\"}");
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    memset(s_history,0,sizeof s_history);
    portENTER_CRITICAL(&s_status_mux);memset(s_outbound,0,sizeof s_outbound);portEXIT_CRITICAL(&s_status_mux);
    /* Every browser cursor is now ahead of the node, which is its reset signal. */
    s_sequence=0;
    xSemaphoreGive(s_storage_lock);
    return send_json(r,200,"{\"ok\":true}");
}

static esp_err_t name_handler(httpd_req_t *r)
{
    if(!auth_admin(r,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"admin_required\"}");
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);bool configured=s_boot_state==MESH_BOOT_CONFIGURED&&!s_factory_reset_pending;xSemaphoreGive(s_storage_lock);
    if(!configured)return send_json(r,409,"{\"error\":\"setup_required\"}");
    char body[MAX_BODY+1],new_name[MESH_MAX_NAME_BYTES+1];int got=receive_body(r,body);
    if(got<0||!json_field(body,(size_t)got,"display_name",new_name,sizeof(new_name)))return send_json(r,400,"{\"error\":\"invalid_display_name\"}");
    trim_name(new_name);
    if(mesh_name_reserved(new_name,strlen(new_name)))return send_json(r,400,"{\"error\":\"reserved_name\"}");
    if(!name_valid(new_name,strlen(new_name)))return send_json(r,400,"{\"error\":\"invalid_display_name\"}");
    /* The admin session is the real guard; the allowance still bounds retries. */
    uint32_t retry_ms=0;
    if(!mesh_rl_allow(&s_name_ratelimit,peer_station(r),(uint32_t)(esp_timer_get_time()/1000),&retry_ms)){
        unsigned wait=(retry_ms+999u)/1000u;if(!wait)wait=1;
        char value[16],json[96];snprintf(value,sizeof(value),"%u",wait);
        snprintf(json,sizeof(json),"{\"error\":\"rate_limited\",\"retry_after_s\":%u}",wait);
        httpd_resp_set_hdr(r,"Retry-After",value);return send_status_json(r,429,"Too Many Requests",json);
    }
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);if(s_factory_reset_pending){xSemaphoreGive(s_storage_lock);return send_json(r,409,"{\"error\":\"factory_reset_running\"}");}nvs_handle_t h=0; esp_err_t e=nvs_open(NVS_NS,NVS_READWRITE,&h);
    if(e==ESP_OK)e=nvs_set_str(h,"display_name",new_name);
    if(e==ESP_OK)e=nvs_commit(h);
    if(e==ESP_OK)nvs_close(h); else if(h)nvs_close(h);
    if(e==ESP_OK)snprintf(s_name,sizeof(s_name),"%s",new_name);
    xSemaphoreGive(s_storage_lock);
    if(e!=ESP_OK)return send_json(r,500,"{\"error\":\"storage_write_failed\"}");
    char json[96];snprintf(json,sizeof(json),"{\"ok\":true,\"max_message_bytes\":%u}",(unsigned)mesh_web_max_message_bytes());return send_json(r,200,json);
}
static esp_err_t index_handler(httpd_req_t *r)
{
    httpd_resp_set_type(r,"text/html; charset=utf-8"); httpd_resp_set_hdr(r,"Content-Encoding","gzip");
    return httpd_resp_send(r,(const char *)web_app_gz,(ssize_t)web_app_gz_size);
}
/* Only ever picks a history slot: held mail lives in NVS with its own cap, so
 * pressure here cannot evict a pending message, and holding one cannot evict a
 * history row. */
static int history_slot_locked(void)
{
    int candidate=-1;for(size_t i=0;i<HISTORY_CAPACITY;++i)if(!s_history[i].used)return(int)i;
    for(size_t i=0;i<HISTORY_CAPACITY;++i){history_record_t *m=&s_history[i];bool active=m->outgoing&&(strcmp(m->status,"Provisional")==0||strcmp(m->status,"Sending")==0||strcmp(m->status,"Sent, awaiting confirmation")==0);if(!active&&(candidate<0||m->time_ms<s_history[candidate].time_ms))candidate=(int)i;}
    return candidate;
}
uint32_t mesh_web_reserve_outbound(const char *destination,const char *to,const char *text,const char *name,const char *owner)
{
    uint32_t handle=0;int history_slot;size_t status_slot=STATUS_CAPACITY;
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);history_slot=history_slot_locked();
    if(history_slot>=0){portENTER_CRITICAL(&s_status_mux);for(size_t i=0;i<STATUS_CAPACITY;++i)if(!s_outbound[i].used){status_slot=i;break;}
        if(status_slot<STATUS_CAPACITY){for(size_t attempt=0;attempt<STATUS_CAPACITY+3;++attempt){if(++s_next_handle==0)++s_next_handle;if(s_next_handle>=UINT32_MAX-1)continue;bool in_use=false;for(size_t i=0;i<STATUS_CAPACITY;++i)if(s_outbound[i].used&&s_outbound[i].handle==s_next_handle){in_use=true;break;}if(!in_use){handle=s_next_handle;break;}}if(handle)s_outbound[status_slot]=(outbound_status_t){.used=true,.handle=handle,.state=STATUS_QUEUED};else status_slot=STATUS_CAPACITY;}portEXIT_CRITICAL(&s_status_mux);}
    if(handle){history_record_t *m=&s_history[history_slot];memset(m,0,sizeof(*m));m->used=m->outgoing=true;m->broadcast=mesh_node_id_is_broadcast(destination);m->handle=handle;m->origin_boot_id=s_boot_id;snprintf(m->source,sizeof(m->source),"%s",s_node_id);snprintf(m->destination,sizeof(m->destination),"%s",destination);snprintf(m->to,sizeof(m->to),"%s",to?to:"");snprintf(m->name,sizeof(m->name),"%s",name);snprintf(m->text,sizeof(m->text),"%s",text);snprintf(m->owner,sizeof(m->owner),"%s",owner?owner:"");snprintf(m->status,sizeof(m->status),"Provisional");m->time_ms=(uint64_t)(esp_timer_get_time()/1000);}
    xSemaphoreGive(s_storage_lock);return handle?handle:(history_slot<0?UINT32_MAX:UINT32_MAX-1);
}
bool mesh_web_bind_outbound(uint32_t handle,uint32_t id,bool broadcast)
{
    bool found=false;xSemaphoreTake(s_storage_lock,portMAX_DELAY);portENTER_CRITICAL(&s_status_mux);for(size_t i=0;i<STATUS_CAPACITY;++i)if(s_outbound[i].used&&s_outbound[i].handle==handle&&!s_outbound[i].id){s_outbound[i].id=id;s_outbound[i].broadcast=broadcast;found=true;break;}portEXIT_CRITICAL(&s_status_mux);if(found)for(size_t i=0;i<HISTORY_CAPACITY;++i)if(s_history[i].used&&s_history[i].handle==handle){s_history[i].id=id;s_history[i].broadcast=broadcast;break;}xSemaphoreGive(s_storage_lock);return found;
}
void mesh_web_cancel_outbound(uint32_t handle)
{
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);for(size_t i=0;i<HISTORY_CAPACITY;++i)if(s_history[i].used&&s_history[i].handle==handle)memset(&s_history[i],0,sizeof(s_history[i]));portENTER_CRITICAL(&s_status_mux);for(size_t i=0;i<STATUS_CAPACITY;++i)if(s_outbound[i].used&&s_outbound[i].handle==handle)memset(&s_outbound[i],0,sizeof(s_outbound[i]));portEXIT_CRITICAL(&s_status_mux);xSemaphoreGive(s_storage_lock);
}
void mesh_web_finalize_outbound(uint32_t handle)
{
    history_record_t copy={0};xSemaphoreTake(s_storage_lock,portMAX_DELAY);for(size_t i=0;i<HISTORY_CAPACITY;++i)if(s_history[i].used&&s_history[i].handle==handle){s_history[i].visible=true;if(!strcmp(s_history[i].status,"Provisional"))snprintf(s_history[i].status,sizeof(s_history[i].status),"Sending");s_history[i].seq=next_sequence_locked();copy=s_history[i];break;}xSemaphoreGive(s_storage_lock);if(copy.used)(void)submit_history_record(&copy);
}
static void store_task(void *unused)
{
    (void)unused;store_event_t e;
    for(;;){BaseType_t got=xQueueReceive(s_store_events,&e,pdMS_TO_TICKS(100));xSemaphoreTake(s_storage_lock,portMAX_DELAY);
        history_record_t incoming={0};
        if(got==pdTRUE&&e.type==STORE_INCOMING){
            for(size_t i=0;i<HISTORY_CAPACITY;++i){history_record_t *m=&s_history[i];if(m->used&&m->recovered&&!m->outgoing&&!strcmp(m->source,e.source)&&!strcmp(m->destination,e.destination)&&!strcmp(m->name,e.name)&&!strcmp(m->text,e.text)){m->recovered=false;m->id=e.id;m->read=false;m->origin_boot_id=s_boot_id;snprintf(m->status,sizeof(m->status),"Received");m->time_ms=(uint64_t)(esp_timer_get_time()/1000);m->seq=next_sequence_locked();incoming=*m;break;}}
            if(!incoming.used){int slot=history_slot_locked();if(slot<0){++s_history_drops;ESP_LOGW(TAG,"incoming message dropped because history has no eligible slot");}else{history_record_t *m=&s_history[slot];memset(m,0,sizeof(*m));m->used=m->visible=true;m->id=e.id;m->origin_boot_id=s_boot_id;m->broadcast=mesh_node_id_is_broadcast(e.destination);snprintf(m->source,sizeof(m->source),"%s",e.source);snprintf(m->destination,sizeof(m->destination),"%s",e.destination);snprintf(m->to,sizeof(m->to),"%s",e.to);snprintf(m->from,sizeof(m->from),"%s",e.from);snprintf(m->owner,sizeof(m->owner),"%s",e.owner);snprintf(m->name,sizeof(m->name),"%s",e.name);snprintf(m->text,sizeof(m->text),"%s",e.text);snprintf(m->status,sizeof(m->status),"Received");m->time_ms=(uint64_t)(esp_timer_get_time()/1000);m->seq=next_sequence_locked();incoming=*m;}}
        }
        reconcile_statuses_locked();
        xSemaphoreGive(s_storage_lock);
        if(incoming.used)(void)submit_history_record(&incoming);
        mesh_storage_message_t recovered;
        if(mesh_storage_load_recent(&recovered,0)){
            bool duplicate=false;int slot=-1;bool outgoing=!strcmp(recovered.direction,"outgoing");
            xSemaphoreTake(s_storage_lock,portMAX_DELAY);
            for(size_t i=0;i<HISTORY_CAPACITY;++i){history_record_t *m=&s_history[i];if(!m->used){if(slot<0)slot=(int)i;continue;}if(m->outgoing==outgoing&&(!outgoing||m->origin_boot_id==recovered.record_boot_id)&&m->id==recovered.msg_id&&!strcmp(m->source,recovered.source)&&!strcmp(m->destination,recovered.destination)&&!strcmp(m->name,recovered.name)&&!strcmp(m->text,recovered.text)){duplicate=true;break;}}
            if(!duplicate&&slot>=0){history_record_t *m=&s_history[slot];memset(m,0,sizeof(*m));m->used=m->visible=m->recovered=true;m->origin_boot_id=recovered.record_boot_id;m->outgoing=outgoing;m->broadcast=!strcmp(recovered.kind,"broadcast");m->id=recovered.msg_id;strcpy(m->source,recovered.source);strcpy(m->destination,recovered.destination);strcpy(m->to,recovered.recipient);memcpy(m->from,recovered.sender,sizeof(m->from));m->from[sizeof(m->from)-1]=0;memcpy(m->owner,recovered.owner,sizeof(m->owner));m->owner[sizeof(m->owner)-1]=0;strcpy(m->name,recovered.name);strcpy(m->text,recovered.text);strcpy(m->status,recovered.status);m->time_ms=(uint64_t)(esp_timer_get_time()/1000);m->seq=next_sequence_locked();}
            xSemaphoreGive(s_storage_lock);
            if(duplicate||slot>=0)mesh_storage_ack_recovery(&recovered);else mesh_storage_defer_recovery(&recovered);
        }
    }
}
static mesh_web_neighbours_t s_neighbours_source;
void mesh_web_set_neighbours_source(mesh_web_neighbours_t source){s_neighbours_source=source;}
static mesh_web_airtime_t s_airtime_source;
void mesh_web_set_airtime_source(mesh_web_airtime_t source){s_airtime_source=source;}
static mesh_web_routes_t s_routes_source;
void mesh_web_set_route_source(mesh_web_routes_t source){s_routes_source=source;}
static mesh_web_receipt_fn_t s_receipt_source;
void mesh_web_set_receipt_source(mesh_web_receipt_fn_t source){s_receipt_source=source;}
static mesh_web_accounts_t s_accounts_source;
void mesh_web_set_accounts_source(mesh_web_accounts_t source){s_accounts_source=source;}
/* Signed-in accounts can list local accounts and known peer accounts, so a DM
 * recipient can be picked instead of typed as user@node. */
static esp_err_t accounts_handler(httpd_req_t *r)
{
    if(!auth_require(r,NULL,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"login_required\"}");
    mesh_web_account_t rows[MESH_WEB_ACCOUNTS_KNOWN_MAX];size_t count=0;
    char self_id[5]="";uint16_t self_node=0;
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);snprintf(self_id,sizeof self_id,"%s",s_node_id);self_node=(uint16_t)strtoul(self_id,NULL,10);
    for(unsigned i=0;i<MESH_AUTH_MAX_USERS&&count<MESH_WEB_ACCOUNTS_KNOWN_MAX;++i){const mesh_auth_user_t *u=mesh_auth_user_at(&s_auth,i);if(u&&u->used&&u->enabled){rows[count].node=self_node;snprintf(rows[count].user,sizeof rows[count].user,"%s",u->name);snprintf(rows[count].display,sizeof rows[count].display,"%s",u->display);count++;}}
    xSemaphoreGive(s_storage_lock);
    if(s_accounts_source){mesh_web_account_t remote[MESH_WEB_ACCOUNTS_KNOWN_MAX];size_t rn=s_accounts_source(remote,MESH_WEB_ACCOUNTS_KNOWN_MAX);for(size_t i=0;i<rn&&count<MESH_WEB_ACCOUNTS_KNOWN_MAX;++i)rows[count++]=remote[i];}
    char json[2048];size_t used=0;if(!appendf(json,sizeof json,&used,"{\"accounts\":["))return ESP_ERR_NO_MEM;
    for(size_t i=0;i<count;++i){char address[MESH_AUTH_NAME+MESH_V3_MAX_TO_BYTES+2];snprintf(address,sizeof address,"%s@%u",rows[i].user,(unsigned)rows[i].node);if(i&&!appendf(json,sizeof json,&used,","))return ESP_ERR_NO_MEM;
        if(!appendf(json,sizeof json,&used,"{\"address\":")||!json_append_string(json,sizeof json,&used,address)||!appendf(json,sizeof json,&used,",\"user\":")||!json_append_string(json,sizeof json,&used,rows[i].user)||!appendf(json,sizeof json,&used,",\"node\":%u,\"display\":",(unsigned)rows[i].node)||!json_append_string(json,sizeof json,&used,rows[i].display)||!appendf(json,sizeof json,&used,"}"))return ESP_ERR_NO_MEM;}
    if(!appendf(json,sizeof json,&used,"]}"))return ESP_ERR_NO_MEM;
    return send_json(r,200,json);
}
/* Rows are already the live ones: the caller filters by silence. */
static esp_err_t neighbours_handler(httpd_req_t *r)
{
    if(!auth_require(r,NULL,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"login_required\"}");
    mesh_web_neighbour_t rows[MESH_WEB_NEIGHBOURS_MAX];
    size_t count=s_neighbours_source?s_neighbours_source(rows,MESH_WEB_NEIGHBOURS_MAX):0;
    /* A row with a 23-byte account and both flags is under 112 bytes; the
     * capacity check below turns anything longer into an error, not a write. */
    char json[MESH_WEB_NEIGHBOURS_MAX*112+8];
    size_t u=0;
    json[u++]='[';
    for(size_t i=0;i<count;++i){
        int n=snprintf(json+u,sizeof(json)-u,"%s{\"node\":%u,\"rssi\":%d,\"bars\":%u,\"two_way\":%s,\"user\":\"%s\",\"verified\":%s}",i?",":"",(unsigned)rows[i].node,(int)rows[i].rssi_dbm,(unsigned)rows[i].bars,rows[i].two_way?"true":"false",rows[i].user,rows[i].identity_verified?"true":"false");
        if(n<0||(size_t)n>=sizeof(json)-u)return ESP_ERR_NO_MEM;
        u+=(size_t)n;
    }
    if(u+2>sizeof(json))return ESP_ERR_NO_MEM;
    memcpy(json+u,"]",2);
    return send_json(r,200,json);
}
static uint32_t time_now_epoch(void)
{
    return s_time_synced ? mesh_rtc_advance(s_time_epoch, s_time_base_us, (uint64_t)esp_timer_get_time()) : 0;
}
static esp_err_t time_handler(httpd_req_t *r)
{
    if(!auth_require(r,NULL,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"login_required\"}");
    char json[96];
    snprintf(json, sizeof json, "{\"synced\":%s,\"source\":\"%s\",\"epoch\":%u}",
             s_time_synced ? "true" : "false", s_time_from_rtc ? "rtc" : s_time_synced ? "phone" : "none",
             (unsigned)time_now_epoch());
    return send_json(r, 200, json);
}
static esp_err_t time_set_handler(httpd_req_t *r)
{
    if (!auth_require(r, NULL, NULL)) return send_status_json(r, 401, "Unauthorized", "{\"error\":\"login_required\"}");
    char body[MAX_BODY + 1];
    if (receive_body(r, body) < 0) return send_json(r, 400, "{\"error\":\"invalid_request\"}");
    char *p = strstr(body, "\"epoch\"");
    if (!p) return send_json(r, 400, "{\"error\":\"invalid_request\"}");
    p += 7;
    while (*p == ' ' || *p == ':' || *p == '\t') ++p;
    char *end = NULL;
    unsigned long long epoch = strtoull(p, &end, 10);
    if (end == p || epoch < 1577836800ULL || epoch >= 4102444800ULL)
        return send_json(r, 400, "{\"error\":\"invalid_time\"}");
    /* With an RTC present the write must succeed before the software clock moves;
     * without one the phone-provided clock is all there is. */
    bool rtc_present = mesh_rtc_present();
    if (rtc_present && !mesh_rtc_write((uint32_t)epoch))
        return send_status_json(r, 500, "Internal Server Error", "{\"error\":\"rtc_write_failed\"}");
    s_time_epoch = (uint32_t)epoch;
    s_time_base_us = (uint64_t)esp_timer_get_time();
    s_time_synced = true;
    if (rtc_present) s_time_from_rtc = true;
    return time_handler(r);
}
static esp_err_t routes_handler(httpd_req_t *r)
{
    if(!auth_require(r,NULL,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"login_required\"}");
    mesh_route_entry_t rows[MESH_ROUTE_TABLE_SIZE];
    size_t count=s_routes_source?s_routes_source(rows,MESH_ROUTE_TABLE_SIZE):0;
    char json[MESH_ROUTE_TABLE_SIZE*240+8];
    size_t u=0;
    json[u++]='[';
    for(size_t i=0;i<count;++i){
        int n=snprintf(json+u,sizeof(json)-u,"%s{\"destination\":%u,\"links\":[",i?",":"",(unsigned)rows[i].origin);
        if(n<0||(size_t)n>=sizeof(json)-u)return ESP_ERR_NO_MEM;
        u+=(size_t)n;
        for(unsigned j=0;j<rows[i].num_links&&j<MESH_ROUTE_MAX_LINKS;++j){
            n=snprintf(json+u,sizeof(json)-u,"%s[%u,%u,%u]",j?",":"",(unsigned)rows[i].links[j].neighbor,(unsigned)rows[i].links[j].cost,(unsigned)rows[i].links[j].flags);
            if(n<0||(size_t)n>=sizeof(json)-u)return ESP_ERR_NO_MEM;
            u+=(size_t)n;
        }
        n=snprintf(json+u,sizeof(json)-u,"]}");
        if(n<0||(size_t)n>=sizeof(json)-u)return ESP_ERR_NO_MEM;
        u+=(size_t)n;
    }
    if(u+2>sizeof(json))return ESP_ERR_NO_MEM;
    memcpy(json+u,"]",2);
    return send_json(r,200,json);
}
static esp_err_t receipts_handler(httpd_req_t *r)
{
    if(!auth_admin(r,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"admin_required\"}");
    char body[MAX_BODY+1];int got=receive_body(r,body);
    if(got<0)return send_json(r,400,"{\"error\":\"invalid_request\"}");
    char *p=strstr(body,"\"enabled\"");
    if(!p)return send_json(r,400,"{\"error\":\"invalid_request\"}");
    p+=9;while(*p==' '||*p==':'||*p=='\t')++p;
    s_read_receipts=strncmp(p,"true",4)==0;
    return send_json(r,200,s_read_receipts?"{\"ok\":true,\"enabled\":true}":"{\"ok\":true,\"enabled\":false}");
}
static bool history_for_viewer(const history_record_t *m,const char *viewer,bool admin)
{
    (void)admin;
    return mesh_message_visible(viewer,m->broadcast,m->outgoing,m->owner,m->to);
}
static esp_err_t read_handler(httpd_req_t *r)
{
    char viewer[MESH_AUTH_NAME]="";bool admin=false;
    if(!auth_require(r,viewer,&admin))return send_status_json(r,401,"Unauthorized","{\"error\":\"login_required\"}");
    char body[MAX_BODY+1],seqs[128];
    int got=receive_body(r,body);
    if(got<0||!json_field(body,(size_t)got,"seq",seqs,sizeof seqs))return send_json(r,400,"{\"error\":\"invalid_request\"}");
    char *p=seqs;
    while(*p){
        char *end=NULL;unsigned long seq=strtoul(p,&end,10);
        if(end==p)break;
        p=end;if(*p==',')++p;
        if(!seq||seq>UINT32_MAX)continue;
        history_record_t copy={0};
        xSemaphoreTake(s_storage_lock,portMAX_DELAY);
        for(size_t i=0;i<HISTORY_CAPACITY;++i){
            history_record_t *m=&s_history[i];
            if(!m->used||m->outgoing||m->seq!=(uint32_t)seq||m->read||!history_for_viewer(m,viewer,admin))continue;
            m->read=true;m->seq=next_sequence_locked();copy=*m;break;
        }
        xSemaphoreGive(s_storage_lock);
        if(copy.used&&s_receipt_source){
            uint16_t sender=(uint16_t)strtoul(copy.source,NULL,10);
            if(sender&&copy.id)(void)s_receipt_source(sender,copy.id,viewer,admin,true);
        }
    }
    return send_json(r,200,"{\"ok\":true}");
}
static esp_err_t messages_handler(httpd_req_t *r)
{
    s_last_poll_s=(uint32_t)(esp_timer_get_time()/1000000);
    char viewer[MESH_AUTH_NAME]="";bool viewer_admin=false;
    if(!auth_require(r,viewer,&viewer_admin))return send_status_json(r,401,"Unauthorized","{\"error\":\"login_required\"}");
    /* A signed-in account sees broadcasts and only its own private mail. */
    char query[32];uint32_t since=0;if(httpd_req_get_url_query_str(r,query,sizeof(query))==ESP_OK){char value[16];if(httpd_query_key_value(query,"since",value,sizeof(value))==ESP_OK){char *end;unsigned long v=strtoul(value,&end,10);if(*end||v>UINT32_MAX)return send_json(r,400,"{\"error\":\"invalid_sequence\"}");since=(uint32_t)v;}}
    history_record_t copy[8];size_t count=0;uint32_t current;bool reset;
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);reconcile_statuses_locked();current=s_sequence;reset=since>current;
    if(!reset){for(size_t i=0;i<HISTORY_CAPACITY&&count<8;++i)if(s_history[i].used&&s_history[i].visible&&s_history[i].seq>since&&history_for_viewer(&s_history[i],viewer,viewer_admin))copy[count++]=s_history[i];}
    xSemaphoreGive(s_storage_lock);
    for(size_t i=1;i<count;++i){history_record_t item=copy[i];size_t j=i;while(j&&copy[j-1].seq>item.seq){copy[j]=copy[j-1];--j;}copy[j]=item;}
    uint32_t cursor=count==8?copy[count-1].seq:current;
    char json[4096];size_t used=(size_t)snprintf(json,sizeof(json),"{\"sequence\":%u,\"current_sequence\":%u,\"reset\":%s,\"more\":%s,\"messages\":[",(unsigned)cursor,(unsigned)current,reset?"true":"false",count==8?"true":"false");
    for(size_t i=0;i<count;++i){history_record_t *m=&copy[i];if(i)json[used++]=',';int n=snprintf(json+used,sizeof(json)-used,"{\"seq\":%u,\"id\":%u,\"handle\":%u,\"time_ms\":%llu,\"outgoing\":%s,\"source\":",(unsigned)m->seq,(unsigned)m->id,(unsigned)m->handle,(unsigned long long)m->time_ms,m->outgoing?"true":"false");used+=(size_t)n;
        if(!json_append_string(json,sizeof(json),&used,m->source))return ESP_ERR_NO_MEM;
        strcat(json+used,",\"destination\":");used+=strlen(",\"destination\":");if(!json_append_string(json,sizeof(json),&used,m->destination))return ESP_ERR_NO_MEM;
        n=snprintf(json+used,sizeof(json)-used,",\"broadcast\":%s",m->broadcast?"true":"false");if(n<0||(size_t)n>=sizeof(json)-used)return ESP_ERR_NO_MEM;used+=(size_t)n;
        strcat(json+used,",\"to\":");used+=strlen(",\"to\":");if(!json_append_string(json,sizeof(json),&used,m->to))return ESP_ERR_NO_MEM;
        strcat(json+used,",\"from\":");used+=strlen(",\"from\":");if(!json_append_string(json,sizeof(json),&used,m->from))return ESP_ERR_NO_MEM;
        n=snprintf(json+used,sizeof(json)-used,",\"sealed\":%s",!m->broadcast?"true":"false");if(n<0||(size_t)n>=sizeof(json)-used)return ESP_ERR_NO_MEM;used+=(size_t)n;
        strcat(json+used,",\"name\":");used+=strlen(",\"name\":");if(!json_append_string(json,sizeof(json),&used,m->name))return ESP_ERR_NO_MEM;
        strcat(json+used,",\"text\":");used+=strlen(",\"text\":");if(!json_append_string(json,sizeof(json),&used,m->text))return ESP_ERR_NO_MEM;
        strcat(json+used,",\"status\":");used+=strlen(",\"status\":");if(!json_append_string(json,sizeof(json),&used,m->status))return ESP_ERR_NO_MEM;
        strcat(json+used,",\"origin\":");used+=strlen(",\"origin\":");if(!json_append_string(json,sizeof(json),&used,m->recovered?"recovered":"ram"))return ESP_ERR_NO_MEM;
        n=snprintf(json+used,sizeof(json)-used,",\"unconfirmed\":%s",m->recovered&&m->outgoing&&strcmp(m->status,"Delivered")?"true":"false");if(n<0||(size_t)n>=sizeof(json)-used)return ESP_ERR_NO_MEM;used+=(size_t)n;
        n=snprintf(json+used,sizeof(json)-used,",\"read\":%s",m->read?"true":"false");if(n<0||(size_t)n>=sizeof(json)-used)return ESP_ERR_NO_MEM;used+=(size_t)n;
        if(used+2>=sizeof(json))return ESP_ERR_NO_MEM;
        json[used++]='}';json[used]=0;
    }
    if(used+3>=sizeof(json))return ESP_ERR_NO_MEM;
    strcat(json+used,"]}");return send_json(r,200,json);
}
static uint32_t peer_station(httpd_req_t *r)
{
    struct sockaddr_in sa; socklen_t n=sizeof sa; int fd=httpd_req_to_sockfd(r);
    if(fd<0||getpeername(fd,(struct sockaddr *)&sa,&n)!=0)return 0;
    return (uint32_t)sa.sin_addr.s_addr;
}
static esp_err_t send_handler(httpd_req_t *r)
{
    char owner[MESH_AUTH_NAME]="";
    if(!auth_require(r,owner,NULL))return send_status_json(r,401,"Unauthorized","{\"error\":\"login_required\"}");
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);bool resetting=s_factory_reset_pending;xSemaphoreGive(s_storage_lock);
    if(resetting)return send_json(r,409,"{\"error\":\"factory_reset_running\"}");
    char body[MAX_BODY+1],address[MESH_AUTH_NAME+8],destination[MESH_NODE_ID_LEN+1],to[MESH_V3_MAX_TO_BYTES+1],text[MESH_MAX_PAYLOAD];int got=receive_body(r,body);
    if(got<0||!json_field(body,(size_t)got,"destination",address,sizeof(address))||!json_field(body,(size_t)got,"text",text,sizeof(text))||!text[0]||!mesh_utf8_valid((const uint8_t *)text,strlen(text),true)||!message_has_content(text))return send_json(r,400,"{\"error\":\"invalid_request\"}");
    /* "user@1234" reaches one account on that node; "1234" the whole node. */
    if(!mesh_recipient_split(address,destination,to))return send_json(r,400,"{\"error\":\"invalid_destination\"}");
    if(to[0]&&!name_valid(to,strlen(to)))return send_json(r,400,"{\"error\":\"invalid_recipient\"}");
    bool broadcast=mesh_node_id_is_broadcast(destination);bool local_dm=!broadcast&&strcmp(destination,s_node_id)==0;
    if(!broadcast&&(!mesh_node_id_numeric_valid(destination)||(local_dm&&!to[0])))return send_json(r,400,"{\"error\":\"invalid_destination\"}");
    if(strlen(text)>mesh_web_max_message_bytes())return send_json(r,400,"{\"error\":\"message_too_long\"}");
    /* The account's display name, or its username when empty; never the node name. */
    char sender[MESH_AUTH_DISPLAY]="";
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    const mesh_auth_user_t *su=mesh_auth_user(&s_auth,owner);
    if(su)snprintf(sender,sizeof sender,"%s",su->display[0]?su->display:su->name);
    xSemaphoreGive(s_storage_lock);
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);bool reset_again=s_factory_reset_pending,radio_ready=strcmp(s_radio,"Ready")==0;xSemaphoreGive(s_storage_lock);
    if(reset_again)return send_json(r,409,"{\"error\":\"factory_reset_running\"}");
    uint32_t retry_ms=0;
    if(!mesh_rl_allow(&s_ratelimit,peer_station(r),(uint32_t)(esp_timer_get_time()/1000),&retry_ms)){
        unsigned wait=(retry_ms+999u)/1000u;if(!wait)wait=1;
        char value[16],json[96];snprintf(value,sizeof(value),"%u",wait);
        snprintf(json,sizeof(json),"{\"error\":\"rate_limited\",\"retry_after_s\":%u}",wait);
        httpd_resp_set_hdr(r,"Retry-After",value);return send_status_json(r,429,"Too Many Requests",json);
    }
    /* A DM between two accounts on this node never touches the radio. */
    if(local_dm){
        bool recipient_ok=false;
        xSemaphoreTake(s_storage_lock,portMAX_DELAY);
        const mesh_auth_user_t *ru=mesh_auth_user(&s_auth,to);
        recipient_ok=ru&&ru->used&&ru->enabled;
        xSemaphoreGive(s_storage_lock);
        if(!recipient_ok)return send_json(r,422,"{\"error\":\"unknown_recipient\"}");
        uint32_t id=0,handle=mesh_web_reserve_outbound(destination,to,text,sender,owner);
        if(handle==UINT32_MAX)return send_json(r,409,"{\"error\":\"history_capacity_full\"}");
        if(handle==UINT32_MAX-1)return send_json(r,409,"{\"error\":\"status_capacity_full\"}");
        id=handle;mesh_web_bind_outbound(handle,id,false);mesh_web_finalize_outbound(handle);mesh_web_delivered(handle);
        char self_id[5];xSemaphoreTake(s_storage_lock,portMAX_DELAY);snprintf(self_id,sizeof self_id,"%s",s_node_id);xSemaphoreGive(s_storage_lock);
        mesh_web_incoming(self_id,self_id,to,owner,sender,text,id);
        char json[128];snprintf(json,sizeof(json),"{\"accepted\":true,\"message_id\":%u,\"local_handle\":%u,\"status\":\"Delivered\"}",(unsigned)id,(unsigned)handle);return send_json(r,200,json);
    }
    if(!radio_ready||!s_sender)return send_json(r,409,"{\"error\":\"radio_not_ready\"}");
    /* Airtime: ask the radio task's budget what this payload would wait. */
    uint32_t airtime_wait = s_airtime_source?s_airtime_source(mesh_airtime_estimate_ms(strlen(text))):0;
    if(airtime_wait){
        unsigned wait=(airtime_wait+999u)/1000u;char value[16],json[96];snprintf(value,sizeof(value),"%u",wait);
        snprintf(json,sizeof(json),"{\"error\":\"airtime_exhausted\",\"retry_after_s\":%u}",wait);
        httpd_resp_set_hdr(r,"Retry-After",value);return send_status_json(r,429,"Too Many Requests",json);
    }
    uint32_t handle=mesh_web_reserve_outbound(destination,to,text,sender,owner);
    if(handle==UINT32_MAX)return send_json(r,409,"{\"error\":\"history_capacity_full\"}");
    if(handle==UINT32_MAX-1)return send_json(r,409,"{\"error\":\"status_capacity_full\"}");
    uint32_t id=0;mesh_web_send_error_t send_error;
    if(!s_sender(destination,to,sender,owner,(const uint8_t *)text,strlen(text),handle,&id,&send_error)){mesh_web_cancel_outbound(handle);return send_error==MESH_WEB_SEND_PENDING_FULL?send_json(r,409,"{\"error\":\"pending_table_full\"}"):send_error==MESH_WEB_SEND_QUEUE_FULL?send_json(r,409,"{\"error\":\"queue_full\"}"):send_error==MESH_WEB_SEND_UNKNOWN_RECIPIENT?send_json(r,422,"{\"error\":\"unknown_recipient\"}"):send_json(r,500,"{\"error\":\"internal_error\"}");}
    mesh_web_finalize_outbound(handle);
    char json[128];snprintf(json,sizeof(json),"{\"accepted\":true,\"message_id\":%u,\"local_handle\":%u,\"status\":\"Sending\"}",(unsigned)id,(unsigned)handle);return send_json(r,200,json);
}
static esp_err_t captive_check_handler(httpd_req_t *r)
{
    httpd_resp_set_status(r,"302 Found");httpd_resp_set_hdr(r,"Location","http://192.168.4.1/");
    return httpd_resp_send(r,NULL,0);
}
static void dns_task(void *unused)
{
    (void)unused;int fd=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
    if(fd<0){ESP_LOGW(TAG,"captive DNS socket unavailable; use http://192.168.4.1");vTaskDelete(NULL);}
    struct timeval timeout={.tv_sec=1};setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
    struct sockaddr_in local={.sin_family=AF_INET,.sin_port=htons(53),.sin_addr.s_addr=htonl(INADDR_ANY)};
    if(bind(fd,(struct sockaddr *)&local,sizeof(local))<0){ESP_LOGW(TAG,"captive DNS bind failed; use http://192.168.4.1");close(fd);vTaskDelete(NULL);}
    uint8_t query[512],response[512],address[4]={192,168,4,1};
    for(;;){struct sockaddr_in peer;socklen_t peer_len=sizeof(peer);int n=recvfrom(fd,query,sizeof(query),0,(struct sockaddr *)&peer,&peer_len);
        if(n<0){if(errno==EAGAIN||errno==EWOULDBLOCK)continue;ESP_LOGW(TAG,"captive DNS receive failed");vTaskDelay(pdMS_TO_TICKS(100));continue;}
        size_t length=mesh_dns_response(query,(size_t)n,response,sizeof(response),address);
        if(length)sendto(fd,response,length,0,(struct sockaddr *)&peer,peer_len);
    }
}
static esp_err_t web_start(void)
{
    static const httpd_uri_t uris[]={{.uri="/",.method=HTTP_GET,.handler=index_handler},{.uri="/generate_204",.method=HTTP_GET,.handler=captive_check_handler},{.uri="/hotspot-detect.html",.method=HTTP_GET,.handler=captive_check_handler},{.uri="/connecttest.txt",.method=HTTP_GET,.handler=captive_check_handler},{.uri="/ncsi.txt",.method=HTTP_GET,.handler=captive_check_handler},{.uri="/api/state",.method=HTTP_GET,.handler=state_handler},{.uri="/api/neighbours",.method=HTTP_GET,.handler=neighbours_handler},{.uri="/api/routes",.method=HTTP_GET,.handler=routes_handler},{.uri="/api/time",.method=HTTP_GET,.handler=time_handler},{.uri="/api/time",.method=HTTP_POST,.handler=time_set_handler},{.uri="/api/read",.method=HTTP_POST,.handler=read_handler},{.uri="/api/receipts",.method=HTTP_POST,.handler=receipts_handler},{.uri="/api/messages",.method=HTTP_GET,.handler=messages_handler},{.uri="/api/send",.method=HTTP_POST,.handler=send_handler},{.uri="/api/setup",.method=HTTP_POST,.handler=setup_handler},{.uri="/api/name",.method=HTTP_POST,.handler=name_handler},{.uri="/api/storage/test",.method=HTTP_GET,.handler=storage_test_status_handler},{.uri="/api/storage/test",.method=HTTP_POST,.handler=storage_test_start_handler},{.uri="/api/logs",.method=HTTP_GET,.handler=logs_handler},{.uri="/api/auth",.method=HTTP_GET,.handler=auth_state_handler},{.uri="/api/accounts",.method=HTTP_GET,.handler=accounts_handler},{.uri="/api/login/challenge",.method=HTTP_GET,.handler=login_challenge_handler},{.uri="/api/login",.method=HTTP_POST,.handler=login_handler},{.uri="/api/logout",.method=HTTP_POST,.handler=logout_handler},{.uri="/api/users",.method=HTTP_POST,.handler=users_handler},{.uri="/api/users",.method=HTTP_GET,.handler=users_list_handler},{.uri="/api/users/remove",.method=HTTP_POST,.handler=users_remove_handler},{.uri="/api/users/password",.method=HTTP_POST,.handler=users_password_handler},{.uri="/api/auth/cap",.method=HTTP_POST,.handler=auth_cap_handler},{.uri="/api/users/enable",.method=HTTP_POST,.handler=users_enable_handler},{.uri="/api/users/role",.method=HTTP_POST,.handler=users_role_handler},{.uri="/api/users/display",.method=HTTP_POST,.handler=users_display_handler},{.uri="/api/radio",.method=HTTP_GET,.handler=radio_handler},{.uri="/api/users/registration",.method=HTTP_POST,.handler=registration_handler},{.uri="/api/auth/register",.method=HTTP_POST,.handler=register_handler},{.uri="/api/history/clear",.method=HTTP_POST,.handler=history_clear_handler}};
    httpd_config_t c=HTTPD_DEFAULT_CONFIG(); c.max_open_sockets=7; c.max_uri_handlers=sizeof(uris)/sizeof(uris[0]); c.lru_purge_enable=true; c.stack_size=16384;
    esp_err_t e=httpd_start(&s_server,&c); if(e!=ESP_OK)return e;
    for(size_t i=0;i<sizeof(uris)/sizeof(uris[0]);++i)if((e=httpd_register_uri_handler(s_server,&uris[i]))!=ESP_OK){ESP_LOGE(TAG,"URI registration failed for %s: %s",uris[i].uri,esp_err_to_name(e));httpd_stop(s_server);s_server=NULL;return e;}
    return ESP_OK;
}
esp_err_t mesh_web_start(mesh_boot_state_t *state,char node_id[5],char display_name[25])
{
    s_storage_lock=xSemaphoreCreateMutex();if(!s_storage_lock)return ESP_ERR_NO_MEM;
    s_store_events=xQueueCreate(STORE_EVENT_CAPACITY,sizeof(store_event_t));if(!s_store_events)return ESP_ERR_NO_MEM;
    if(xTaskCreate(store_task,"mesh_store",4096,NULL,5,NULL)!=pdPASS)return ESP_ERR_NO_MEM;
    s_boot_id=esp_random();
    esp_err_t e=nvs_flash_init();
    if(e==ESP_OK){
        /* A factory reset is armed by a marker and erased here, before any task
         * opens NVS. Erasing the partition while it is in use loses the erase
         * or the writes that follow it. */
        nvs_handle_t h=0;uint8_t erase_requested=0;
        if(nvs_open(NVS_NS,NVS_READONLY,&h)==ESP_OK){(void)nvs_get_u8(h,"factory_reset",&erase_requested);nvs_close(h);}
        if(erase_requested){
            (void)nvs_flash_deinit();
            e=nvs_flash_erase();
            if(e==ESP_OK)e=nvs_flash_init();
            if(e==ESP_OK)ESP_LOGW(TAG,"factory reset: NVS erased at boot");
        }
    }
    if(e!=ESP_OK){s_boot_state=MESH_BOOT_STORAGE_ERROR;ESP_LOGE(TAG,"NVS init failed; refusing to erase: %s",esp_err_to_name(e));}
    else {
        nvs_handle_t h=0; uint8_t complete=0; size_t ni=sizeof(s_node_id),nn=sizeof(s_name);
        e=nvs_open(NVS_NS,NVS_READONLY,&h);
        if(e==ESP_OK){esp_err_t ce=nvs_get_u8(h,"setup_complete",&complete); if(ce==ESP_ERR_NVS_NOT_FOUND)complete=0; else if(ce!=ESP_OK)s_boot_state=MESH_BOOT_STORAGE_ERROR;
            if(complete==1){bool ok=nvs_get_str(h,"node_id",s_node_id,&ni)==ESP_OK&&nvs_get_str(h,"display_name",s_name,&nn)==ESP_OK&&mesh_node_id_numeric_valid(s_node_id);
                if(ok&&strlen(s_name)>MESH_V3_MAX_NAME_BYTES){name_clamp(s_name);nvs_handle_t w=0;if(nvs_open(NVS_NS,NVS_READWRITE,&w)==ESP_OK){(void)nvs_set_str(w,"display_name",s_name);(void)nvs_commit(w);nvs_close(w);}ESP_LOGW(TAG,"display name shortened to the 20-byte limit");}
                if(!ok||!name_shape_ok(s_name,strlen(s_name)))s_boot_state=MESH_BOOT_STORAGE_ERROR;else s_boot_state=MESH_BOOT_CONFIGURED;}
            else if(complete==0)s_boot_state=MESH_BOOT_UNCONFIGURED;else s_boot_state=MESH_BOOT_STORAGE_ERROR;
            nvs_close(h);
        } else if(e==ESP_ERR_NVS_NOT_FOUND)s_boot_state=MESH_BOOT_UNCONFIGURED;else s_boot_state=MESH_BOOT_STORAGE_ERROR;
    }
    auth_load();
    esp_netif_init(); if(esp_event_loop_create_default()!=ESP_OK)return ESP_FAIL; s_ap_netif=esp_netif_create_default_wifi_ap();if(!s_ap_netif)return ESP_FAIL;
    if(s_boot_state!=MESH_BOOT_CONFIGURED){uint8_t offer_dns=1;esp_err_t dns_option=esp_netif_dhcps_option(s_ap_netif,ESP_NETIF_OP_SET,ESP_NETIF_DOMAIN_NAME_SERVER,&offer_dns,sizeof(offer_dns));if(dns_option!=ESP_OK)ESP_LOGW(TAG,"could not offer AP DNS address: %s",esp_err_to_name(dns_option));}
    wifi_init_config_t cfg=WIFI_INIT_CONFIG_DEFAULT();if((e=esp_wifi_init(&cfg))!=ESP_OK)return e;
    wifi_config_t ap={0}; const char *ssid="MeshRoom"; snprintf(s_ssid,sizeof(s_ssid),"MeshRoom");
    if(strlen(ssid)>32)return ESP_ERR_INVALID_SIZE;
    memcpy(ap.ap.ssid,ssid,strlen(ssid));ap.ap.ssid_len=(uint8_t)strlen(ssid);ap.ap.max_connection=MAX_CLIENTS;
    /* Open AP on purpose: anyone in range can join the Wi-Fi and create an
     * account, but reading and sending messages requires a signed-in session
     * (see MASTERLIST access rule). */
    ap.ap.authmode=WIFI_AUTH_OPEN;
    if((e=esp_wifi_set_mode(WIFI_MODE_AP))!=ESP_OK||(e=esp_wifi_set_config(WIFI_IF_AP,&ap))!=ESP_OK||(e=esp_wifi_start())!=ESP_OK)return e;
    uint32_t rtc_epoch = 0;
    if (mesh_rtc_read(&rtc_epoch)) { s_time_epoch = rtc_epoch; s_time_base_us = (uint64_t)esp_timer_get_time(); s_time_from_rtc = s_time_synced = true; }
    if((e=web_start())!=ESP_OK)return e;
    if(s_boot_state!=MESH_BOOT_CONFIGURED&&xTaskCreate(dns_task,"mesh_dns",3072,NULL,4,NULL)!=pdPASS)ESP_LOGW(TAG,"captive DNS task unavailable; use http://192.168.4.1");
    if(s_boot_state==MESH_BOOT_CONFIGURED){memcpy(node_id,s_node_id,sizeof(s_node_id));memcpy(display_name,s_name,sizeof(s_name));}
    *state=s_boot_state;ESP_LOGI(TAG,"AP ready: %s, boot state %d",ssid,(int)s_boot_state);return ESP_OK;
}
size_t mesh_web_max_message_bytes(void){xSemaphoreTake(s_storage_lock,portMAX_DELAY);size_t n=mesh_v3_max_dm_message_bytes(strlen(s_name));xSemaphoreGive(s_storage_lock);return n;}
uint32_t mesh_web_boot_id(void){return s_boot_id;}
unsigned mesh_web_enabled_accounts(char names[][MESH_V3_MAX_TO_BYTES+1],unsigned max)
{
    if(!names||!max||!s_storage_lock)return 0;
    unsigned n=0;xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    for(unsigned i=0;i<MESH_AUTH_MAX_USERS&&n<max;++i){const mesh_auth_user_t *u=mesh_auth_user_at(&s_auth,i);if(u&&u->used&&u->enabled)snprintf(names[n++],MESH_V3_MAX_TO_BYTES+1,"%s",u->name);}
    xSemaphoreGive(s_storage_lock);return n;
}
void mesh_web_copy_name(char name[MESH_MAX_NAME_BYTES+1]){if(!name)return;xSemaphoreTake(s_storage_lock,portMAX_DELAY);memcpy(name,s_name,sizeof(s_name));xSemaphoreGive(s_storage_lock);}
void mesh_web_set_waiting_retry(unsigned count)
{
    s_waiting_retry=count;
}
void mesh_web_set_queue_persist_failed(bool failed)
{
    s_queue_persist_failed=failed;
}
void mesh_web_set_mailbox_held(unsigned count)
{
    s_mailbox_held=count;
}
void mesh_web_set_outbox_stale(unsigned count,unsigned oldest_hours)
{
    s_outbox_stale=count;
    s_outbox_stale_hours=oldest_hours;
}
void mesh_web_radio_config(const mesh_radio_settings_t *settings)
{
    if(!settings||!s_storage_lock)return;
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    s_radio_settings=*settings;
    xSemaphoreGive(s_storage_lock);
}
void mesh_web_set_key_fingerprint(const char *fingerprint)
{
    if(!s_storage_lock)return;
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    snprintf(s_key_fingerprint,sizeof(s_key_fingerprint),"%s",fingerprint?fingerprint:"");
    xSemaphoreGive(s_storage_lock);
}
void mesh_web_radio_state(const char *state,uint8_t version){if(state){xSemaphoreTake(s_storage_lock,portMAX_DELAY);snprintf(s_radio,sizeof(s_radio),"%s",state);s_radio_version=version;xSemaphoreGive(s_storage_lock);}}
void mesh_web_set_sender(mesh_web_sender_t sender){s_sender=sender;}
void mesh_web_read(uint32_t message_id,const char *reader)
{
    (void)reader;
    if(!message_id||!s_store_events)return;
    history_record_t copy={0};
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    for(size_t i=0;i<HISTORY_CAPACITY;++i){
        history_record_t *m=&s_history[i];
        if(!m->used||!m->outgoing||m->id!=message_id||m->read)continue;
        m->read=true;snprintf(m->status,sizeof(m->status),"Read");m->seq=next_sequence_locked();copy=*m;break;
    }
    xSemaphoreGive(s_storage_lock);
    if(copy.used)(void)submit_history_record(&copy);
}
void mesh_web_incoming(const char *source,const char *destination,const char *to,const char *from,const char *name,const char *text,uint32_t message_id){if(!source||!destination||!name||!text||!s_store_events)return;store_event_t e={.type=STORE_INCOMING,.id=message_id};snprintf(e.source,sizeof(e.source),"%s",source);snprintf(e.destination,sizeof(e.destination),"%s",destination);snprintf(e.to,sizeof(e.to),"%s",to?to:"");snprintf(e.from,sizeof(e.from),"%s",from?from:"");snprintf(e.name,sizeof(e.name),"%s",name);snprintf(e.text,sizeof(e.text),"%s",text);if(xQueueSend(s_store_events,&e,0)!=pdTRUE){++s_dropped_incoming;mesh_storage_diag_t diag={.code="history_queue_drop",.detail="incoming history queue full"};(void)mesh_storage_submit_diag_event(&diag);}}
void mesh_web_tx_result(uint32_t handle,bool success,bool awaiting_ack){if(!s_store_events)return;outbound_state_t state=!success?STATUS_FAILED:awaiting_ack?STATUS_AWAITING:STATUS_SENT;portENTER_CRITICAL(&s_status_mux);for(size_t i=0;i<STATUS_CAPACITY;++i)if(s_outbound[i].used&&s_outbound[i].handle==handle){s_outbound[i].state=state;break;}portEXIT_CRITICAL(&s_status_mux);history_record_t copy={0};xSemaphoreTake(s_storage_lock,portMAX_DELAY);for(size_t i=0;i<HISTORY_CAPACITY;++i)if(s_history[i].used&&s_history[i].handle==handle){const char *status=status_text(state);if(strcmp(s_history[i].status,status)){snprintf(s_history[i].status,sizeof(s_history[i].status),"%s",status);s_history[i].seq=next_sequence_locked();if(s_history[i].visible)copy=s_history[i];}break;}xSemaphoreGive(s_storage_lock);if(copy.used)(void)submit_history_record(&copy);store_event_t e={.type=STORE_TX,.id=handle};if(xQueueSend(s_store_events,&e,0)!=pdTRUE){++s_dropped_status;ESP_LOGW(TAG,"outgoing status event deferred to reconciliation");}}
void mesh_web_delivered(uint32_t handle){if(!s_store_events)return;portENTER_CRITICAL(&s_status_mux);for(size_t i=0;i<STATUS_CAPACITY;++i)if(s_outbound[i].used&&s_outbound[i].handle==handle){s_outbound[i].state=STATUS_DELIVERED;break;}portEXIT_CRITICAL(&s_status_mux);history_record_t copy={0};xSemaphoreTake(s_storage_lock,portMAX_DELAY);for(size_t i=0;i<HISTORY_CAPACITY;++i)if(s_history[i].used&&s_history[i].handle==handle){if(strcmp(s_history[i].status,"Delivered")){snprintf(s_history[i].status,sizeof(s_history[i].status),"Delivered");s_history[i].seq=next_sequence_locked();copy=s_history[i];}break;}xSemaphoreGive(s_storage_lock);if(copy.used)(void)submit_history_record(&copy);store_event_t e={.type=STORE_DELIVERED,.id=handle};if(xQueueSend(s_store_events,&e,0)!=pdTRUE){++s_dropped_status;ESP_LOGW(TAG,"delivery status event deferred to reconciliation");}}
