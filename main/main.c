#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdbool.h>
#include <ctype.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/rmt_rx.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mqtt_client.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "lwip/sockets.h"
#include "cJSON.h"
#include "rf_learning.h"

#define VERSION "0.1.0"
#define RF_GPIO 27
#define RX_SYMBOLS 256
#define AP_WINDOW_MS 900000ULL
#define CFG_MAGIC 0x4e565444U
#define NS "nvt_doorbell"
#define AP_DEFAULT "NVTsetup2026"
typedef struct {
 uint32_t magic;
 char ssid[33], wifi_pass[65], broker[128], mqtt_user[65], mqtt_pass[129], topic[97], ap_pass[65];
 uint16_t port;
} config_t;
typedef struct {
 bool learned,learning,rf_saved,mqtt_connected,rf_ok,ap_active;
 uint8_t learn_presses;
 uint16_t pulses;
 uint32_t captures,valid_frames,matched_frames,rejected_frames,rings,tests,sent,offline_drop,queue_drop,rf_errors;
 uint64_t last_ring;
} stats_t;
typedef struct {uint64_t when;bool test;} ring_t;
typedef enum {CMD_LEARN=1,CMD_CANCEL,CMD_FORGET} rf_cmd_t;
static config_t cfg;
static stats_t stats;
static portMUX_TYPE guard=portMUX_INITIALIZER_UNLOCKED;
static QueueHandle_t rf_commands,ring_events,rx_queue;
static esp_netif_t *sta_netif;
static esp_mqtt_client_handle_t mqtt;
static bool nvs_ok,config_saved,scanning;
static char device[32],ap_name[33],event_topic[128],status_topic[128],mqtt_uri[160];
static uint32_t boot_id, event_seq;
static rf_engine_t engine;
static rmt_channel_handle_t rx_channel;
static rmt_symbol_word_t rx_buffer[RX_SYMBOLS];
static int32_t pulse_buffer[RX_SYMBOLS*2];
static uint64_t ms(void){return (uint64_t)(esp_timer_get_time()/1000);}
#define LOCK() portENTER_CRITICAL(&guard)
#define UNLOCK() portEXIT_CRITICAL(&guard)
static stats_t snapshot(void){LOCK();stats_t s=stats;UNLOCK();return s;}
static void sync_rf(void){
 LOCK();
 stats.learned=nvt_rf_frame_valid(&engine.saved);stats.learning=engine.learning;
 stats.learn_presses=engine.learn_presses;stats.pulses=engine.saved.count;
 stats.valid_frames=engine.valid_frames;stats.matched_frames=engine.matched_frames;stats.rejected_frames=engine.rejected_frames;
 UNLOCK();
}
static bool valid_host(const char *p){
 if(!*p)return true;
 for(;*p;p++)if(!isalnum((unsigned char)*p)&&*p!='.'&&*p!='-')return false;
 return true;
}
static bool valid_topic(const char *p){
 if(!*p)return false;
 for(;*p;p++)if(!isalnum((unsigned char)*p)&&*p!='/'&&*p!='_'&&*p!='-')return false;
 return true;
}
static bool config_valid(const config_t *v){
 return v->magic==CFG_MAGIC&&v->port&&memchr(v->ssid,0,sizeof(v->ssid))&&memchr(v->wifi_pass,0,sizeof(v->wifi_pass))
 &&memchr(v->broker,0,sizeof(v->broker))&&memchr(v->mqtt_user,0,sizeof(v->mqtt_user))&&memchr(v->mqtt_pass,0,sizeof(v->mqtt_pass))
 &&memchr(v->topic,0,sizeof(v->topic))&&memchr(v->ap_pass,0,sizeof(v->ap_pass))
 &&strlen(v->ap_pass)>=8&&strlen(v->ap_pass)<=63&&valid_host(v->broker)&&valid_topic(v->topic);
}
static bool save_blob(const char *key,const void *p,size_t n){
 if(!nvs_ok)return false;
 nvs_handle_t h;if(nvs_open(NS,NVS_READWRITE,&h)!=ESP_OK)return false;
 esp_err_t e=nvs_set_blob(h,key,p,n);if(e==ESP_OK)e=nvs_commit(h);nvs_close(h);return e==ESP_OK;
}
static void load_settings(void){
 memset(&cfg,0,sizeof(cfg));cfg.magic=CFG_MAGIC;cfg.port=1883;strcpy(cfg.topic,"nvt/doorbell/front");strcpy(cfg.ap_pass,AP_DEFAULT);
 rf_frame_t f={0};config_t tmp={0};nvs_handle_t h;
 if(nvs_ok&&nvs_open(NS,NVS_READONLY,&h)==ESP_OK){
  size_t n=sizeof(tmp);if(nvs_get_blob(h,"config",&tmp,&n)==ESP_OK&&n==sizeof(tmp)&&config_valid(&tmp)){cfg=tmp;config_saved=true;}
  n=sizeof(f);if(nvs_get_blob(h,"rf",&f,&n)!=ESP_OK||n!=sizeof(f)||!nvt_rf_frame_valid(&f))memset(&f,0,sizeof(f));
  nvs_close(h);
 }
 nvt_rf_init(&engine,&f);
 stats.rf_saved=nvt_rf_frame_valid(&f);sync_rf();
}
static void ring_enqueue(bool test){
 ring_t e={.when=ms(),.test=test};
 LOCK();if(test)stats.tests++;else{stats.rings++;stats.last_ring=e.when;}UNLOCK();
 if(xQueueSend(ring_events,&e,0)!=pdTRUE){LOCK();stats.queue_drop++;UNLOCK();}
}
static void handle_frame(const rf_frame_t *f,void *unused){
 (void)unused;
 rf_result_t r=nvt_rf_feed(&engine,f,ms());
 if(r==RF_RING)ring_enqueue(false);
 if(r==RF_LEARNED){
  bool ok=save_blob("rf",&engine.saved,sizeof(engine.saved));
  LOCK();stats.rf_saved=ok;UNLOCK();
 }
}
static bool rx_done(rmt_channel_handle_t ch,const rmt_rx_done_event_data_t *data,void *user){
 (void)ch;BaseType_t wake=pdFALSE;
 size_t n=data->num_symbols;
 xQueueSendFromISR((QueueHandle_t)user,&n,&wake);
 return wake==pdTRUE;
}
static void rf_task(void *arg){
 (void)arg;
 rmt_rx_channel_config_t c={.gpio_num=RF_GPIO,.clk_src=RMT_CLK_SRC_DEFAULT,.resolution_hz=1000000,.mem_block_symbols=RX_SYMBOLS};
 if(rmt_new_rx_channel(&c,&rx_channel)!=ESP_OK)goto fail;
 rmt_rx_event_callbacks_t callbacks={.on_recv_done=rx_done};
 if(rmt_rx_register_event_callbacks(rx_channel,&callbacks,rx_queue)!=ESP_OK||rmt_enable(rx_channel)!=ESP_OK)goto fail;
 rmt_receive_config_t limits={.signal_range_min_ns=1000,.signal_range_max_ns=20000000};
 LOCK();stats.rf_ok=true;UNLOCK();
 bool armed=false;
 while(1){
  rf_cmd_t cmd;
  while(xQueueReceive(rf_commands,&cmd,0)==pdTRUE){
   if(cmd==CMD_LEARN)nvt_rf_begin(&engine,ms());
   else if(cmd==CMD_CANCEL)nvt_rf_cancel(&engine);
   else if(cmd==CMD_FORGET){
    rf_frame_t empty={0};
    if(save_blob("rf",&empty,sizeof(empty))){nvt_rf_init(&engine,NULL);LOCK();stats.rf_saved=false;UNLOCK();}
   }
  }
  nvt_rf_tick(&engine,ms());sync_rf();
  if(!armed){
   if(rmt_receive(rx_channel,rx_buffer,sizeof(rx_buffer),&limits)!=ESP_OK){
    LOCK();stats.rf_errors++;UNLOCK();vTaskDelay(pdMS_TO_TICKS(200));continue;
   }
   armed=true;
  }
  size_t n=0;
  if(xQueueReceive(rx_queue,&n,pdMS_TO_TICKS(150))!=pdTRUE)continue;
  armed=false;
  if(n>RX_SYMBOLS)n=RX_SYMBOLS;
  size_t count=0;
  for(size_t i=0;i<n;i++){
   rmt_symbol_word_t s=rx_buffer[i];
   if(s.duration0)pulse_buffer[count++]=s.level0?(int32_t)s.duration0:-(int32_t)s.duration0;
   if(s.duration1)pulse_buffer[count++]=s.level1?(int32_t)s.duration1:-(int32_t)s.duration1;
  }
  LOCK();stats.captures++;UNLOCK();
  /* Full buffers may be truncated; accept only pieces with explicit gaps. */
  nvt_rf_split(pulse_buffer,count,n<RX_SYMBOLS,handle_frame,NULL);sync_rf();
 }
fail:
 LOCK();stats.rf_ok=false;stats.rf_errors++;UNLOCK();
 vTaskDelete(NULL);
}
static void mqtt_event(void *arg,esp_event_base_t base,int32_t id,void *data){
 (void)arg;(void)base;(void)data;
 if(id==MQTT_EVENT_CONNECTED){
  LOCK();stats.mqtt_connected=true;UNLOCK();
  esp_mqtt_client_publish(mqtt,status_topic,"online",0,1,1);
 }else if(id==MQTT_EVENT_DISCONNECTED||id==MQTT_EVENT_ERROR){
  LOCK();stats.mqtt_connected=false;UNLOCK();
 }
}
static void start_mqtt(void){
 if(!cfg.broker[0])return;
 snprintf(mqtt_uri,sizeof(mqtt_uri),"mqtt://%s:%u",cfg.broker,(unsigned)cfg.port);
 snprintf(event_topic,sizeof(event_topic),"%s/event",cfg.topic);
 snprintf(status_topic,sizeof(status_topic),"%s/status",cfg.topic);
 esp_mqtt_client_config_t mc={
  .broker.address.uri=mqtt_uri,
  .credentials={.client_id=device,.username=cfg.mqtt_user[0]?cfg.mqtt_user:NULL,.authentication.password=cfg.mqtt_pass[0]?cfg.mqtt_pass:NULL},
  .session={.keepalive=20,.last_will={.topic=status_topic,.msg="offline",.qos=1,.retain=1}},
  .network={.reconnect_timeout_ms=3000,.timeout_ms=2000}
 };
 mqtt=esp_mqtt_client_init(&mc);
 if(mqtt){esp_mqtt_client_register_event(mqtt,ESP_EVENT_ANY_ID,mqtt_event,NULL);esp_mqtt_client_start(mqtt);}
}
static void publisher(void *arg){
 (void)arg;ring_t e;
 while(xQueueReceive(ring_events,&e,portMAX_DELAY)==pdTRUE){
  stats_t s=snapshot();
  /* A stale event must not pop up the camera after reconnection. QoS0,
   * no retain, no offline queue. Device/boot/sequence uniquely identify it. */
  if(!mqtt||!s.mqtt_connected||ms()-e.when>3000){LOCK();stats.offline_drop++;UNLOCK();continue;}
  char payload[240];unsigned seq=++event_seq;
  snprintf(payload,sizeof(payload),"{\"type\":\"doorbell.ring\",\"device\":\"%s\",\"id\":\"%s-%08lx-%u\",\"source\":\"%s\",\"test\":%s,\"uptime_ms\":%llu}",
   device,device,(unsigned long)boot_id,seq,e.test?"test":"rf",e.test?"true":"false",(unsigned long long)e.when);
  int res=esp_mqtt_client_publish(mqtt,event_topic,payload,0,0,0);
  LOCK();if(res>=0)stats.sent++;else stats.offline_drop++;UNLOCK();
 }
 vTaskDelete(NULL);
}
static bool online(esp_netif_ip_info_t *ip){
 wifi_ap_record_t ap;
 return esp_wifi_sta_get_ap_info(&ap)==ESP_OK&&esp_netif_get_ip_info(sta_netif,ip)==ESP_OK&&ip->ip.addr!=0;
}
static bool via_ap(httpd_req_t *r){
 struct sockaddr_storage a={0};socklen_t n=sizeof(a);
 if(getsockname(httpd_req_to_sockfd(r),(struct sockaddr*)&a,&n)!=0)return false;
 if(a.ss_family==AF_INET)return ((struct sockaddr_in*)&a)->sin_addr.s_addr==inet_addr("192.168.4.1");
 if(a.ss_family==AF_INET6){const uint8_t *b=((struct sockaddr_in6*)&a)->sin6_addr.s6_addr;
  const uint8_t mapped[16]={0,0,0,0,0,0,0,0,0,0,255,255,192,168,4,1};return memcmp(b,mapped,16)==0;}
 return false;
}
static bool post_allowed(httpd_req_t *r){
 char h[8]={0};
 if(!via_ap(r)||httpd_req_get_hdr_value_str(r,"X-NVT-Setup",h,sizeof(h))!=ESP_OK||strcmp(h,"1")){
  httpd_resp_send_err(r,HTTPD_403_FORBIDDEN,"Connect to NVT-Doorbell-Setup Wi-Fi");return false;
 }
 return true;
}
static esp_err_t json_reply(httpd_req_t *r,cJSON *j){
 if(!j)return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"No memory");
 char *str=cJSON_PrintUnformatted(j);cJSON_Delete(j);
 if(!str)return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"No memory");
 httpd_resp_set_type(r,"application/json");httpd_resp_set_hdr(r,"Cache-Control","no-store");
 esp_err_t rc=httpd_resp_sendstr(r,str);cJSON_free(str);return rc;
}
static esp_err_t status_handler(httpd_req_t *r){
 cJSON *j=cJSON_CreateObject();if(!j)return json_reply(r,j);
 stats_t s=snapshot();esp_netif_ip_info_t ip={0};bool wifi=online(&ip);
 char address[20];snprintf(address,sizeof(address),IPSTR,IP2STR(&ip.ip));
 #define STR(k,v) cJSON_AddStringToObject(j,k,v)
 #define NUM(k,v) cJSON_AddNumberToObject(j,k,(double)(v))
 #define BOOL(k,v) cJSON_AddBoolToObject(j,k,v)
 STR("version",VERSION);STR("device",device);STR("ip",wifi?address:"0.0.0.0");STR("ap_ssid",ap_name);
 BOOL("wifi",wifi);BOOL("mqtt",s.mqtt_connected);BOOL("rf_ready",s.rf_ok);BOOL("learned",s.learned);
 BOOL("learning",s.learning);BOOL("rf_saved",s.rf_saved);BOOL("config_saved",config_saved);BOOL("nvs",nvs_ok);
 BOOL("can_edit",via_ap(r));BOOL("ap_active",s.ap_active);
 NUM("learn_presses",s.learn_presses);NUM("pulses",s.pulses);NUM("rf_gpio",RF_GPIO);
 NUM("captures",s.captures);NUM("valid_frames",s.valid_frames);NUM("matched_frames",s.matched_frames);NUM("rejected_frames",s.rejected_frames);
 NUM("rings",s.rings);NUM("tests",s.tests);NUM("sent",s.sent);NUM("offline_drop",s.offline_drop);NUM("queue_drop",s.queue_drop);NUM("rf_errors",s.rf_errors);
 NUM("uptime_s",ms()/1000);NUM("last_ring_ms",s.last_ring);NUM("free_heap",esp_get_free_heap_size());
 #undef STR
 #undef NUM
 #undef BOOL
 return json_reply(r,j);
}
static esp_err_t settings_handler(httpd_req_t *r){
 if(!via_ap(r))return httpd_resp_send_err(r,HTTPD_403_FORBIDDEN,"Connect to setup Wi-Fi");
 cJSON *j=cJSON_CreateObject();if(!j)return json_reply(r,j);
 cJSON_AddStringToObject(j,"ssid",cfg.ssid);cJSON_AddStringToObject(j,"broker",cfg.broker);
 cJSON_AddStringToObject(j,"mqtt_user",cfg.mqtt_user);cJSON_AddStringToObject(j,"topic",cfg.topic);
 cJSON_AddNumberToObject(j,"port",cfg.port);cJSON_AddBoolToObject(j,"wifi_password_saved",cfg.wifi_pass[0]!=0);
 cJSON_AddBoolToObject(j,"mqtt_password_saved",cfg.mqtt_pass[0]!=0);return json_reply(r,j);
}
static bool copy_field(cJSON*j,const char*k,char*out,size_t cap){
 cJSON *v=cJSON_GetObjectItemCaseSensitive(j,k);
 if(!cJSON_IsString(v)||!v->valuestring||strlen(v->valuestring)>=cap)return false;
 strcpy(out,v->valuestring);return true;
}
static bool read_config(httpd_req_t *r, config_t *v){
 if(r->content_len==0||r->content_len>2048)return false;
 char *body=calloc(1,r->content_len+1);if(!body)return false;
 size_t got=0;while(got<r->content_len){
  int n=httpd_req_recv(r,body+got,r->content_len-got);if(n<=0){free(body);return false;}got+=(size_t)n;
 }
 cJSON *j=cJSON_Parse(body);free(body);if(!j)return false;
 *v=cfg;char wp[65],mp[129],ap[65];
 bool ok=copy_field(j,"ssid",v->ssid,sizeof(v->ssid))&&copy_field(j,"wifi_pass",wp,sizeof(wp))
 &&copy_field(j,"broker",v->broker,sizeof(v->broker))&&copy_field(j,"mqtt_user",v->mqtt_user,sizeof(v->mqtt_user))
 &&copy_field(j,"mqtt_pass",mp,sizeof(mp))&&copy_field(j,"topic",v->topic,sizeof(v->topic))&&copy_field(j,"ap_pass",ap,sizeof(ap));
 cJSON *p=cJSON_GetObjectItemCaseSensitive(j,"port");
 if(!cJSON_IsNumber(p)||p->valuedouble<1||p->valuedouble>65535||p->valuedouble!=(int)p->valuedouble)ok=false;
 if(ok){
  v->port=(uint16_t)p->valueint;
  if(wp[0]||strcmp(v->ssid,cfg.ssid)){strcpy(v->wifi_pass,wp);}
  if(mp[0]||strcmp(v->broker,cfg.broker)||strcmp(v->mqtt_user,cfg.mqtt_user)){strcpy(v->mqtt_pass,mp);}
  if(!strcmp(wp,"-"))v->wifi_pass[0]=0;
  if(!strcmp(mp,"-"))v->mqtt_pass[0]=0;
  if(ap[0])strcpy(v->ap_pass,ap);
  ok=config_valid(v)&&(strlen(v->wifi_pass)==0||strlen(v->wifi_pass)>=8);
 }
 cJSON_Delete(j);return ok;
}
static void reboot_task(void *arg){(void)arg;vTaskDelay(pdMS_TO_TICKS(1200));esp_restart();}
static esp_err_t config_handler(httpd_req_t *r){
 if(!post_allowed(r))return ESP_OK;
 config_t v;if(!read_config(r,&v))return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Invalid settings");
 if(!save_blob("config",&v,sizeof(v)))return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"NVS save failed; settings unchanged");
 esp_err_t rc=httpd_resp_sendstr(r,"Saved. Restarting.");
 if(xTaskCreate(reboot_task,"reboot",2048,NULL,3,NULL)!=pdPASS)esp_restart();
 return rc;
}
static esp_err_t scan_handler(httpd_req_t *r){
 if(!via_ap(r))return httpd_resp_send_err(r,HTTPD_403_FORBIDDEN,"Connect to setup Wi-Fi");
 wifi_scan_config_t sc={.show_hidden=false};
 LOCK();scanning=true;UNLOCK();
 esp_err_t e=esp_wifi_scan_start(&sc,true);
 LOCK();scanning=false;UNLOCK();
 if(e!=ESP_OK)return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"Wi-Fi scan busy; retry");
 uint16_t n=0;esp_wifi_scan_get_ap_num(&n);if(n>20)n=20;
 if(n==0){esp_wifi_clear_ap_list();return json_reply(r,cJSON_CreateArray());}
 wifi_ap_record_t *a=calloc(n?n:1,sizeof(*a));
 if(!a){esp_wifi_clear_ap_list();return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"No memory");}
 e=esp_wifi_scan_get_ap_records(&n,a);
 if(e!=ESP_OK){free(a);esp_wifi_clear_ap_list();return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"Scan failed");}
 cJSON *j=cJSON_CreateArray();
 if(j)for(unsigned i=0;i<n;i++){
  char ssid[33];memcpy(ssid,a[i].ssid,32);ssid[32]=0;
  cJSON *it=cJSON_CreateObject();if(!it)continue;
  cJSON_AddStringToObject(it,"ssid",ssid);cJSON_AddNumberToObject(it,"rssi",a[i].rssi);cJSON_AddBoolToObject(it,"open",a[i].authmode==WIFI_AUTH_OPEN);cJSON_AddItemToArray(j,it);
 }
 free(a);return json_reply(r,j);
}
static esp_err_t cmd_handler(httpd_req_t *r){
 if(!post_allowed(r))return ESP_OK;
 rf_cmd_t cmd=!strcmp(r->uri,"/learn")?CMD_LEARN:!strcmp(r->uri,"/cancel")?CMD_CANCEL:CMD_FORGET;
 if(xQueueSend(rf_commands,&cmd,0)!=pdTRUE)return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"RF busy");
 return httpd_resp_sendstr(r,"OK");
}
static esp_err_t test_handler(httpd_req_t *r){
 if(!post_allowed(r))return ESP_OK;
 ring_enqueue(true);return httpd_resp_sendstr(r,"Test queued");
}
extern const unsigned char home_start[] asm("_binary_index_html_start");
static esp_err_t home_handler(httpd_req_t *r){
 httpd_resp_set_type(r,"text/html; charset=utf-8");httpd_resp_set_hdr(r,"Cache-Control","no-store");
 return httpd_resp_sendstr(r,(const char*)home_start);
}
static void start_http(void){
 httpd_handle_t h=NULL;httpd_config_t c=HTTPD_DEFAULT_CONFIG();c.stack_size=8192;c.max_uri_handlers=12;c.lru_purge_enable=true;
 ESP_ERROR_CHECK(httpd_start(&h,&c));
 const httpd_uri_t u[]={
  {.uri="/",.method=HTTP_GET,.handler=home_handler},
  {.uri="/status",.method=HTTP_GET,.handler=status_handler},
  {.uri="/settings",.method=HTTP_GET,.handler=settings_handler},
  {.uri="/scan",.method=HTTP_GET,.handler=scan_handler},
  {.uri="/config",.method=HTTP_POST,.handler=config_handler},
  {.uri="/learn",.method=HTTP_POST,.handler=cmd_handler},
  {.uri="/cancel",.method=HTTP_POST,.handler=cmd_handler},
  {.uri="/forget",.method=HTTP_POST,.handler=cmd_handler},
  {.uri="/test",.method=HTTP_POST,.handler=test_handler}
 };
 for(unsigned i=0;i<sizeof(u)/sizeof(u[0]);i++)ESP_ERROR_CHECK(httpd_register_uri_handler(h,&u[i]));
}
void app_main(void){
 esp_err_t e=nvs_flash_init();nvs_ok=e==ESP_OK; /* Do not erase existing NVS. */
 uint8_t mac[6];ESP_ERROR_CHECK(esp_read_mac(mac,ESP_MAC_WIFI_STA));
 snprintf(device,sizeof(device),"doorbell-%02x%02x%02x",mac[3],mac[4],mac[5]);
 snprintf(ap_name,sizeof(ap_name),"NVT-Doorbell-%02X%02X%02X",mac[3],mac[4],mac[5]);boot_id=esp_random();
 load_settings();rf_commands=xQueueCreate(4,sizeof(rf_cmd_t));ring_events=xQueueCreate(8,sizeof(ring_t));rx_queue=xQueueCreate(1,sizeof(size_t));
 if(!rf_commands||!ring_events||!rx_queue){printf("Queue allocation failed\n");return;}
 ESP_ERROR_CHECK(esp_netif_init());ESP_ERROR_CHECK(esp_event_loop_create_default());
 esp_netif_create_default_wifi_ap();sta_netif=esp_netif_create_default_wifi_sta();
 wifi_init_config_t init=WIFI_INIT_CONFIG_DEFAULT();if(!nvs_ok)init.nvs_enable=0;
 ESP_ERROR_CHECK(esp_wifi_init(&init));ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
 wifi_config_t ap={.ap={.channel=1,.max_connection=2,.authmode=WIFI_AUTH_WPA2_PSK}};
 memcpy(ap.ap.ssid,ap_name,strlen(ap_name));memcpy(ap.ap.password,cfg.ap_pass,strlen(cfg.ap_pass));
 ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP,&ap));
 wifi_config_t sta={0};
 if(cfg.ssid[0]){
  memcpy(sta.sta.ssid,cfg.ssid,strlen(cfg.ssid));memcpy(sta.sta.password,cfg.wifi_pass,strlen(cfg.wifi_pass));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA,&sta));
 }
 ESP_ERROR_CHECK(esp_wifi_start());esp_wifi_set_ps(WIFI_PS_NONE);
 if(cfg.ssid[0])esp_wifi_connect();
 LOCK();stats.ap_active=true;UNLOCK();
 start_mqtt();start_http();
 if(xTaskCreate(rf_task,"rf_rx",6144,NULL,6,NULL)!=pdPASS){LOCK();stats.rf_errors++;UNLOCK();}
 if(xTaskCreate(publisher,"mqtt_pub",4096,NULL,4,NULL)!=pdPASS){printf("Publisher allocation failed\n");}
 uint64_t ap_since=ms(),offline_since=0;
 for(;;){
  esp_netif_ip_info_t ip={0};bool up=online(&ip);stats_t s=snapshot();
  LOCK();bool scan=scanning;UNLOCK();
  if(up){offline_since=0;if(s.ap_active&&!scan&&ms()-ap_since>AP_WINDOW_MS){
   if(esp_wifi_set_mode(WIFI_MODE_STA)==ESP_OK){LOCK();stats.ap_active=false;UNLOCK();}
  }}else{
   if(!offline_since)offline_since=ms();
   if(!s.ap_active&&ms()-offline_since>60000&&esp_wifi_set_mode(WIFI_MODE_APSTA)==ESP_OK){
    esp_wifi_set_config(WIFI_IF_AP,&ap);ap_since=ms();LOCK();stats.ap_active=true;UNLOCK();
   }
   if(cfg.ssid[0]&&!scan)esp_wifi_connect();
  }
  vTaskDelay(pdMS_TO_TICKS(5000));
 }
}
