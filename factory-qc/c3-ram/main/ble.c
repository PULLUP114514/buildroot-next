#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "driver/uart.h"
#include "esp_bt.h"
#include "esp_rom_serial_output.h"
#include "esp_timer.h"
#include "hal/uart_ll.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static QueueHandle_t completions;
struct completion { uint16_t opcode; uint8_t status; };

#define SCAN_MS 10000
#define MAX_PEERS 256
static struct {
    uint8_t peers[MAX_PEERS][7];
    unsigned count;
    int strongest, overflow, listening;
    unsigned hci, meta, legacy, malformed;
} scan;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static const char *stage = "app";
static int stage_rc;
static uint16_t last_opcode;
static int history[7];
static unsigned steps;

static portMUX_TYPE marker_lock = portMUX_INITIALIZER_UNLOCKED;

static void clock_marker(unsigned *before, unsigned *width)
{
    const uint8_t tag = 0xa6;
    /* An empty UART makes both markers incur the same serialization delay. */
    esp_rom_output_tx_wait_idle(0);
    portENTER_CRITICAL(&marker_lock);
    uint32_t start = (uint32_t)esp_timer_get_time();
    uart_ll_write_txfifo(UART_LL_GET_HW(0), &tag, 1);
    uint32_t end = (uint32_t)esp_timer_get_time();
    portEXIT_CRITICAL(&marker_lock);
    *before = start;
    *width = end - start;
}

static void measure_clock(const char *nonce)
{
    unsigned t0, w0, t1, w1;
    clock_marker(&t0, &w0);
    vTaskDelay(pdMS_TO_TICKS(1750));
    clock_marker(&t1, &w1);
    char out[96];
    int n = snprintf(out, sizeof(out), "EPCLOCK1 %s %u %u %u %u\n",
                     nonce, t0, w0, t1, w1);
    uart_write_bytes(UART_NUM_0, out, n);
}

static void mark(const char *name, int rc)
{
    stage=name; stage_rc=rc;
    /* The D1 FEL bridge cannot drain the UART FIFO between requests.
     * Keep the detailed command statuses in SRAM, and poll them via HIST. */
    char tag=0;
    if (!strcmp(name,"controller-init")) tag='I';
    if (!strcmp(name,"controller-init-done")) tag=rc?'!':'i';
    if (!strcmp(name,"controller-enable-done")) tag=rc?'!':'E';
    if (!strcmp(name,"vhci-register-done")) tag=rc?'!':'V';
    if (!strcmp(name,"scanning")) tag='S';
    if (tag) uart_write_bytes(UART_NUM_0,&tag,1);
}

static bool reports(const uint8_t *data, size_t length, unsigned count)
{
    if (!count) return false;
    size_t used=0;
    for (unsigned i=0;i<count;i++) {
        if (length-used<10 || data[used+8]>31 || length-used<10u+data[used+8]) return false;
        used+=10u+data[used+8];
    }
    if (used!=length) return false;
    for (unsigned i=0;i<count;i++) {
        size_t size=10u+data[8];
        if (data[0]<=3 && data[1]<=1) {
            int rssi=(int8_t)data[size-1];
            unsigned j=0;
            while (j<scan.count && memcmp(scan.peers[j],data+1,7)) j++;
            if (j==scan.count) {
                if (j<MAX_PEERS) memcpy(scan.peers[scan.count++],data+1,7);
                else scan.overflow=1;
            }
            if (rssi>=-127 && rssi<=20 && (scan.strongest==127 || rssi>scan.strongest))
                scan.strongest=rssi;
        }
        data+=size;
    }
    return true;
}

static void can_send(void) {}
static int receive(uint8_t *p, uint16_t len)
{
    bool event=len>=3 && p[0]==4;
    size_t packet=event ? 3u+p[2] : 0;
    bool meta=event && p[1]==0x3e;
    bool legacy=meta && len>=4 && packet>=4 && p[3]==0x02;
    bool malformed=event && (len<packet || (meta && packet<4) || (legacy && packet<5));
    portENTER_CRITICAL(&lock);
    if (scan.listening) {
        if (legacy && !malformed) malformed=!reports(p+5,packet-5,p[4]);
        ++scan.hci;
        scan.meta+=meta;
        scan.legacy+=legacy;
        scan.malformed+=malformed || !event;
    }
    portEXIT_CRITICAL(&lock);
    /* VHCI buffers can include tail padding; lengths within HCI use p[2]. */
    if (event && !malformed && packet>=7 && p[1]==0x0e) {
        struct completion done = {p[4] | ((uint16_t)p[5] << 8), p[6]};
        xQueueSend(completions, &done, 0);
    }
    return 0;
}

static int command(uint16_t opcode, const uint8_t *args, uint8_t n)
{
    uint8_t pkt[36] = {1, opcode & 255, opcode >> 8, n};
    last_opcode=opcode;
    if (n) memcpy(pkt + 4, args, n);
    for (unsigned i = 0; i < 50 && !esp_vhci_host_check_send_available(); i++)
        vTaskDelay(pdMS_TO_TICKS(10) + 1);
    unsigned ix=steps < 7 ? steps++ : 6;
    if (!esp_vhci_host_check_send_available()) { history[ix]=-1; mark("hci-tx-timeout",-1); return -1; }
    esp_vhci_host_send_packet(pkt, n + 4);
    struct completion done;
    if (xQueueReceive(completions, &done, pdMS_TO_TICKS(1000)) != pdTRUE) {
        history[ix]=-2; mark("hci-ack-timeout",-2); return -2;
    }
    if (done.opcode != opcode) { history[ix]=-3; mark("hci-wrong-opcode",-3); return -3; }
    history[ix]=done.status;
    mark("hci-ack",done.status);
    return done.status;
}

static int scan_start(void)
{
    steps=0;
    for (unsigned i=0;i<7;i++) history[i]=-99;
    static const uint8_t le_meta[8]={0,0,0,0,0,0,0,0x20}, adv_report[8]={2,0,0,0,0,0,0,0};
    /* Passive, 50 ms window and interval, public own address, accept all. */
    static const uint8_t params[]={0,0x50,0,0x50,0,0,0}, enable[]={1,0};
    if (command(0x0c03,NULL,0) || command(0x0c01,le_meta,8) ||
        command(0x2001,adv_report,8) || command(0x200b,params,sizeof(params)))
        return 0;
    portENTER_CRITICAL(&lock);
    scan.count=0; scan.strongest=127; scan.overflow=0; scan.listening=1;
    scan.hci=0; scan.meta=0; scan.legacy=0; scan.malformed=0;
    portEXIT_CRITICAL(&lock);
    if (!command(0x200c,enable,sizeof(enable))) { mark("scanning",0); return 1; }
    portENTER_CRITICAL(&lock);
    scan.listening=0;
    portEXIT_CRITICAL(&lock);
    return 0;
}

void app_main(void)
{
    const char *boot="EPCBOOT app_main\n";
    while (*boot) esp_rom_output_tx_one_char(*boot++);
    uart_config_t uart = {.baud_rate=115200,.data_bits=UART_DATA_8_BITS,.parity=UART_PARITY_DISABLE,
        .stop_bits=UART_STOP_BITS_1,.flow_ctrl=UART_HW_FLOWCTRL_DISABLE,.source_clk=UART_SCLK_DEFAULT};
    if (uart_param_config(UART_NUM_0,&uart) || uart_set_pin(UART_NUM_0,21,20,-1,-1) ||
        uart_driver_install(UART_NUM_0,256,0,0,NULL,0)) return;
    mark("uart-ready",0);
    esp_bt_controller_config_t cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    const esp_vhci_host_callback_t cb = {.notify_host_send_available=can_send,.notify_host_recv=receive};
    int initialized=0, ready=0;
    char line[32], active[17] = {0};
    enum {IDLE, BUSY, DONE, FAILED} state=IDLE;
    unsigned used=0;
    TickType_t started=0;
    for (;;) {
        if (state==BUSY && xTaskGetTickCount()-started>=pdMS_TO_TICKS(SCAN_MS)) {
            static const uint8_t disable[]={0,0};
            portENTER_CRITICAL(&lock);
            scan.listening=0;
            portEXIT_CRITICAL(&lock);
            state=command(0x200c,disable,sizeof(disable))==0?DONE:FAILED;
            if (state==DONE) mark("stopped",0);
        }
        uint8_t c;
        if (uart_read_bytes(UART_NUM_0,&c,1,pdMS_TO_TICKS(50)+1)!=1) continue;
        if (c=='\n') {
            line[used]=0;
            if (used==22 && !memcmp(line,"CLOCK ",6) && strspn(line+6,"0123456789abcdef")==16) {
                if (state!=BUSY) measure_clock(line+6);
            } else if (used==21 && !memcmp(line,"HIST ",5) && strspn(line+5,"0123456789abcdef")==16) {
                char out[96];
                int n=snprintf(out,sizeof(out),"EPCHIST1 %s %u %d %d %d %d %d %d\n",line+5,
                               steps,history[0],history[1],history[2],history[3],history[4],history[5]);
                uart_write_bytes(UART_NUM_0,out,n);
            } else if (used==21 && !memcmp(line,"PING ",5) && strspn(line+5,"0123456789abcdef")==16) {
                char out[96];
                int n=snprintf(out,sizeof(out),"EPCPONG1 %s %s %d %04x\n",line+5,stage,stage_rc,last_opcode);
                uart_write_bytes(UART_NUM_0,out,n);
            } else if (used==21 && !memcmp(line,"SCAN ",5) && strspn(line+5,"0123456789abcdef")==16) {
                const char *nonce=line+5;
                if (strcmp(active,nonce) && state!=BUSY) {
                    memcpy(active,nonce,sizeof(active));
                    if (!initialized) {
                        initialized=1;
                        mark("controller-init",0);
                        completions=xQueueCreate(4,sizeof(struct completion));
                        int rc=completions?esp_bt_controller_init(&cfg):ESP_ERR_NO_MEM;
                        mark("controller-init-done",rc);
                        if (rc==ESP_OK) {
                            rc=esp_bt_controller_enable(ESP_BT_MODE_BLE); mark("controller-enable-done",rc);
                        }
                        if (rc==ESP_OK) {
                            rc=esp_vhci_host_register_callback(&cb); mark("vhci-register-done",rc);
                        }
                        ready=rc==ESP_OK;
                    }
                    state=ready && scan_start()?BUSY:FAILED;
                    started=xTaskGetTickCount();
                }
                char out[128];
                int n;
                if (state==DONE)
                    n=snprintf(out,sizeof(out),"EPCSCAN1 %s DONE %u %d %d %u %u %u %u\n",
                               active,scan.count,scan.strongest,scan.overflow,scan.hci,
                               scan.meta,scan.legacy,scan.malformed);
                else if (state==FAILED)
                    n=snprintf(out,sizeof(out),"EPCSCAN1 %s ERROR %s %d %04x\n",active,stage,stage_rc,last_opcode);
                else
                    n=snprintf(out,sizeof(out),"EPCSCAN1 %s %s\n",active,state==BUSY?"BUSY":"ERROR");
                uart_write_bytes(UART_NUM_0,out,n);
            }
            used=0;
        } else if (c>=' ' && c<='~' && used<sizeof(line)-1) line[used++]=c;
        else used=0;
    }
}
