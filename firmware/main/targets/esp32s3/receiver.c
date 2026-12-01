/* ESP32-S3 burst SDR over native USB Serial/JTAG and UART0. */
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "driver/usb_serial_jtag.h"
#include "esp_cpu.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_phy_cert_test.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "heap_memory_layout.h"
#include "nvs_flash.h"
#include "soc/soc.h"

#include "burst_serial.h"
#include "burst_gpio.h"
#include "burst_version.h"
#include "rx_recalibration.h"
#include "rx_tuning.h"
#include "rx_lo.h"
#include "esp_rom_sys.h"
#include "ring_capture.h"
#if CONFIG_ESP_SDR_LOCAL_UI
#include "sdr_local.h"
#include "esp_core_dump.h"
#include "esp_task_wdt.h"
#include "esp_flash.h"
#endif

/* Vendor S3 adctrig uses the 64 KiB aperture at 0x3fcd0000 (MAC_DUMP_USAGE=4).
 * The continuous ring also uses the two banks below it. Keep all three, in
 * both DRAM and IRAM aliases, out of the heap and static sections. */
SOC_RESERVE_MEMORY_REGION(RING_BANK_BASE, RING_BANK_END, s3_rf_dump);
#define IQ_WORDS 16380u
#define IQ_BUFFER ((uint32_t *)0x3fcd0000)
#define SRAM_OWNER_REG 0x600c101cu
extern void adctrig(uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t);
extern void stop_tx_tone(unsigned);
#define phy_stop_tx_tone stop_tx_tone
extern void rom_pbus_workmode(void);
#define phy_pbus_workmode rom_pbus_workmode
extern void rom_pbus_xpd_rx_on(unsigned);
#define phy_pbus_xpd_rx_on rom_pbus_xpd_rx_on
extern void rom_pbus_xpd_tx_off(void);
#define phy_pbus_xpd_tx_off rom_pbus_xpd_tx_off
extern void rom_set_rxclk_en(unsigned);
#define phy_set_rxclk_en rom_set_rxclk_en
extern void set_chanfreq(unsigned,unsigned);
extern void set_rf_freq_offset(unsigned,unsigned,int);
static void s3_tune(unsigned mhz);
static int s3_fofs; /* FOFS: PLL offset in kHz, applied from the next tune */
static unsigned calibrated_mhz; /* 0 — примусове перекалібрування (після сканування мереж) */
static uint32_t recal_max_us, recal_count; /* заміри для UP?: найдовше перекалібрування і скільки їх було */
static uint32_t cmdgap_max_us; /* найдовша перерва між опитуваннями команд хоста (UP?) */
uint32_t sdr_local_cmdgap(void) { uint32_t v = cmdgap_max_us; cmdgap_max_us = 0; return v; }
uint32_t sdr_local_recal_stats(uint32_t *count) { uint32_t v = recal_max_us; *count = recal_count; recal_max_us = 0; recal_count = 0; return v; }
static void s3_tune(unsigned mhz) {
    if (calibrated_mhz != mhz) {
        int64_t t0 = esp_timer_get_time();
        rx_recalibrate(mhz);
        uint32_t d = (uint32_t)(esp_timer_get_time() - t0);
        if (d > recal_max_us) recal_max_us = d;
        recal_count++;
        calibrated_mhz = mhz;
    }
    rx_lo_plan_t plan=rx_lo_plan(mhz);
    /* A PLL offset also requires direct tuning on Wi-Fi channel frequencies. */
    bool channel=!s3_fofs && ((mhz>=2412 && mhz<=2472 && (mhz-2412)%5==0)||mhz==2484);
    rx_lo_select(false);
    set_chanfreq(channel?mhz:2412,0);
    if(!channel)set_rf_freq_offset(0,plan.mhz,plan.offset_khz+s3_fofs);
}

#define S3_FREQ_MIN RX_FREQ_MIN
#define S3_FREQ_MAX RX_FREQ_MAX
static unsigned frequency_mhz=2412;
static bool rx_ready;
#ifdef S3_RF_PROBE
static unsigned rx_clock=0;
static unsigned rx_source,rx_mode,rx_flag,rx_wide,rx_prep=3,rx_pack,rx_agc;
#else
enum { rx_source=0,rx_mode=0,rx_flag=0,rx_wide=0,rx_prep=3,rx_pack=0,rx_agc=0 };
#endif
extern void force_rx_gain(unsigned,unsigned,unsigned);
static int rx_filter=-1; /* -1 restores the PHY-calibrated automatic mode. */
#if CONFIG_ESP_SDR_LOCAL_UI
static unsigned rx_filter_mhz;
#endif
extern unsigned rom_chip_i2c_readReg(unsigned,unsigned,unsigned);
extern void rom_chip_i2c_writeReg(unsigned,unsigned,unsigned,unsigned);
/* Apply only around an RX snapshot; restore before any retune. */
static unsigned rx_filter_saved[2];
static void rx_filter_apply(void) {
    for(unsigned j=0;j<2;j++) {
        rx_filter_saved[j]=rom_chip_i2c_readReg(0x67,0,4+j);
        if(rx_filter>=0)rom_chip_i2c_writeReg(0x67,0,4+j,(rx_filter_saved[j]&~63u)|(unsigned)rx_filter);
    }
}
static void rx_filter_restore(void) {
    if(rx_filter>=0)for(unsigned j=0;j<2;j++)rom_chip_i2c_writeReg(0x67,0,4+j,rx_filter_saved[j]);
}
/* Required by the stock RF test archive; no shell is exposed. */
int cmd_parse(char *cmd,char *name,int *argc,char **argv) {
    (void)cmd;(void)name;(void)argc;(void)argv;return -1;
}
#define send_bytes burst_serial_send
static void reply(const char *s) { (void)send_bytes(s,strlen(s)); }
#if CONFIG_ESP_SDR_ES3C28P
static bool emit_line(const char *s) { return send_bytes(s,strlen(s)); } /* багаторядкові відповіді board_ui_lines */
#endif
#include "burst_gain.h"
#include "burst_limits.h"

static void wifi_scan_settle(void);
#if CONFIG_ESP_SDR_LOCAL_UI
static bool sniff_on; /* прослуховування каналу Wi-Fi («Розумний дім») */
#endif
static void prepare_rx(void) {
#if CONFIG_ESP_SDR_LOCAL_UI
    if (sniff_on) {sdr_local_sniff_stop(); return;} /* знімок IQ — зупинити прослуховування (воно саме повертає режим знімків) */
#endif
    wifi_scan_settle(); /* фонове сканування мереж ще йде — дочекатись і повернути режим IQ */
    if(rx_ready)return;
    if(rx_prep==1){esp_wifi_set_channel(1,WIFI_SECOND_CHAN_NONE);force_rx_gain(1,55,0);rx_ready=true;return;}
    if(rx_prep==2){esp_wifi_set_channel(1,WIFI_SECOND_CHAN_NONE);rx_ready=true;return;}
    s3_tune(frequency_mhz);
    phy_stop_tx_tone(1);
    phy_pbus_workmode();
    phy_pbus_xpd_tx_off();
    phy_pbus_xpd_rx_on(1);
    phy_set_rxclk_en(1);
    gain_apply();
    rx_lo_select(rx_lo_plan(frequency_mhz).alternate);
    esp_rom_delay_us(3000);
    rx_ready=true;
}
/* A forced index update alone can leave continuous capture using stale RX
 * state until the next tune. Apply gain changes through the same receiver
 * setup as FREQ, before acknowledging the command. */
static void gain_reconfigure(void) {
    rx_ready=false;
    prepare_rx();
}
#include "filter_probe.h"

static size_t packed_size(unsigned n) { return (n*20u+7u)/8u; }
/* Two complete IQ10 samples occupy five bytes; an odd tail occupies three. */
static void pack_iq(unsigned n) {
    uint8_t *p=(uint8_t *)IQ_BUFFER;
    for(unsigned j=0;j<n;j+=2,p+=5) {
        uint32_t a=IQ_BUFFER[j]&0xfffffu;
        uint32_t b=j+1<n?IQ_BUFFER[j+1]&0xfffffu:0;
        p[0]=a;p[1]=a>>8;p[2]=(a>>16)|(b<<4);
        if(j+1<n){p[3]=b>>4;p[4]=b>>12;}
    }
}

/* IQ8 is signed two's complement I then Q. Retain each IQ10 field's
 * upper eight bits (arithmetic truncation). */
static void pack_iq8(unsigned n) {
    uint8_t *p=(uint8_t *)IQ_BUFFER;
    for(unsigned j=0;j<n;j++) {
        uint32_t w=IQ_BUFFER[j];p[2*j]=(w>>2)&255;p[2*j+1]=(w>>12)&255;
    }
}

static size_t wire_size(unsigned n,unsigned format) {
    return format==16?n*2:format==20?packed_size(n):n*4;
}
#ifdef SAMPLE_RATE_PROBE
/* Volatile, bounded dump-clock/source investigation; excluded from releases. */
static unsigned probe_source,probe_clock,probe_adc=4;
extern void rom_dac_rate_set(unsigned);
static bool probe_capture;
#endif
/* Raw snapshot into IQ_BUFFER; returns NULL or the error reply. */
static const char *capture_raw(unsigned n,unsigned divider,uint32_t *elapsed_us) {
    if(divider!=0 && divider!=1 && divider!=6)return "ERR rate\n";
    prepare_rx();
    
    for(unsigned j=0;j<n;j++)IQ_BUFFER[j]=0xa5a0055au;
    rx_filter_apply();
#ifdef SAMPLE_RATE_PROBE
    unsigned adc_saved=rom_chip_i2c_readReg(0x66,0,4);
    if(probe_adc<4)rom_chip_i2c_writeReg(0x66,0,4,(adc_saved&~12u)|(probe_adc<<2));
#endif
    uint32_t owner=REG_READ(SRAM_OWNER_REG);
    int64_t start=esp_timer_get_time();
    REG_WRITE(0x60033d5c,0);
    REG_WRITE(0x60033d90,rx_pack|((rx_pack+1)<<6)|((rx_pack+2)<<12)|((rx_pack+3)<<18)|(rx_agc<<24));
    REG_WRITE(SRAM_OWNER_REG,(owner&~15u)|4u);
    /* Native dump clocks verified with B210: bit15 halves 80 to 40 MS/s;
     * bit16 selects the 16 MS/s hardware path. No software resampling. */
    uint32_t rate_bits=divider==1?(1u<<15):divider==6?(1u<<16):0;
    uint32_t ctrl=0x80000000u|rate_bits|(rx_wide<<17)|(rx_flag<<16)|(rx_source<<20)|(rx_mode<<28)|n;
#ifdef S3_RF_PROBE
    ctrl|=rx_clock<<15;
#endif
#ifdef SAMPLE_RATE_PROBE
    if(probe_capture)ctrl=(ctrl&~0x7ff38000u)|(probe_source<<20)|(probe_clock<<15);
#endif
    REG_WRITE(0x60033d5c,ctrl);
    REG_WRITE(0x60033d5c,ctrl|(1u<<19));
    REG_WRITE(0x60033d5c,ctrl);
    while(!(REG_READ(0x60033d5c)&(1u<<18)) && esp_timer_get_time()-start<20000){}
    bool done=(REG_READ(0x60033d5c)&(1u<<18))!=0;
    uint32_t elapsed=esp_timer_get_time()-start;
    REG_WRITE(0x60033d5c,0);
    REG_WRITE(SRAM_OWNER_REG,owner);
    rx_filter_restore();
#ifdef SAMPLE_RATE_PROBE
    if(probe_adc<4)rom_chip_i2c_writeReg(0x66,0,4,adc_saved);
#endif
    if(!done)return "ERR capture_timeout\n";
    for(unsigned j=0;j<n;j++) {
        if(IQ_BUFFER[j]==0xa5a0055au)return "ERR capture_timeout\n";
    }
    *elapsed_us=elapsed;
    return NULL;
}
static bool capture(unsigned n,unsigned divider,unsigned format) {
    uint32_t elapsed;
    const char *err=capture_raw(n,divider,&elapsed);
    if(err){reply(err);return false;}
    size_t bytes=wire_size(n,format);
    if(format==16)pack_iq8(n);else if(format==20)pack_iq(n);
    uint32_t crc=esp_rom_crc32_le(0,(const uint8_t *)IQ_BUFFER,bytes);
    char h[96];
    snprintf(h,sizeof(h),"DATA %u %08" PRIx32 " %" PRIu32 "\n",n,crc,elapsed);
    return send_bytes(h,strlen(h)) && send_bytes(IQ_BUFFER,bytes);
}

#if CONFIG_ESP_SDR_LOCAL_UI
/* Services for on-device board UIs (Cardputer ADV, T-Dongle S3). The UI
 * runs in the command loop's idle slot, so it never overlaps a host
 * transaction. */
const uint32_t *sdr_local_capture(unsigned n,unsigned divider) {
    uint32_t elapsed;
    if(n<256 || n>IQ_WORDS || capture_raw(n,divider,&elapsed))return NULL;
    return IQ_BUFFER;
}
unsigned sdr_local_freq(void) { return frequency_mhz; }
/* Чи задавав комп'ютер частоту (FREQ) у цьому сеансі. Прилад бере собі частоту комп'ютера, коли той відпускає керування, —
 * але лише якщо той її справді задавав: інакше після перезапуску гетеродин стоїть на останній точці калібрування (2029 МГц),
 * і будь-який сеанс «лише спитати» (INFO) записував її в налаштування користувача (знайдено 01.12). */
static bool host_tuned;
bool sdr_local_host_tuned_take(void) { bool t = host_tuned; host_tuned = false; return t; }
void sdr_local_tune(unsigned mhz) {
    if(!rx_frequency_valid(mhz) || (mhz==frequency_mhz && !s3_fofs))return;
    frequency_mhz=mhz;s3_fofs=0;rx_ready=false;prepare_rx();
}
/* LO at 1 kHz resolution: whole MHz plus the FOFS PLL offset. */
void sdr_local_tune_khz(unsigned khz) {
    unsigned mhz=khz/1000;
    if(!rx_frequency_valid(mhz))return;
    frequency_mhz=mhz;s3_fofs=(int)(khz%1000);rx_ready=false;prepare_rx();
}
/* Continuous IQ run for an on-device consumer (cfg->iq_sink). */
void sdr_local_iq_run(const ring_config_t *c,ring_result_t *r) {
    prepare_rx();
    rx_filter_apply();
    ring_capture_run(c,r);
    rx_filter_restore();
}
int sdr_local_gain(void) { return gain_mode==GAIN_HARDWARE?-1:(int)gain_code; }
unsigned sdr_local_gain_max(void) { return gain_max(); }
/* Пошук мереж — штатним приймачем: закріплене для знімків IQ ручне підсилення знімаємо (АРП драйвера). Інакше сильні
 * близькі мережі перевантажують вхід і зникають зі списку, а з малим підсиленням зникають слабкі (замір 19.10, ручне
 * підсилення: 82 — 8 мереж без найсильніших, 20 — лише 2 найсильніші; АРП — 14). Гетеродин — у звичайному режимі (після
 * Панорами нижче 2210 МГц лишався режим «÷6/5»). Знімкам усе повертає wifi_scan_restore → prepare_rx. */
static void wifi_scan_radio_stock(void) {
    force_rx_gain(0, gain_code, 0);
    rx_lo_select(false);
}
/* Сканування мереж Wi-Fi штатним драйвером: тимчасово режим STA, активний скан усіх каналів, потім назад у режим
 * захоплення IQ (перекалібрування при наступному налаштуванні). Повертає кількість мереж або від'ємний код. */
int sdr_local_wifi_scan(wifi_ap_record_t *recs, uint16_t max) {
    wifi_scan_radio_stock();
    esp_wifi_set_promiscuous(false);
    esp_err_t e = esp_wifi_set_mode(WIFI_MODE_STA);
    uint16_t n = 0;
    if (e == ESP_OK) {
        wifi_scan_radio_stock();
        wifi_scan_config_t sc = {0};
        sc.scan_type = WIFI_SCAN_TYPE_ACTIVE; sc.scan_time.active.min = 60; sc.scan_time.active.max = 120;
        e = esp_wifi_scan_start(&sc, true);
        if (e == ESP_OK) {n = max; if (esp_wifi_scan_get_ap_records(&n, recs) != ESP_OK) n = 0;}
    }
    esp_wifi_set_mode(WIFI_MODE_NULL);
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);
    calibrated_mhz = 0; rx_ready = false;
    prepare_rx();
    return e == ESP_OK ? (int)n : -(int)e;
}
/* Фонове сканування (інтерфейс не замирає на ~2 с): старт, опитування в такті інтерфейсу, відновлення режиму IQ. */
static volatile bool scan_done_flag;
static bool scan_running;
static void scan_done_handler(void *arg, esp_event_base_t base, int32_t id, void *data) { scan_done_flag = true; }
static void wifi_scan_restore(void) {
    scan_running = false;
    esp_wifi_set_mode(WIFI_MODE_NULL);
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);
    calibrated_mhz = 0; rx_ready = false;
    prepare_rx();
}
bool sdr_local_wifi_scan_start_ex(const sdr_scan_opts_t *o) {
    static bool registered;
    if (scan_running) return true;
    if (!registered) registered = esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, scan_done_handler, NULL) == ESP_OK;
    wifi_scan_radio_stock(); /* ще до зміни режиму: драйвер, вмикаючи радіо, повертає регістри зі своєї копії */
    esp_wifi_set_promiscuous(false);
    scan_done_flag = false;
    if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) {wifi_scan_restore(); return false;}
    wifi_scan_radio_stock();
    wifi_scan_config_t sc = {0};
    unsigned dw = o ? o->dwell_ms : 0;
    if (o) {sc.channel = o->channel; sc.bssid = (uint8_t *)o->bssid; sc.show_hidden = o->show_hidden;}
    if (o && o->passive) {sc.scan_type = WIFI_SCAN_TYPE_PASSIVE; sc.scan_time.passive = dw ? dw : 150;} /* маяк — раз на ~102 мс */
    else {sc.scan_type = WIFI_SCAN_TYPE_ACTIVE; sc.scan_time.active.min = dw ? dw / 2 : 60; sc.scan_time.active.max = dw ? dw : 120;}
    scan_running = true;
    if (esp_wifi_scan_start(&sc, false) != ESP_OK) {wifi_scan_restore(); return false;}
    return true;
}
bool sdr_local_wifi_scan_start(void) { return sdr_local_wifi_scan_start_ex(NULL); }
bool sdr_local_wifi_scanning(void) { return scan_running; }
/* −1 — ще йде; ≥0 — кількість мереж (режим IQ уже повернуто); −2 — сканування не запускали. */
int sdr_local_wifi_scan_poll(wifi_ap_record_t *recs, uint16_t max) {
    if (!scan_running) return -2;
    if (!scan_done_flag) return -1;
    uint16_t n = max;
    if (esp_wifi_scan_get_ap_records(&n, recs) != ESP_OK) n = 0;
    wifi_scan_restore();
    return n;
}
static void wifi_scan_settle(void) {
    if (!scan_running) return;
    for (int i = 0; i < 400 && !scan_done_flag; i++) vTaskDelay(pdMS_TO_TICKS(10)); /* до 4 с */
    esp_wifi_scan_stop();
    esp_wifi_clear_ap_list();
    wifi_scan_restore();
}
/* Прослуховування каналу: режим STA без підключення, промiскуїтет лише кадрів керування й даних; закріплення
 * підсилення знято так само, як для пошуку мереж (до зміни режиму й після). */
static sdr_sniff_cb_t sniff_cb;
static wifi_promiscuous_filter_t sniff_saved;
static void sniff_rx(void *buf, wifi_promiscuous_pkt_type_t type) {
    sdr_sniff_cb_t cb = sniff_cb;
    if (!cb || (type != WIFI_PKT_MGMT && type != WIFI_PKT_DATA)) return;
    const wifi_promiscuous_pkt_t *p = (const wifi_promiscuous_pkt_t *)buf;
    cb(p->payload, p->rx_ctrl.sig_len, p->rx_ctrl.rssi, p->rx_ctrl.channel);
}
bool sdr_local_sniff_start(unsigned chan, sdr_sniff_cb_t cb) {
    if (sniff_on) {sniff_cb = cb; return sdr_local_sniff_chan(chan);}
    wifi_scan_settle();
    wifi_scan_radio_stock();
    esp_wifi_set_promiscuous(false);
    if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) {wifi_scan_restore(); return false;}
    wifi_scan_radio_stock();
    esp_wifi_get_promiscuous_filter(&sniff_saved);
    wifi_promiscuous_filter_t f = {.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA};
    esp_wifi_set_promiscuous_filter(&f);
    sniff_cb = cb;
    esp_wifi_set_promiscuous_rx_cb(sniff_rx);
    sniff_on = true;
    if (esp_wifi_set_promiscuous(true) != ESP_OK || esp_wifi_set_channel(chan, WIFI_SECOND_CHAN_NONE) != ESP_OK) {sdr_local_sniff_stop(); return false;}
    return true;
}
bool sdr_local_sniff_chan(unsigned chan) { return sniff_on && chan >= 1 && chan <= 13 && esp_wifi_set_channel(chan, WIFI_SECOND_CHAN_NONE) == ESP_OK; }
bool sdr_local_sniffing(void) { return sniff_on; }
void sdr_local_sniff_stop(void) {
    if (!sniff_on) return;
    esp_wifi_set_promiscuous(false);
    esp_wifi_set_promiscuous_rx_cb(NULL);
    sniff_cb = NULL;
    esp_wifi_set_promiscuous_filter(&sniff_saved);
    sniff_on = false;
    wifi_scan_restore(); /* режим NULL, промiскуїтет для знімків, канал 1, prepare_rx — закріплене підсилення повертається */
}
void sdr_local_set_gain(int code) {
    if(code<0)gain_mode=GAIN_HARDWARE;
    else {gain_mode=GAIN_MANUAL;gain_code=(unsigned)code;}
    gain_reconfigure();
}
unsigned sdr_local_bandwidth(void) { return rx_filter<0?0:rx_filter_mhz; }
void sdr_local_set_bandwidth(unsigned mhz) {
    /* 0 — авто (калібрований PHY код, ~20 МГц канал Wi-Fi); 255 — найширший код (для оглядів 80/40 МГц, інакше «горб» ±15 МГц) */
    if(mhz==255){rx_filter=rx_bandwidth_dcap(0);rx_filter_mhz=255;return;}
    if(mhz && (mhz<RX_BANDWIDTH_MIN || mhz>RX_BANDWIDTH_MAX))return;
    rx_filter=mhz?rx_bandwidth_dcap(mhz):-1;rx_filter_mhz=mhz;
}
#endif

/* Continuous modes (ring_capture.c). Reports end with one text line:
 * <TAG> status detail units pairs elapsed_us late_max work_max_cycles
 *       frames drops abandoned ffts stopped_by_host */
static void ring_report(const char *tag,const ring_result_t *r) {
    char h[224];
    snprintf(h,sizeof(h),"%s %" PRIu32 " %" PRIu32 " %" PRIu32 " %" PRIu64 " %" PRIu64 " %" PRIu32
             " %" PRIu32 " %" PRIu32 " %" PRIu32 " %" PRIu32 " %" PRIu32 " %u\n",tag,r->status,r->detail,
             r->units,r->pairs,r->elapsed_us,r->late_max,r->work_max,r->frames,r->drops,r->abandoned,
             r->ffts,(unsigned)r->stopped_by_host);
    reply(h);
}
/* RINGCAP payload: "RINGDATA units rate_hz n0 n1 n2 crc32\n", then the units'
 * raw 32-bit IQ words back to back (gapless), then the RINGCAP report. */
static void ring_send_capture(const ring_result_t *r,unsigned rate) {
    uint32_t crc=0;
    for(unsigned u=0;u<r->units;u++) {
        const uint32_t *p=ring_capture_bank(r->cap[u].bank);
        unsigned first=r->cap[u].first,n=r->cap[u].count,head=RING_PAIRS-first;
        if(head>n)head=n;
        crc=esp_rom_crc32_le(crc,(const uint8_t *)(p+first),head*4);
        crc=esp_rom_crc32_le(crc,(const uint8_t *)p,(n-head)*4);
    }
    char h[128];
    snprintf(h,sizeof(h),"RINGDATA %" PRIu32 " %u %" PRIu32 " %" PRIu32 " %" PRIu32 " %08" PRIx32 "\n",
             r->units,ring_capture_rate_hz(rate),r->cap[0].count,r->units>1?r->cap[1].count:0,
             r->units>2?r->cap[2].count:0,crc);
    reply(h);
    for(unsigned u=0;u<r->units;u++) {
        const uint32_t *p=ring_capture_bank(r->cap[u].bank);
        unsigned first=r->cap[u].first,n=r->cap[u].count,head=RING_PAIRS-first;
        if(head>n)head=n;
        (void)send_bytes(p+first,head*4);
        if(n>head)(void)send_bytes(p,(n-head)*4);
    }
}
static bool ring_command(const char *line) {
    unsigned ms,rate,stride,upf,mode,units,nfft,sflag=0,n;char extra;int k;
    if(!strcmp(line,"DUAL?")){char h[48];snprintf(h,sizeof(h),"DUAL %u %u\n",(unsigned)ring_capture_dual_active()*(ring_capture_assist?1u:2u),(unsigned)ring_capture_core1_alive());reply(h);return true;}
    {int off;if(sscanf(line,"FOFS %d %c",&off,&extra)==1){s3_fofs=off;rx_ready=false;prepare_rx();reply("OK\n");return true;}}
    if(!strcmp(line,"DC?")){char h[16];snprintf(h,sizeof(h),"DC %u\n",ring_capture_dc_mode);reply(h);return true;}
    if(sscanf(line,"DC %u %c",&n,&extra)==1 && n<2){ring_capture_dc_mode=n;reply("OK\n");return true;}
    if(!strcmp(line,"ASSIST?")){char h[48];snprintf(h,sizeof(h),"ASSIST %u %" PRIu32 "\n",(unsigned)ring_capture_assist,ring_capture_c0_blocks);reply(h);return true;}
    if(sscanf(line,"DUAL %u %c",&n,&extra)==1 && n<3){ring_capture_set_dual(n!=0);ring_capture_assist=n==1;reply("OK\n");return true;}
    ring_config_t c={0};
    const char *tag;
    bool usb=burst_serial_port()==BURST_SERIAL_USB;
    if(!strcmp(line,"SPECINFO?")) {
        /* Worker profiles include 512 bins; retain the staged fallback when
         * the worker is unavailable or explicitly disabled. */
        if(ring_capture_dual_active())
            reply("SPECINFO {\"continuous\":true,\"transports\":[\"USB\"],\"profiles\":["
                  "[16000000,6,256,2,1],[16000000,6,512,2,2],[16000000,6,1024,2,4],[16000000,6,2048,3,7],"
                  "[40000000,1,256,5,3],[40000000,1,512,5,5],[40000000,1,1024,5,9],[40000000,1,2048,7,17],"
                  "[80000000,0,256,10,6],[80000000,0,512,12,10],[80000000,0,1024,14,16],[80000000,0,2048,14,30]]}\n");
        else
        reply("SPECINFO {\"continuous\":true,\"transports\":[\"USB\"],\"profiles\":["
              "[16000000,6,256,4,2],[16000000,6,512,6,3],[16000000,6,1024,8,4],[16000000,6,2048,6,8],"
              "[40000000,1,256,12,4],[40000000,1,512,12,6],[40000000,1,1024,18,10],[40000000,1,2048,10,20],"
              "[80000000,0,256,48,8],[80000000,0,512,32,12],[80000000,0,1024,24,16],[80000000,0,2048,16,24]]}\n");
        return true;
    }
    if(!strcmp(line,"RINGINFO?")) {
        /* The ring reserves 192 KiB of SRAM; report what the heap kept. */
        char h[96];
        snprintf(h,sizeof(h),"RINGINFO %u %u %u %u\n",(unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT),RING_BANKS,RING_THRESHOLD);
        reply(h);return true;
    }
    if(sscanf(line,"RING %u %u %c",&ms,&rate,&extra)==2) {
        c.mode=RING_MODE_STATS;c.rate=rate;c.duration_ms=ms;tag="RING";
        if(rate!=0 && rate!=1 && rate!=6){reply("ERR rate\n");return true;}
        if((!ms && !usb) || ms>86400000u){reply("ERR args\n");return true;}
    } else if(sscanf(line,"RINGCAP %u %u %c",&units,&rate,&extra)==2) {
        c.mode=RING_MODE_CAPTURE;c.rate=rate;c.capture_units=units;tag="RINGCAP";
        if(rate!=0 && rate!=1 && rate!=6){reply("ERR rate\n");return true;}
        if(!units || units>RING_BANKS){reply("ERR args\n");return true;}
    } else if(!strncmp(line,"SPEC ",5) &&
              (k=sscanf(line,"SPEC %u %u %u %u %u %u %u %c",&ms,&stride,&upf,&mode,&rate,&nfft,&sflag,&extra))>=4 && k<=7) {
        /* Optional 5th field: rate code 6 = 16, 1 = 40, 0 = 80 Msps (default 16). */
        if(k==4)rate=6;
        if(k<6)nfft=256;
        if(!ring_capture_valid_nfft(nfft)){reply("ERR nfft\n");return true;}
        if(rate!=0 && rate!=1 && rate!=6){reply("ERR rate\n");return true;}
        c.mode=RING_MODE_SPEC;c.rate=rate;c.nfft=nfft;c.duration_ms=ms;c.stride=stride;c.units_per_frame=upf;
        c.max_hold=mode==1;c.stats=k>=7&&sflag;tag="SPECEND";
        if(!usb){reply("ERR transport\n");return true;}
        if(!stride || stride>64 || !upf || upf>1000 || mode>1 || sflag>1 || ms>86400000u){reply("ERR args\n");return true;}
        char h[80];
        snprintf(h,sizeof(h),"SPEC %u %u %u %u\n",nfft,ring_capture_rate_hz(rate),RING_THRESHOLD,frequency_mhz);
        reply(h);
    } else if(sscanf(line,"IQS %u %u %u %u %u %u %c",&ms,&stride,&nfft,&rate,&upf,&mode,&extra)>=4) {
        /* IQS ms dec bits rate [shift] [mode]: continuous decimated IQ (IQS1 frames).
         * mode 0: FIR at 0 Hz IF; mode 2: +fs/4 shift first (LO tuned fs/4 below).
         * Default shift scales the 15-bit FIR output to the requested bits. */
        int kk=sscanf(line,"IQS %u %u %u %u %u %u",&ms,&stride,&nfft,&rate,&upf,&mode);
        if(kk<5)upf=nfft<15u?15u-nfft:0u;
        if(kk<6)mode=0;
        if(mode!=0 && mode!=2){reply("ERR mode\n");return true;}
        if(rate!=0 && rate!=1 && rate!=6){reply("ERR rate\n");return true;}
        if(!usb){reply("ERR transport\n");return true;}
        c.mode=RING_MODE_IQ;c.rate=rate;c.duration_ms=ms;c.iq_dec=stride;c.iq_bits=nfft;c.iq_shift=upf;c.iq_rot=mode==2;tag="IQSEND";
        char h[96];
        snprintf(h,sizeof(h),"IQS %u %u %u %u %u %u\n",ring_capture_rate_hz(rate),stride,nfft,upf,mode,frequency_mhz);
        reply(h);
    } else return false;
    ring_result_t r;
    prepare_rx();
    rx_filter_apply();
    esp_task_wdt_delete(NULL); /* стрім хоста (IQS/SPEC) може тривати довго — не стежити за головною задачею, доки він іде */
    ring_capture_run(&c,&r);
    esp_task_wdt_add(NULL);
    rx_filter_restore();
    if(c.mode==RING_MODE_CAPTURE && !r.status)ring_send_capture(&r,rate);
    ring_report(tag,&r);
    return true;
}

#if CONFIG_ESP_SDR_ES3C28P
static bool ui_test_cmd; /* SCREEN?/TAP/KEY — перевірка інтерфейсу з комп'ютера, не сеанс керування */
#endif
#if CONFIG_ESP_SDR_LOCAL_UI
/* WSCAN [P][H][C<канал>][B<aa:bb:cc:dd:ee:ff>][D<мс>] — пошук мереж Wi-Fi для пульта на комп'ютері (01.12): штатне
 * сканування драйвером (P — пасивне, без запитів зі своєю адресою; H — з прихованими мережами; C — лише один канал; B — лише
 * одна мережа за адресою; D — скільки слухати канал), далі рядок на мережу
 *   NET bssid канал другий_канал rssi захист phy wps ssid_hex     (phy: 1 b, 2 g, 4 n, 8 lr, 16 ax; другий: 0 немає, 1 вище, 2 нижче)
 * і «END кількість». «Сила сигналу моєї мережі» в пульті — WSCAN C6 Baa:… D30: один канал, одна адреса — кілька відповідей
 * за секунду (як сторінка приладу). Сеансова команда: інтерфейс приладу на цей час стоїть, після сканування приймач знову
 * в режимі IQ. */
static void wscan_command(const char *args) {
    static wifi_ap_record_t *recs; /* у PSRAM: BSS впритул до кільця приймача */
    if(!recs)recs=heap_caps_malloc(40*sizeof(wifi_ap_record_t)+8,MALLOC_CAP_SPIRAM);
    if(!recs){reply("ERR nomem\n");return;}
    sdr_scan_opts_t o={0};
    uint8_t *want=(uint8_t *)(recs+40); /* адреса мережі (драйвер читає її під час сканування) — у тому ж блоці PSRAM */
    for(const char *a=args;*a;a++){
        if(*a=='P')o.passive=true;
        else if(*a=='H')o.show_hidden=true;
        else if(*a=='C'){int c=atoi(a+1);if(c>=1&&c<=14)o.channel=(uint8_t)c;}
        else if(*a=='D'){int d=atoi(a+1);if(d>=10&&d<=1500)o.dwell_ms=(uint16_t)d;}
        else if(*a=='B'){unsigned m[6];if(sscanf(a+1,"%x:%x:%x:%x:%x:%x",&m[0],&m[1],&m[2],&m[3],&m[4],&m[5])==6){for(int j=0;j<6;j++)want[j]=(uint8_t)m[j];o.bssid=want;}
                         while(a[1]&&a[1]!=' ')a++;} /* адресу пропустити: у ній бувають літери B, C, D */
    }
    if(!sdr_local_wifi_scan_start_ex(&o)){reply("ERR scan\n");return;}
    int n=-1;
    for(int i=0;i<800 && (n=sdr_local_wifi_scan_poll(recs,40))==-1;i++){esp_task_wdt_reset();vTaskDelay(pdMS_TO_TICKS(10));} /* до 8 с */
    if(n<0){reply("ERR timeout\n");return;}
    char ln[176];
    for(int i=0;i<n;i++){
        const wifi_ap_record_t *a=&recs[i];
        char hex[68];int k=0;
        for(int j=0;j<32 && a->ssid[j];j++)k+=snprintf(hex+k,sizeof(hex)-k,"%02x",a->ssid[j]);
        if(!k){hex[0]='-';hex[1]=0;}
        unsigned phy=(a->phy_11b?1u:0)|(a->phy_11g?2u:0)|(a->phy_11n?4u:0)|(a->phy_lr?8u:0)|(a->phy_11ax?16u:0);
        snprintf(ln,sizeof(ln),"NET %02x:%02x:%02x:%02x:%02x:%02x %u %d %d %d %u %u %s\n",a->bssid[0],a->bssid[1],a->bssid[2],a->bssid[3],a->bssid[4],a->bssid[5],
                 (unsigned)a->primary,(int)a->second,(int)a->rssi,(int)a->authmode,phy,a->wps?1u:0u,hex);
        reply(ln);
    }
    snprintf(ln,sizeof(ln),"END %d\n",n);reply(ln);
}
#endif
static void handle_command(char *line) {
    if (burst_version_command(line)) return;
#if CONFIG_ESP_SDR_ES3C28P
    {
        int tx,ty,tms=0;char c;
        ui_test_cmd=!strncmp(line,"SD",2)||!strcmp(line,"SCREEN?")||!strncmp(line,"SCRDIFF?",8)||!strcmp(line,"TOUCH?")||!strcmp(line,"KEYS?")||!strcmp(line,"CFG?")||!strcmp(line,"CFGRESET")||!strcmp(line,"EXT?")||!strcmp(line,"HEAP?")||!strcmp(line,"AUDIO?")||!strcmp(line,"UP?")||!strcmp(line,"CDCLR")||!strcmp(line,"DECDEMO")||!strcmp(line,"CD?")||!strcmp(line,"BAT?")||!strncmp(line,"BATSIM ",7)||!strncmp(line,"SET ",4)||!strncmp(line,"CALSET ",7)||!strncmp(line,"DRAG ",5)||!strncmp(line,"TAP ",4)||!strncmp(line,"KEY ",4)||!strncmp(line,"KEYCODE ",8)||!strncmp(line,"NETS?",5)||!strcmp(line,"DEV?")||!strcmp(line,"OCC?")
                  ||!strcmp(line,"DECL?")||!strncmp(line,"DECD? ",6)||!strcmp(line,"DEVL?")||!strncmp(line,"DEC ",4)||!strncmp(line,"DEVC ",5)||!strncmp(line,"MYNET",5);
        /* Швидке дзеркало для пульта на комп'ютері (01.12): плата пам'ятає CRC кожного рядка, надісланого минулого разу, і шле
         * лише змінені: «SCRDIFF w h\n», далі записи [номер рядка u16 BE][w×2 байти, як у SCREEN?], кінець — FF FF.
         * «SCRDIFF? 1» — спершу забути надіслане (увесь кадр; так починає новий сеанс — у Windows відкриття порту плату
         * не перезапускає). Рядок спершу копіюємо, рахуємо CRC і шлемо копію — пульт має рівно те, що враховано. */
        if(!strncmp(line,"SCRDIFF?",8)) {
            static uint32_t *rowcrc; static uint8_t *rowbuf; /* у PSRAM: BSS впритул до кільця приймача */
            int w,h;const uint16_t *px=board_ui_screen(&w,&h);
            if(!px||w>320||h>240){reply("ERR noscreen\n");return;}
            if(!rowcrc){rowcrc=heap_caps_calloc(240,sizeof(uint32_t),MALLOC_CAP_SPIRAM);rowbuf=heap_caps_malloc(2+320*2,MALLOC_CAP_SPIRAM);}
            if(!rowcrc||!rowbuf){reply("ERR nomem\n");return;}
            if(line[8]==' '&&line[9]=='1')memset(rowcrc,0,240*sizeof(uint32_t));
            char hd[32];snprintf(hd,sizeof(hd),"SCRDIFF %d %d\n",w,h);
            if(!send_bytes(hd,strlen(hd)))return;
            for(int y=0;y<h;y++){
                memcpy(rowbuf+2,px+(size_t)y*w,(size_t)w*2);
                uint32_t c=esp_rom_crc32_le(0,rowbuf+2,(uint32_t)w*2)|1u; /* 0 — «ще не надсилали» */
                if(c==rowcrc[y])continue;
                rowcrc[y]=c;rowbuf[0]=(uint8_t)(y>>8);rowbuf[1]=(uint8_t)y;
                if(!send_bytes(rowbuf,(size_t)w*2+2))return;
            }
            static const uint8_t fin[2]={0xFF,0xFF};(void)send_bytes(fin,2);return;
        }
        if(!strcmp(line,"SCREEN?")) {
            int w,h;const uint16_t *px=board_ui_screen(&w,&h);
            if(!px){reply("ERR noscreen\n");return;}
            char hd[32];snprintf(hd,sizeof(hd),"SCREEN %d %d\n",w,h);
            (void)(send_bytes(hd,strlen(hd)) && send_bytes(px,(size_t)w*h*2));return;
        }
        if(!strcmp(line,"TOUCH?")){char tb[160];board_ui_touch_raw(tb,sizeof(tb));reply(tb);return;}
        if(!strncmp(line,"SD",2)&&board_sd_command(line,send_bytes))return; /* картка: SD? SDLS? SDGET SDRM SDWIPE SDMOUNT SDIQ SDSHOT SDPANO SDNETS SDINTF (sdcard.c) */
        if(!strcmp(line,"CD?")){ /* дамп падіння з розділу coredump — рядками hex по 256 байт */
            size_t ca=0,cs=0;
            if(esp_core_dump_image_get(&ca,&cs)!=ESP_OK){reply("CD none\n");return;}
            char hd[32];snprintf(hd,sizeof(hd),"CD %u\n",(unsigned)cs);reply(hd);
            uint8_t cb[256];char hx[256*2+2]; /* зі стеку: BSS впритул до кільця приймача */
            for(size_t off=0;off<cs;off+=256){
                size_t nn=cs-off<256?cs-off:256;
                if(esp_flash_read(NULL,cb,ca+off,nn)!=ESP_OK)break;
                for(size_t i=0;i<nn;i++){hx[2*i]="0123456789abcdef"[cb[i]>>4];hx[2*i+1]="0123456789abcdef"[cb[i]&15];}
                hx[2*nn]='\n';hx[2*nn+1]=0;reply(hx);
            }
            return;
        }
        if(!strcmp(line,"KEYS?")||!strcmp(line,"CFG?")||!strcmp(line,"CFGRESET")||!strcmp(line,"EXT?")||!strcmp(line,"HEAP?")||!strcmp(line,"AUDIO?")||!strcmp(line,"UP?")||!strcmp(line,"CDCLR")||!strcmp(line,"DECDEMO")||!strcmp(line,"BAT?")||!strncmp(line,"BATSIM ",7)||!strncmp(line,"SET ",4)||!strncmp(line,"CALSET ",7)||!strncmp(line,"NETS?",5)||!strcmp(line,"DEV?")||!strcmp(line,"OCC?")||!strncmp(line,"DEC ",4)||!strncmp(line,"DEVC ",5)||!strncmp(line,"MYNET",5)){char db[400];board_ui_debug(line,db,sizeof(db));reply(db);return;}
        if((!strcmp(line,"DECL?")||!strncmp(line,"DECD? ",6)||!strcmp(line,"DEVL?"))&&board_ui_lines(line,emit_line))return; /* пульт на комп'ютері: перелік «Декодера» / «Розумного дому» */
        {int dx0,dy0,dx1,dy1,dms;if(sscanf(line,"DRAG %d %d %d %d %d",&dx0,&dy0,&dx1,&dy1,&dms)==5){board_ui_drag(dx0,dy0,dx1,dy1,dms);reply("OK\n");return;}}
        if(sscanf(line,"TAP %d %d %d",&tx,&ty,&tms)>=2){board_ui_tap(tx,ty,tms);reply("OK\n");return;}
        if(sscanf(line,"KEYCODE %d",&tx)==1){board_ui_key(tx);reply("OK\n");return;}
        if(!strncmp(line,"KEY ",4)&&sscanf(line,"KEY %c",&c)==1){board_ui_key((unsigned char)c);reply("OK\n");return;}
    }
#endif

    if (burst_gpio_command(line)) return;
    if(!strcmp(line,"TRANSPORT?")) {
        char answer[64];
        snprintf(answer,sizeof(answer),"TRANSPORT %s %u\n",
                 burst_serial_port()==BURST_SERIAL_UART?"UART":"USB",burst_serial_baud());
        reply(answer);return;
    }
#ifdef FILTER_REGISTER_PROBE
        if(filter_probe_command(line))return;
#endif
        if(limits_command(line))return;
        if(gain_command(line))return;
        if(ring_command(line))return;
        unsigned n,rate,crc,repeats;char extra;uint64_t nonce;
        bool iq8=false;
        if(!strncmp(line,"CAP16 ",6)){memcpy(line,"CAP20",5);iq8=true;}
        if(sscanf(line,"SYNC %" SCNu64 " %c",&nonce,&extra)==1) {
            char answer[48];snprintf(answer,sizeof(answer),"SYNC %" PRIu64 "\n",nonce);reply(answer);
        }
        else if(sscanf(line,"RXRUN %u %u %u %u %c",&n,&rate,&repeats,&crc,&extra)==4 &&
                n>=256 && n<=IQ_WORDS && rate<=6 && repeats>0 && repeats<=1000 && (crc==16 || crc==20)) {
            /* Format 16 = IQ8, 20 = IQ10 packed. Each frame
             * is a separate capture, with RF gaps during USB transfer. */
            bool ok=true;
            for(unsigned j=0;j<repeats && ok;j++){ok=capture(n,rate,crc);vTaskDelay(1);}
            if(ok)reply("END\n");
        }
#ifdef SAMPLE_RATE_PROBE
        else if(sscanf(line,"RXPROBE %u %u %c",&n,&rate,&extra)==2 && n<2048 && rate<8) {
            probe_source=n;probe_clock=rate;probe_capture=true;capture(16380,0,20);probe_capture=false;
        }
        else if(sscanf(line,"ADCCLOCK %u %c",&n,&extra)==1 && n<=4) {probe_adc=n;reply("OK\n");}
        else if(!strcmp(line,"ADCCLOCK?")){char h[64];snprintf(h,sizeof(h),"ADC %u\n",rom_chip_i2c_readReg(0x66,0,4));reply(h);}
#endif
        else if(!strcmp(line,"CAPS")) {
            reply("CAPS VERSION GPIO UARTBAUD RXLIMITS SERIALLEASE "
#if CONFIG_ESP_SDR_UART_ENABLED
                  "DUALSERIAL "
#endif
                  "TUNEEXT RX40 RX16 LPFANA GAIN HWAGC IQ8 RING SPEC SPECN SPECCAPS SPECSTAT DCT\n");
        }
        else if(sscanf(line,"BANDWIDTH %u %c",&n,&extra)==1 && (!n || (n>=RX_BANDWIDTH_MIN && n<=RX_BANDWIDTH_MAX))) {
            rx_filter=rx_bandwidth_dcap(n);
#if CONFIG_ESP_SDR_LOCAL_UI
            rx_filter_mhz=n;
#endif
            reply("OK\n");
        }
        else if(!strcmp(line,"LPF AUTO")){rx_filter=-1;reply("OK\n");}
        else if(sscanf(line,"LPF %u %c",&n,&extra)==1 && n<=63){rx_filter=n;reply("OK\n");}
        else if(!strcmp(line,"LPF?")){
            char answer[80];snprintf(answer,sizeof(answer),"LPF %d %u %u\n",rx_filter,
                rom_chip_i2c_readReg(0x67,0,4)&63,rom_chip_i2c_readReg(0x67,0,5)&63);reply(answer);
        }
#ifdef S3_RF_PROBE
        else if(!strcmp(line,"WORDS?")){char h[120];snprintf(h,sizeof(h),"WORDS %08x %08x %08x %08x OWNER %08x\n",(unsigned)IQ_BUFFER[0],(unsigned)IQ_BUFFER[1],(unsigned)IQ_BUFFER[2],(unsigned)IQ_BUFFER[3],(unsigned)REG_READ(SRAM_OWNER_REG));reply(h);}
        else if(!strcmp(line,"MEMTEST")){for(unsigned j=0;j<IQ_WORDS;j++)IQ_BUFFER[j]=0x12345678u+j;reply("OK\n");}
        else if(sscanf(line,"RXWIDE %u %c",&n,&extra)==1 && n<2){rx_wide=n;reply("OK\n");}
        else if(sscanf(line,"RXPREP %u %c",&n,&extra)==1 && n<4){rx_prep=n;rx_ready=false;reply("OK\n");}
        else if(sscanf(line,"RXPACK %u %u %c",&n,&rate,&extra)==2 && n<=60 && rate<=1){rx_pack=n;rx_agc=rate;reply("OK\n");}
        else if(sscanf(line,"RXSRC %u %c",&n,&extra)==1 && n<256){rx_source=n;reply("OK\n");}
        else if(sscanf(line,"RXMODE %u %c",&n,&extra)==1 && n<8){rx_mode=n;reply("OK\n");}
        else if(sscanf(line,"RXFLAG %u %c",&n,&extra)==1 && n<2){rx_flag=n;reply("OK\n");}
        else if(sscanf(line,"RXCLOCK %u %c",&n,&extra)==1 && n<2){rx_clock=n;reply("OK\n");}
        else if(!strcmp(line,"RXREGS?")){
            for(unsigned a=0x60033d50;a<=0x60033d98;a+=4){char h[60];snprintf(h,sizeof(h),"REG %08x %08x\n",a,(unsigned)REG_READ(a));reply(h);}reply("END\n");
        }
        else if(!strcmp(line,"RFREG?")){char h[120];snprintf(h,sizeof(h),"RFREG %08x %08x %08x\n",(unsigned)REG_READ(0x60033d5c),(unsigned)REG_READ(0x60033d60),(unsigned)REG_READ(0x60033d64));reply(h);}
#endif
#ifdef S3_RF_PROBE
        else if(sscanf(line,"FREQEX %u %c",&n,&extra)==1 && n>=100 && n<=6000) {
            frequency_mhz=n;rx_ready=false;prepare_rx();reply("OK\n");
        }
#endif
        else if(!strcmp(line,"RANGE?")) {
            char answer[64];snprintf(answer,sizeof(answer),"RANGE %u %u 1\n",S3_FREQ_MIN,S3_FREQ_MAX);reply(answer);
        }
        else if(!strcmp(line,"INFO")) reply("S3SDR 6 burst 16380\n");
#if CONFIG_ESP_SDR_LOCAL_UI
        else if(!strncmp(line,"WSCAN",5)) wscan_command(line+5);
#endif
        else if(sscanf(line,"FREQ %u %c",&n,&extra)==1 && ((n>=S3_FREQ_MIN && n<=S3_FREQ_MAX))) {
            frequency_mhz=n;host_tuned=true;rx_ready=false;prepare_rx();reply("OK\n");
        } else if(((!strncmp(line,"CAP ",4) && sscanf(line,"CAP %u %u %c",&n,&rate,&extra)==2) ||
                   (!strncmp(line,"CAP20 ",6) && sscanf(line,"CAP20 %u %u %c",&n,&rate,&extra)==2)) &&
                   n>=256 && n<=IQ_WORDS && rate<=6) capture(n,rate,!strncmp(line,"CAP20 ",6)? (iq8?16:20):0);
        else reply("ERR command\n");
}

void app_main(void) {
    esp_log_level_set("*",ESP_LOG_NONE);
    esp_err_t e=nvs_flash_init();
    if(e==ESP_ERR_NVS_NO_FREE_PAGES||e==ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());e=nvs_flash_init();
    }
    ESP_ERROR_CHECK(e);
    usb_serial_jtag_driver_config_t usb={.tx_buffer_size=8192,.rx_buffer_size=8192};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t cfg=WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_NULL));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous(true));
    ESP_ERROR_CHECK(esp_wifi_set_channel(1,WIFI_SECOND_CHAN_NONE));
    prepare_rx();
    esp_log_level_set("*",ESP_LOG_NONE);
    /* USB may be unplugged when the host uses the UART bridge. */
    (void)usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(100));
    ESP_ERROR_CHECK(usb_serial_jtag_driver_uninstall());
#if CONFIG_ESP_SDR_LOCAL_UI
    /* Claims the board's display/input pins before GPIO discovery parks the rest. */
    board_ui_init();
#endif
    burst_serial_init();
    ring_capture_init();
    char line[128];
    int owner=-1;
    int64_t lease_deadline=0;
    int64_t last_poll=0;
    esp_task_wdt_add(NULL); /* сторож стежить за ГОЛОВНОЮ задачею (не за IDLE): безперервний стрім IQS тримає CPU0, IDLE не йде */
    for(;;) {
        int64_t tnow=esp_timer_get_time();
        if(last_poll && tnow-last_poll>(int64_t)cmdgap_max_us)cmdgap_max_us=(uint32_t)(tnow-last_poll);
        last_poll=tnow;
        esp_task_wdt_reset();
        if(esp_timer_get_time()>=lease_deadline)owner=-1;
        int status=burst_serial_poll_line(line,sizeof(line));
        if(!status) {
#if CONFIG_ESP_SDR_LOCAL_UI
            /* The display runs between commands and pauses while a host holds the lease. */
            if(board_ui_step(owner>=0))continue;
#endif
            vTaskDelay(1);continue;
        }
        int port=burst_serial_port();
        if(owner>=0 && owner!=port){reply("ERR busy\n");continue;}
        if(status<0){reply("ERR command_length\n");continue;}
        owner=port;
        if(!strcmp(line,"RELEASE")) {
            reply("OK\n");owner=-1;
        } else {
            handle_command(line);
        }
        /* Ownership covers the entire binary transaction. Silence releases it
         * after five seconds. */
        lease_deadline=esp_timer_get_time()+5000000;
#if CONFIG_ESP_SDR_ES3C28P
        if(ui_test_cmd){ui_test_cmd=false;owner=-1;lease_deadline=0;}
#endif
    }
}
