#include "mesh_web.h"
#include "mesh_protocol.h"
#include "mesh_manager.h"
#include "mesh_dns.h"
#include "mesh_storage.h"
#include "mesh_memory.h"
#include <stdio.h>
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
/* WPA2-PSK accepts 8 to 63 printable ASCII characters. */
#define AP_PASSWORD_LEN 16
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
static char s_ap_password[AP_PASSWORD_LEN + 1];
static uint8_t s_radio_version;
static uint32_t s_boot_id;
static bool s_factory_reset_pending;
static char s_factory_reset_state[12]="idle";
typedef struct {bool used,visible,outgoing,broadcast,recovered;uint32_t id,handle,seq,origin_boot_id;uint64_t time_ms;char source[5],destination[5],name[MESH_MAX_NAME_BYTES+1],text[MESH_MAX_PAYLOAD];char status[24];} history_record_t;
typedef enum {STATUS_QUEUED,STATUS_AWAITING,STATUS_SENT,STATUS_DELIVERED,STATUS_FAILED} outbound_state_t;
typedef struct {bool used,broadcast;uint32_t handle,id;outbound_state_t state;} outbound_status_t;
typedef enum {STORE_INCOMING,STORE_TX,STORE_DELIVERED} store_event_type_t;
typedef struct {store_event_type_t type;uint32_t id;bool success,awaiting_ack;char source[5],destination[5],name[MESH_MAX_NAME_BYTES+1],text[MESH_MAX_PAYLOAD];} store_event_t;
static history_record_t s_history[HISTORY_CAPACITY];
static QueueHandle_t s_store_events;
static mesh_web_sender_t s_sender;
static uint32_t s_sequence;
static volatile uint32_t s_dropped_incoming,s_dropped_status,s_history_drops;
static volatile uint32_t s_last_poll_s;
static outbound_status_t s_outbound[STATUS_CAPACITY];
static uint32_t s_next_handle;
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
    return mesh_storage_submit_message_event(&event);
}

static uint32_t read_utf8_cp(const uint8_t *s,size_t *width)
{
    uint8_t c=s[0];if(c<0x80){*width=1;return c;}if(c<0xE0){*width=2;return((uint32_t)(c&0x1F)<<6)|(s[1]&0x3F);}if(c<0xF0){*width=3;return((uint32_t)(c&0x0F)<<12)|((uint32_t)(s[1]&0x3F)<<6)|(s[2]&0x3F);}*width=4;return((uint32_t)(c&7)<<18)|((uint32_t)(s[1]&0x3F)<<12)|((uint32_t)(s[2]&0x3F)<<6)|(s[3]&0x3F);
}
static bool unicode_space(uint32_t cp){return cp==0x20||cp==0xA0||cp==0x1680||(cp>=0x2000&&cp<=0x200A)||cp==0x202F||cp==0x205F||cp==0x3000;}
static bool message_has_content(const char *text){size_t n=strlen(text),i=0,w;while(i<n){uint32_t cp=read_utf8_cp((const uint8_t *)text+i,&w);if(!unicode_space(cp)&&cp!='\n'&&cp!='\t'&&cp!='\r')return true;i+=w;}return false;}
static bool name_valid(const char *name, size_t n)
{
    if (!name || n == 0 || n > MESH_MAX_NAME_BYTES || !mesh_utf8_valid((const uint8_t *)name,n,false)) return false;
    size_t a=0,b=n,w;while(a<b&&unicode_space(read_utf8_cp((const uint8_t *)name+a,&w)))a+=w;
    while(b>a){size_t start=b-1;while(start>a&&(((uint8_t)name[start]&0xC0)==0x80))--start;uint32_t cp=read_utf8_cp((const uint8_t *)name+start,&w);if(start+w!=b||!unicode_space(cp))break;b=start;}
    return b>a;
}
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
static bool json_field(const char *body,size_t length,const char *wanted,char *out,size_t cap)
{
    const char *p=body,*end=body+length;char key[32],value[MAX_BODY+1];bool found=false;skip_ws(&p,end);if(p>=end||*p++!='{')return false;
    for(;;){skip_ws(&p,end);if(p<end&&*p=='}'){++p;break;}if(!json_string(&p,end,key,sizeof(key)))return false;skip_ws(&p,end);if(p>=end||*p++!=':')return false;skip_ws(&p,end);if(!json_string(&p,end,value,sizeof(value)))return false;
        if(strcmp(key,wanted)==0){if(found||strlen(value)>=cap)return false;strcpy(out,value);found=true;}skip_ws(&p,end);if(p<end&&*p==','){++p;continue;}if(p<end&&*p=='}'){++p;break;}return false;}
    skip_ws(&p,end);return p==end&&found;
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
static const char *status_text(outbound_state_t s){switch(s){case STATUS_QUEUED:return "Sending";case STATUS_AWAITING:return "Sent, awaiting confirmation";case STATUS_SENT:return "Sent";case STATUS_DELIVERED:return "Delivered";default:return "Failed";}}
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
    if(status!=200) httpd_resp_set_status(r,status==400?"400 Bad Request":status==409?"409 Conflict":"500 Internal Server Error");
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
    wifi_sta_list_t stations={0}; uint8_t count=0; esp_err_t w=esp_wifi_ap_get_sta_list(&stations); if(w==ESP_OK)count=stations.num;
    char json[2560];int n;
    mesh_storage_status_t storage;mesh_storage_status(&storage);
    if(boot_state==MESH_BOOT_CONFIGURED){
        char id[5],name[MESH_MAX_NAME_BYTES+1],radio[40];uint8_t radio_version;xSemaphoreTake(s_storage_lock,portMAX_DELAY);strcpy(id,s_node_id);strcpy(name,s_name);strcpy(radio,s_radio);radio_version=s_radio_version;xSemaphoreGive(s_storage_lock);
        size_t u=0;strcpy(json,"{\"setup_state\":\"configured\",\"project_name\":\"Project Meshroom\",\"node_id\":");u=strlen(json);
        if(!json_append_string(json,sizeof(json),&u,id))return ESP_ERR_NO_MEM;
        strcat(json+u,",\"display_name\":");u+=strlen(",\"display_name\":");
        if(!json_append_string(json,sizeof(json),&u,name))return ESP_ERR_NO_MEM;
        strcat(json+u,",\"ssid\":");u+=strlen(",\"ssid\":");
        if(!json_append_string(json,sizeof(json),&u,s_ssid))return ESP_ERR_NO_MEM;
        strcat(json+u,",\"ap\":\"Running\",\"stations\":");u+=strlen(",\"ap\":\"Running\",\"stations\":");
        n=snprintf(json+u,sizeof(json)-u,"%u,\"radio\":",count);u+=(size_t)n;if(!json_append_string(json,sizeof(json),&u,radio))return ESP_ERR_NO_MEM;
        size_t history_used=0,awaiting=0,pending_used=0;xSemaphoreTake(s_storage_lock,portMAX_DELAY);for(size_t i=0;i<HISTORY_CAPACITY;++i)if(s_history[i].used){++history_used;if(strcmp(s_history[i].status,"Sent, awaiting confirmation")==0)++awaiting;}xSemaphoreGive(s_storage_lock);
        portENTER_CRITICAL(&s_status_mux);for(size_t i=0;i<STATUS_CAPACITY;++i)if(s_outbound[i].used&&s_outbound[i].id&&!s_outbound[i].broadcast&&(s_outbound[i].state==STATUS_QUEUED||s_outbound[i].state==STATUS_AWAITING))++pending_used;portEXIT_CRITICAL(&s_status_mux);
        n=snprintf(json+u,sizeof(json)-u,",\"radio_version\":%u,\"max_message_bytes\":%u,\"boot_id\":%u,\"history_capacity\":%u,\"history_used\":%u,\"awaiting_confirmation\":%u,\"pending_used\":%u,\"pending_capacity\":%u,\"dropped_incoming_events\":%u,\"dropped_status_events\":%u,\"history_drops\":%u,\"web_polling\":\"%s\",\"storage\":{\"state\":\"%s\",\"mounted\":%s,\"writable\":%s,\"free_bytes\":%llu,\"dropped_message_events\":%u,\"dropped_diag_events\":%u,\"write_errors\":%u,\"recovered_count\":%u,\"recovered_skipped\":%u,\"persistence_gap\":%s,\"queued_events\":%u,\"inflight_events\":%u,\"persisted_events\":%u,\"failed_events\":%u}}",(unsigned)radio_version,(unsigned)mesh_max_message_bytes(strlen(name)),(unsigned)s_boot_id,HISTORY_CAPACITY,(unsigned)history_used,(unsigned)awaiting,(unsigned)pending_used,MESH_PENDING_CAPACITY,(unsigned)s_dropped_incoming,(unsigned)s_dropped_status,(unsigned)s_history_drops,((uint32_t)(esp_timer_get_time()/1000000)-s_last_poll_s<10)?"Connected":"Reconnecting",storage.state,storage.mounted?"true":"false",storage.writable?"true":"false",(unsigned long long)storage.free_bytes,(unsigned)storage.dropped_message_events,(unsigned)storage.dropped_diag_events,(unsigned)storage.write_errors,(unsigned)storage.recovered_count,(unsigned)storage.recovered_skipped,storage.persistence_gap?"true":"false",(unsigned)storage.queued_events,(unsigned)storage.inflight_events,(unsigned)storage.persisted_events,(unsigned)storage.failed_events);if(n<0||(size_t)n>=sizeof(json)-u)return ESP_ERR_NO_MEM;
    }else n=snprintf(json,sizeof(json),"{\"setup_state\":\"%s\",\"project_name\":\"Project Meshroom\",\"ssid\":\"%s\",\"ap\":\"Running\",\"stations\":%u,\"radio\":\"Not started (setup required)\",\"suggested_node_id\":%u,\"boot_id\":%u,\"storage\":{\"state\":\"%s\",\"mounted\":%s,\"writable\":%s,\"free_bytes\":%llu,\"dropped_message_events\":%u,\"dropped_diag_events\":%u,\"write_errors\":%u,\"recovered_count\":%u,\"recovered_skipped\":%u,\"persistence_gap\":%s}}",s_boot_state==MESH_BOOT_STORAGE_ERROR?"storage_error":"unconfigured",s_ssid,count,(unsigned)(esp_random()%9999U+1U),(unsigned)s_boot_id,storage.state,storage.mounted?"true":"false",storage.writable?"true":"false",(unsigned long long)storage.free_bytes,(unsigned)storage.dropped_message_events,(unsigned)storage.dropped_diag_events,(unsigned)storage.write_errors,(unsigned)storage.recovered_count,(unsigned)storage.recovered_skipped,storage.persistence_gap?"true":"false");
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
    if(!json_field(body,(size_t)got,"node_id",new_id,sizeof(new_id))||!json_field(body,(size_t)got,"display_name",new_name,sizeof(new_name))||!mesh_node_id_numeric_valid(new_id)||!name_valid(new_name,strlen(new_name)))return send_json(r,400,"{\"error\":\"invalid_node_id_or_display_name\"}");
    trim_name(new_name);
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    if(s_boot_state!=MESH_BOOT_UNCONFIGURED){xSemaphoreGive(s_storage_lock);return send_json(r,409,"{\"error\":\"setup_locked\"}");}
    nvs_handle_t h=0; esp_err_t e=nvs_open(NVS_NS,NVS_READWRITE,&h);
    if(e==ESP_OK)e=nvs_set_str(h,"node_id",new_id);
    if(e==ESP_OK)e=nvs_set_str(h,"display_name",new_name);
    if(e==ESP_OK)e=nvs_commit(h);
    if(e==ESP_OK)e=nvs_set_u8(h,"setup_complete",1);
    if(e==ESP_OK)e=nvs_commit(h);
    if(e==ESP_OK)nvs_close(h); else if(h)nvs_close(h);
    if(e==ESP_OK){snprintf(s_node_id,sizeof(s_node_id),"%s",new_id);snprintf(s_name,sizeof(s_name),"%s",new_name);s_boot_state=MESH_BOOT_CONFIGURED;}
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
    e=nvs_flash_erase();
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);
    if(e==ESP_OK){s_boot_state=MESH_BOOT_UNCONFIGURED;memset(s_node_id,0,sizeof(s_node_id));memset(s_name,0,sizeof(s_name));snprintf(s_factory_reset_state,sizeof(s_factory_reset_state),"done");}
    else{snprintf(s_factory_reset_state,sizeof(s_factory_reset_state),"failed");s_factory_reset_pending=false;}
    xSemaphoreGive(s_storage_lock);
    if(e!=ESP_OK){ESP_LOGE(TAG,"factory reset NVS erase failed: %s",esp_err_to_name(e));vTaskDelete(NULL);}
    ESP_LOGW(TAG,"factory reset complete; restarting in setup mode");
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
static esp_err_t factory_reset_handler(httpd_req_t *r)
{
    char body[65],compact[65];if(r->content_len<=0||r->content_len>=sizeof(body))return send_json(r,400,"{\"error\":\"invalid_confirmation\"}");
    size_t length=0;while(length<(size_t)r->content_len){int n=httpd_req_recv(r,body+length,(size_t)r->content_len-length);if(n<=0)return send_json(r,400,"{\"error\":\"invalid_confirmation\"}");length+=(size_t)n;}body[length]=0;
    size_t used=0;bool in_string=false,escaped=false;for(size_t i=0;i<length;++i){char c=body[i];if(!c)return send_json(r,400,"{\"error\":\"invalid_confirmation\"}");if(!in_string&&(c==' '||c=='\t'||c=='\r'||c=='\n'))continue;compact[used++]=c;if(in_string&&escaped)escaped=false;else if(in_string&&c=='\\')escaped=true;else if(c=='"')in_string=!in_string;}compact[used]=0;
    if(strcmp(compact,"{\"confirm\":\"RESET\"}"))return send_json(r,400,"{\"error\":\"invalid_confirmation\"}");
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);bool configured=s_boot_state==MESH_BOOT_CONFIGURED;xSemaphoreGive(s_storage_lock);
    if(!configured)return send_json(r,409,"{\"error\":\"reset_unavailable_or_running\"}");
    esp_err_t e=mesh_web_factory_reset_physical();
    if(e==ESP_ERR_INVALID_STATE)return send_json(r,409,"{\"error\":\"reset_unavailable_or_running\"}");
    if(e!=ESP_OK)return send_status_json(r,503,"Service Unavailable","{\"error\":\"reset_task_unavailable\"}");
    return send_status_json(r,202,"Accepted","{\"accepted\":true,\"restarting\":true}");
}
static esp_err_t name_handler(httpd_req_t *r)
{
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);bool configured=s_boot_state==MESH_BOOT_CONFIGURED&&!s_factory_reset_pending;xSemaphoreGive(s_storage_lock);
    if(!configured)return send_json(r,409,"{\"error\":\"setup_required\"}");
    char body[MAX_BODY+1],new_name[MESH_MAX_NAME_BYTES+1];int got=receive_body(r,body);if(got<0||!json_field(body,(size_t)got,"display_name",new_name,sizeof(new_name))||!name_valid(new_name,strlen(new_name)))return send_json(r,400,"{\"error\":\"invalid_display_name\"}");trim_name(new_name);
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
static int history_slot_locked(void)
{
    int candidate=-1;for(size_t i=0;i<HISTORY_CAPACITY;++i)if(!s_history[i].used)return(int)i;
    for(size_t i=0;i<HISTORY_CAPACITY;++i){history_record_t *m=&s_history[i];bool active=m->outgoing&&(strcmp(m->status,"Provisional")==0||strcmp(m->status,"Sending")==0||strcmp(m->status,"Sent, awaiting confirmation")==0);if(!active&&(candidate<0||m->time_ms<s_history[candidate].time_ms))candidate=(int)i;}
    return candidate;
}
uint32_t mesh_web_reserve_outbound(const char *destination,const char *text,const char *name)
{
    uint32_t handle=0;int history_slot;size_t status_slot=STATUS_CAPACITY;
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);history_slot=history_slot_locked();
    if(history_slot>=0){portENTER_CRITICAL(&s_status_mux);for(size_t i=0;i<STATUS_CAPACITY;++i)if(!s_outbound[i].used){status_slot=i;break;}
        if(status_slot<STATUS_CAPACITY){for(size_t attempt=0;attempt<STATUS_CAPACITY+3;++attempt){if(++s_next_handle==0)++s_next_handle;if(s_next_handle>=UINT32_MAX-1)continue;bool in_use=false;for(size_t i=0;i<STATUS_CAPACITY;++i)if(s_outbound[i].used&&s_outbound[i].handle==s_next_handle){in_use=true;break;}if(!in_use){handle=s_next_handle;break;}}if(handle)s_outbound[status_slot]=(outbound_status_t){.used=true,.handle=handle,.state=STATUS_QUEUED};else status_slot=STATUS_CAPACITY;}portEXIT_CRITICAL(&s_status_mux);}
    if(handle){history_record_t *m=&s_history[history_slot];memset(m,0,sizeof(*m));m->used=m->outgoing=true;m->broadcast=mesh_node_id_is_broadcast(destination);m->handle=handle;m->origin_boot_id=s_boot_id;snprintf(m->source,sizeof(m->source),"%s",s_node_id);snprintf(m->destination,sizeof(m->destination),"%s",destination);snprintf(m->name,sizeof(m->name),"%s",name);snprintf(m->text,sizeof(m->text),"%s",text);snprintf(m->status,sizeof(m->status),"Provisional");m->time_ms=(uint64_t)(esp_timer_get_time()/1000);}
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
            for(size_t i=0;i<HISTORY_CAPACITY;++i){history_record_t *m=&s_history[i];if(m->used&&m->recovered&&!m->outgoing&&!strcmp(m->source,e.source)&&!strcmp(m->destination,e.destination)&&!strcmp(m->name,e.name)&&!strcmp(m->text,e.text)){m->recovered=false;m->origin_boot_id=s_boot_id;snprintf(m->status,sizeof(m->status),"Received");m->time_ms=(uint64_t)(esp_timer_get_time()/1000);m->seq=next_sequence_locked();incoming=*m;break;}}
            if(!incoming.used){int slot=history_slot_locked();if(slot<0){++s_history_drops;ESP_LOGW(TAG,"incoming message dropped because history has no eligible slot");}else{history_record_t *m=&s_history[slot];memset(m,0,sizeof(*m));m->used=m->visible=true;m->origin_boot_id=s_boot_id;m->broadcast=mesh_node_id_is_broadcast(e.destination);snprintf(m->source,sizeof(m->source),"%s",e.source);snprintf(m->destination,sizeof(m->destination),"%s",e.destination);snprintf(m->name,sizeof(m->name),"%s",e.name);snprintf(m->text,sizeof(m->text),"%s",e.text);snprintf(m->status,sizeof(m->status),"Received");m->time_ms=(uint64_t)(esp_timer_get_time()/1000);m->seq=next_sequence_locked();incoming=*m;}}
        }
        reconcile_statuses_locked();
        xSemaphoreGive(s_storage_lock);
        if(incoming.used)(void)submit_history_record(&incoming);
        mesh_storage_message_t recovered;
        if(mesh_storage_load_recent(&recovered,0)){
            bool duplicate=false;int slot=-1;bool outgoing=!strcmp(recovered.direction,"outgoing");
            xSemaphoreTake(s_storage_lock,portMAX_DELAY);
            for(size_t i=0;i<HISTORY_CAPACITY;++i){history_record_t *m=&s_history[i];if(!m->used){if(slot<0)slot=(int)i;continue;}if(m->outgoing==outgoing&&(!outgoing||m->origin_boot_id==recovered.record_boot_id)&&m->id==recovered.msg_id&&!strcmp(m->source,recovered.source)&&!strcmp(m->destination,recovered.destination)&&!strcmp(m->name,recovered.name)&&!strcmp(m->text,recovered.text)){duplicate=true;break;}}
            if(!duplicate&&slot>=0){history_record_t *m=&s_history[slot];memset(m,0,sizeof(*m));m->used=m->visible=m->recovered=true;m->origin_boot_id=recovered.record_boot_id;m->outgoing=outgoing;m->broadcast=!strcmp(recovered.kind,"broadcast");m->id=recovered.msg_id;strcpy(m->source,recovered.source);strcpy(m->destination,recovered.destination);strcpy(m->name,recovered.name);strcpy(m->text,recovered.text);strcpy(m->status,recovered.status);m->time_ms=(uint64_t)(esp_timer_get_time()/1000);m->seq=next_sequence_locked();}
            xSemaphoreGive(s_storage_lock);
            if(duplicate||slot>=0)mesh_storage_ack_recovery(&recovered);else mesh_storage_defer_recovery(&recovered);
        }
    }
}
static esp_err_t messages_handler(httpd_req_t *r)
{
    s_last_poll_s=(uint32_t)(esp_timer_get_time()/1000000);
    char query[32];uint32_t since=0;if(httpd_req_get_url_query_str(r,query,sizeof(query))==ESP_OK){char value[16];if(httpd_query_key_value(query,"since",value,sizeof(value))==ESP_OK){char *end;unsigned long v=strtoul(value,&end,10);if(*end||v>UINT32_MAX)return send_json(r,400,"{\"error\":\"invalid_sequence\"}");since=(uint32_t)v;}}
    history_record_t copy[8];size_t count=0;uint32_t current;bool reset;
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);reconcile_statuses_locked();current=s_sequence;reset=since>current;
    if(!reset){for(size_t i=0;i<HISTORY_CAPACITY&&count<8;++i)if(s_history[i].used&&s_history[i].visible&&s_history[i].seq>since)copy[count++]=s_history[i];}
    xSemaphoreGive(s_storage_lock);
    for(size_t i=1;i<count;++i){history_record_t item=copy[i];size_t j=i;while(j&&copy[j-1].seq>item.seq){copy[j]=copy[j-1];--j;}copy[j]=item;}
    uint32_t cursor=count==8?copy[count-1].seq:current;
    char json[4096];size_t used=(size_t)snprintf(json,sizeof(json),"{\"sequence\":%u,\"current_sequence\":%u,\"reset\":%s,\"more\":%s,\"messages\":[",(unsigned)cursor,(unsigned)current,reset?"true":"false",count==8?"true":"false");
    for(size_t i=0;i<count;++i){history_record_t *m=&copy[i];if(i)json[used++]=',';int n=snprintf(json+used,sizeof(json)-used,"{\"seq\":%u,\"id\":%u,\"handle\":%u,\"time_ms\":%llu,\"outgoing\":%s,\"source\":",(unsigned)m->seq,(unsigned)m->id,(unsigned)m->handle,(unsigned long long)m->time_ms,m->outgoing?"true":"false");used+=(size_t)n;
        if(!json_append_string(json,sizeof(json),&used,m->source))return ESP_ERR_NO_MEM;
        strcat(json+used,",\"destination\":");used+=strlen(",\"destination\":");if(!json_append_string(json,sizeof(json),&used,m->destination))return ESP_ERR_NO_MEM;
        n=snprintf(json+used,sizeof(json)-used,",\"broadcast\":%s",m->broadcast?"true":"false");if(n<0||(size_t)n>=sizeof(json)-used)return ESP_ERR_NO_MEM;used+=(size_t)n;
        strcat(json+used,",\"name\":");used+=strlen(",\"name\":");if(!json_append_string(json,sizeof(json),&used,m->name))return ESP_ERR_NO_MEM;
        strcat(json+used,",\"text\":");used+=strlen(",\"text\":");if(!json_append_string(json,sizeof(json),&used,m->text))return ESP_ERR_NO_MEM;
        strcat(json+used,",\"status\":");used+=strlen(",\"status\":");if(!json_append_string(json,sizeof(json),&used,m->status))return ESP_ERR_NO_MEM;
        strcat(json+used,",\"origin\":");used+=strlen(",\"origin\":");if(!json_append_string(json,sizeof(json),&used,m->recovered?"recovered":"ram"))return ESP_ERR_NO_MEM;
        n=snprintf(json+used,sizeof(json)-used,",\"unconfirmed\":%s",m->recovered&&m->outgoing&&strcmp(m->status,"Delivered")?"true":"false");if(n<0||(size_t)n>=sizeof(json)-used)return ESP_ERR_NO_MEM;used+=(size_t)n;
        if(used+2>=sizeof(json))return ESP_ERR_NO_MEM;
        json[used++]='}';json[used]=0;
    }
    if(used+3>=sizeof(json))return ESP_ERR_NO_MEM;
    strcat(json+used,"]}");return send_json(r,200,json);
}
static esp_err_t send_handler(httpd_req_t *r)
{
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);bool resetting=s_factory_reset_pending;xSemaphoreGive(s_storage_lock);
    if(resetting)return send_json(r,409,"{\"error\":\"factory_reset_running\"}");
    char body[MAX_BODY+1],destination[5],text[MESH_MAX_PAYLOAD];int got=receive_body(r,body);
    if(got<0||!json_field(body,(size_t)got,"destination",destination,sizeof(destination))||!json_field(body,(size_t)got,"text",text,sizeof(text))||!text[0]||!mesh_utf8_valid((const uint8_t *)text,strlen(text),true)||!message_has_content(text))return send_json(r,400,"{\"error\":\"invalid_request\"}");
    bool broadcast=mesh_node_id_is_broadcast(destination);if(!broadcast&&(!mesh_node_id_numeric_valid(destination)||strcmp(destination,s_node_id)==0))return send_json(r,400,"{\"error\":\"invalid_destination\"}");
    if(strlen(text)>mesh_web_max_message_bytes())return send_json(r,400,"{\"error\":\"message_too_long\"}");
    xSemaphoreTake(s_storage_lock,portMAX_DELAY);bool radio_ready=strcmp(s_radio,"Ready")==0,reset_again=s_factory_reset_pending;xSemaphoreGive(s_storage_lock);
    if(reset_again)return send_json(r,409,"{\"error\":\"factory_reset_running\"}");
    if(!radio_ready||!s_sender)return send_json(r,409,"{\"error\":\"radio_not_ready\"}");
    char local_name[MESH_MAX_NAME_BYTES+1];mesh_web_copy_name(local_name);uint32_t handle=mesh_web_reserve_outbound(destination,text,local_name);
    if(handle==UINT32_MAX)return send_json(r,409,"{\"error\":\"history_capacity_full\"}");
    if(handle==UINT32_MAX-1)return send_json(r,409,"{\"error\":\"status_capacity_full\"}");
    uint32_t id=0;mesh_web_send_error_t send_error;
    if(!s_sender(destination,(const uint8_t *)text,strlen(text),handle,&id,&send_error)){mesh_web_cancel_outbound(handle);return send_error==MESH_WEB_SEND_PENDING_FULL?send_json(r,409,"{\"error\":\"pending_table_full\"}"):send_error==MESH_WEB_SEND_QUEUE_FULL?send_json(r,409,"{\"error\":\"queue_full\"}"):send_json(r,500,"{\"error\":\"internal_error\"}");}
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
static void generate_ap_password(void)
{
    /* No 0/O or 1/l/I: the passphrase may be read off a serial console by hand. */
    static const char alphabet[] =
        "abcdefghijkmnpqrstuvwxyz23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
    for (size_t i = 0; i < (size_t)AP_PASSWORD_LEN; ++i)
        s_ap_password[i] = alphabet[esp_random() % (sizeof(alphabet) - 1U)];
    s_ap_password[AP_PASSWORD_LEN] = '\0';
}

/*
 * The AP passphrase is a per-device secret generated here and kept in NVS.
 * Anything derived from the MAC address, the node ID or a compiled-in constant
 * is public information, so it identifies the device without authenticating
 * anyone. NVS is erased by a factory reset, which therefore rotates it.
 */
static void load_or_create_ap_password(void)
{
    nvs_handle_t handle = 0;
    size_t length = sizeof(s_ap_password);
    bool created = false;

    if (nvs_open(NVS_NS, NVS_READWRITE, &handle) != ESP_OK) {
        generate_ap_password();
        ESP_LOGW(TAG, "NVS unavailable; AP password changes on every boot");
        return;
    }

    if (nvs_get_str(handle, "ap_password", s_ap_password, &length) != ESP_OK ||
        strlen(s_ap_password) < 8) {
        generate_ap_password();
        if (nvs_set_str(handle, "ap_password", s_ap_password) == ESP_OK &&
            nvs_commit(handle) == ESP_OK) {
            created = true;
        } else {
            ESP_LOGW(TAG, "AP password could not be saved; it changes on every boot");
        }
    }
    nvs_close(handle);

    /* Printed once, when the passphrase is created. A factory reset erases NVS,
     * so the next boot creates and prints a new one. Never logged elsewhere. */
    if (created) ESP_LOGW(TAG, "AP password created: %s", s_ap_password);
}

static esp_err_t web_start(void)
{
    static const httpd_uri_t uris[]={{.uri="/",.method=HTTP_GET,.handler=index_handler},{.uri="/generate_204",.method=HTTP_GET,.handler=captive_check_handler},{.uri="/hotspot-detect.html",.method=HTTP_GET,.handler=captive_check_handler},{.uri="/connecttest.txt",.method=HTTP_GET,.handler=captive_check_handler},{.uri="/ncsi.txt",.method=HTTP_GET,.handler=captive_check_handler},{.uri="/api/state",.method=HTTP_GET,.handler=state_handler},{.uri="/api/messages",.method=HTTP_GET,.handler=messages_handler},{.uri="/api/send",.method=HTTP_POST,.handler=send_handler},{.uri="/api/setup",.method=HTTP_POST,.handler=setup_handler},{.uri="/api/name",.method=HTTP_POST,.handler=name_handler},{.uri="/api/storage/test",.method=HTTP_GET,.handler=storage_test_status_handler},{.uri="/api/storage/test",.method=HTTP_POST,.handler=storage_test_start_handler},{.uri="/api/logs",.method=HTTP_GET,.handler=logs_handler},{.uri="/api/factory-reset",.method=HTTP_POST,.handler=factory_reset_handler}};
    httpd_config_t c=HTTPD_DEFAULT_CONFIG(); c.max_open_sockets=7; c.max_uri_handlers=sizeof(uris)/sizeof(uris[0]); c.lru_purge_enable=true; c.stack_size=9216;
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
    if(e!=ESP_OK){s_boot_state=MESH_BOOT_STORAGE_ERROR;ESP_LOGE(TAG,"NVS init failed; refusing to erase: %s",esp_err_to_name(e));}
    else {
        nvs_handle_t h=0; uint8_t complete=0; size_t ni=sizeof(s_node_id),nn=sizeof(s_name);
        e=nvs_open(NVS_NS,NVS_READONLY,&h);
        if(e==ESP_OK){esp_err_t ce=nvs_get_u8(h,"setup_complete",&complete); if(ce==ESP_ERR_NVS_NOT_FOUND)complete=0; else if(ce!=ESP_OK)s_boot_state=MESH_BOOT_STORAGE_ERROR;
            if(complete==1){if(nvs_get_str(h,"node_id",s_node_id,&ni)!=ESP_OK||nvs_get_str(h,"display_name",s_name,&nn)!=ESP_OK||!mesh_node_id_numeric_valid(s_node_id)||!name_valid(s_name,strlen(s_name)))s_boot_state=MESH_BOOT_STORAGE_ERROR;else s_boot_state=MESH_BOOT_CONFIGURED;}
            else if(complete==0)s_boot_state=MESH_BOOT_UNCONFIGURED;else s_boot_state=MESH_BOOT_STORAGE_ERROR;
            nvs_close(h);
        } else if(e==ESP_ERR_NVS_NOT_FOUND)s_boot_state=MESH_BOOT_UNCONFIGURED;else s_boot_state=MESH_BOOT_STORAGE_ERROR;
    }
    load_or_create_ap_password();
    esp_netif_init(); if(esp_event_loop_create_default()!=ESP_OK)return ESP_FAIL; s_ap_netif=esp_netif_create_default_wifi_ap();if(!s_ap_netif)return ESP_FAIL;
    if(s_boot_state!=MESH_BOOT_CONFIGURED){uint8_t offer_dns=1;esp_err_t dns_option=esp_netif_dhcps_option(s_ap_netif,ESP_NETIF_OP_SET,ESP_NETIF_DOMAIN_NAME_SERVER,&offer_dns,sizeof(offer_dns));if(dns_option!=ESP_OK)ESP_LOGW(TAG,"could not offer AP DNS address: %s",esp_err_to_name(dns_option));}
    wifi_init_config_t cfg=WIFI_INIT_CONFIG_DEFAULT();if((e=esp_wifi_init(&cfg))!=ESP_OK)return e;
    wifi_config_t ap={0}; const char *ssid="Project Meshroom - Setup"; if(s_boot_state==MESH_BOOT_CONFIGURED){snprintf(s_ssid,sizeof(s_ssid),"Project Meshroom - %s",s_node_id);ssid=s_ssid;} else snprintf(s_ssid,sizeof(s_ssid),"Project Meshroom - Setup");
    if(strlen(ssid)>32)return ESP_ERR_INVALID_SIZE;
    memcpy(ap.ap.ssid,ssid,strlen(ssid));ap.ap.ssid_len=(uint8_t)strlen(ssid);ap.ap.max_connection=MAX_CLIENTS;
    /* An open AP let anyone in range reach the reset, setup, rename and send
     * endpoints. Association now requires the per-device passphrase. */
    ap.ap.authmode=WIFI_AUTH_WPA2_PSK;
    memcpy(ap.ap.password,s_ap_password,strlen(s_ap_password));
    if((e=esp_wifi_set_mode(WIFI_MODE_AP))!=ESP_OK||(e=esp_wifi_set_config(WIFI_IF_AP,&ap))!=ESP_OK||(e=esp_wifi_start())!=ESP_OK)return e;
    if((e=web_start())!=ESP_OK)return e;
    if(s_boot_state!=MESH_BOOT_CONFIGURED&&xTaskCreate(dns_task,"mesh_dns",3072,NULL,4,NULL)!=pdPASS)ESP_LOGW(TAG,"captive DNS task unavailable; use http://192.168.4.1");
    if(s_boot_state==MESH_BOOT_CONFIGURED){memcpy(node_id,s_node_id,sizeof(s_node_id));memcpy(display_name,s_name,sizeof(s_name));}
    *state=s_boot_state;ESP_LOGI(TAG,"AP ready: %s, boot state %d",ssid,(int)s_boot_state);return ESP_OK;
}
size_t mesh_web_max_message_bytes(void){xSemaphoreTake(s_storage_lock,portMAX_DELAY);size_t n=mesh_max_message_bytes(strlen(s_name));xSemaphoreGive(s_storage_lock);return n;}
uint32_t mesh_web_boot_id(void){return s_boot_id;}
void mesh_web_copy_name(char name[MESH_MAX_NAME_BYTES+1]){if(!name)return;xSemaphoreTake(s_storage_lock,portMAX_DELAY);memcpy(name,s_name,sizeof(s_name));xSemaphoreGive(s_storage_lock);}
void mesh_web_radio_state(const char *state,uint8_t version){if(state){xSemaphoreTake(s_storage_lock,portMAX_DELAY);snprintf(s_radio,sizeof(s_radio),"%s",state);s_radio_version=version;xSemaphoreGive(s_storage_lock);}}
void mesh_web_set_sender(mesh_web_sender_t sender){s_sender=sender;}
void mesh_web_incoming(const char *source,const char *destination,const char *name,const char *text){if(!source||!destination||!name||!text||!s_store_events)return;store_event_t e={.type=STORE_INCOMING};snprintf(e.source,sizeof(e.source),"%s",source);snprintf(e.destination,sizeof(e.destination),"%s",destination);snprintf(e.name,sizeof(e.name),"%s",name);snprintf(e.text,sizeof(e.text),"%s",text);if(xQueueSend(s_store_events,&e,0)!=pdTRUE){++s_dropped_incoming;mesh_storage_diag_t diag={.code="history_queue_drop",.detail="incoming history queue full"};(void)mesh_storage_submit_diag_event(&diag);}}
void mesh_web_tx_result(uint32_t handle,bool success,bool awaiting_ack){if(!s_store_events)return;outbound_state_t state=!success?STATUS_FAILED:awaiting_ack?STATUS_AWAITING:STATUS_SENT;portENTER_CRITICAL(&s_status_mux);for(size_t i=0;i<STATUS_CAPACITY;++i)if(s_outbound[i].used&&s_outbound[i].handle==handle){s_outbound[i].state=state;break;}portEXIT_CRITICAL(&s_status_mux);history_record_t copy={0};xSemaphoreTake(s_storage_lock,portMAX_DELAY);for(size_t i=0;i<HISTORY_CAPACITY;++i)if(s_history[i].used&&s_history[i].handle==handle){const char *status=status_text(state);if(strcmp(s_history[i].status,status)){snprintf(s_history[i].status,sizeof(s_history[i].status),"%s",status);s_history[i].seq=next_sequence_locked();if(s_history[i].visible)copy=s_history[i];}break;}xSemaphoreGive(s_storage_lock);if(copy.used)(void)submit_history_record(&copy);store_event_t e={.type=STORE_TX,.id=handle};if(xQueueSend(s_store_events,&e,0)!=pdTRUE){++s_dropped_status;ESP_LOGW(TAG,"outgoing status event deferred to reconciliation");}}
void mesh_web_delivered(uint32_t handle){if(!s_store_events)return;portENTER_CRITICAL(&s_status_mux);for(size_t i=0;i<STATUS_CAPACITY;++i)if(s_outbound[i].used&&s_outbound[i].handle==handle){s_outbound[i].state=STATUS_DELIVERED;break;}portEXIT_CRITICAL(&s_status_mux);history_record_t copy={0};xSemaphoreTake(s_storage_lock,portMAX_DELAY);for(size_t i=0;i<HISTORY_CAPACITY;++i)if(s_history[i].used&&s_history[i].handle==handle){if(strcmp(s_history[i].status,"Delivered")){snprintf(s_history[i].status,sizeof(s_history[i].status),"Delivered");s_history[i].seq=next_sequence_locked();copy=s_history[i];}break;}xSemaphoreGive(s_storage_lock);if(copy.used)(void)submit_history_record(&copy);store_event_t e={.type=STORE_DELIVERED,.id=handle};if(xQueueSend(s_store_events,&e,0)!=pdTRUE){++s_dropped_status;ESP_LOGW(TAG,"delivery status event deferred to reconciliation");}}
