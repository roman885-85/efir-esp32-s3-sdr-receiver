/* Services the S3 receiver offers to an on-device UI (targets/esp32s3/receiver.c),
 * and the entry points every board UI provides. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "ring_capture.h"

const uint32_t *sdr_local_capture(unsigned n, unsigned divider);
unsigned sdr_local_freq(void);
bool sdr_local_host_tuned_take(void); /* комп'ютер задавав FREQ у цьому сеансі (і скинути ознаку) */
void sdr_local_tune(unsigned mhz); /* also clears any kHz offset */
void sdr_local_tune_khz(unsigned khz);
void sdr_local_iq_run(const ring_config_t *c, ring_result_t *r);
int sdr_local_gain(void); /* -1: hardware AGC */
unsigned sdr_local_gain_max(void);
void sdr_local_set_gain(int code);
unsigned sdr_local_bandwidth(void); /* MHz, 0: automatic */
void sdr_local_set_bandwidth(unsigned mhz);

/* Board UI. board_ui_init() runs before GPIO discovery so the board pins stay
 * reserved; board_ui_step() runs one frame in the command loop's idle slot
 * and returns false when it did nothing (the caller then yields). */
void board_ui_init(void);
bool board_ui_step(bool host_active);

/* Host-side test hooks of the ES3C28P UI (SCREEN? / TAP / KEY commands). */
uint32_t sdr_local_recal_stats(uint32_t *count);
uint32_t sdr_local_cmdgap(void); /* найдовша перерва між опитуваннями команд, мкс (скидається) */
 /* найдовше перекалібрування приймача, мкс (скидається) */
void board_ui_drag(int x0, int y0, int x1, int y1, int ms);
void board_ui_tap(int x, int y, int hold_ms);
void board_ui_key(int k);
const uint16_t *board_ui_screen(int *w, int *h);
void board_ui_touch_raw(char *out, int n);
void board_ui_debug(const char *what, char *out, int n); /* KEYS? CFG? CFGRESET HEAP? */
bool board_ui_lines(const char *what, bool (*emit)(const char *)); /* DECL? DECD? DEVL? — багаторядкові відповіді; false — не наша */
#include "esp_wifi.h"
int sdr_local_wifi_scan(wifi_ap_record_t *recs, uint16_t max); /* мережі Wi-Fi штатним драйвером; повертає кількість або -код */
/* Фонове сканування мереж Wi-Fi: старт; опитування (−1 — ще йде, ≥0 — мереж, режим IQ повернуто); чи йде зараз. */
bool sdr_local_wifi_scan_start(void);
/* Те саме з параметрами: channel — лише цей канал (0 — усі), bssid — лише ця мережа (NULL — усі), show_hidden — і мережі
 * з прихованою назвою, passive — лише слухати маяки (пристрій не надсилає запитів і не видає себе), dwell_ms — час на
 * канал (0 — типовий: активно 60–120 мс, пасивно 150 мс). */
typedef struct { uint8_t channel; const uint8_t *bssid; bool show_hidden, passive; uint16_t dwell_ms; } sdr_scan_opts_t;
bool sdr_local_wifi_scan_start_ex(const sdr_scan_opts_t *o);
int sdr_local_wifi_scan_poll(wifi_ap_record_t *recs, uint16_t max);
bool sdr_local_wifi_scanning(void);
/* Прослуховування каналу Wi-Fi штатним приймачем (розділ «Розумний дім»): нічого не передає; кадри керування й даних —
 * у cb, який викликається із задачі драйвера Wi-Fi (коротко, без очікувань); закріплене ручне підсилення знімків на цей
 * час знято. Будь-який знімок IQ сам зупиняє прослуховування. */
typedef void (*sdr_sniff_cb_t)(const uint8_t *frame, unsigned len, int rssi, unsigned chan);
bool sdr_local_sniff_start(unsigned chan, sdr_sniff_cb_t cb);
bool sdr_local_sniff_chan(unsigned chan);
void sdr_local_sniff_stop(void);
bool sdr_local_sniffing(void);
bool board_sd_command(const char *line, bool (*send)(const void *, size_t)); /* SD-картка ES3C28P: SD? SDLS? SDGET… (sdcard.c) */
