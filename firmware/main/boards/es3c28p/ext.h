/* Зовнішні радіомодулі на вільних виводах ES3C28P (GPIO 2, 3, 14, 21, 43, 44; I2C 15/16; АЦП на 2/3).
 * Один модуль за раз. SPI-модулі: SCK 14, MOSI 43, MISO 44, CS 21, IRQ/DIO 2, RST/CE 3 (SPI3).
 * RX5808 (5,8 ГГц відео): CLK 14, DATA 43, LE 21, RSSI → GPIO2 (АЦП). Тюнер 1,2 ГГц (TA8804): I2C 15/16 (0x60), RSSI → GPIO3.
 * Реалізація — ext.cpp поверх RadioLib (MIT) та власних драйверів; інтерфейс — ext_page.c. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { EXT_NONE, EXT_SX127X, EXT_SX126X, EXT_SX128X, EXT_CC1101, EXT_NRF24, EXT_RX5808, EXT_TA8804, EXT_COUNT };

typedef struct { float lo, hi, step; const char *name; } ext_band_t;
typedef struct { float mhz, bw_khz; int sf, cr; uint8_t sync; } ext_lora_t;

const char *ext_name(int type);   /* коротка назва модуля */
const char *ext_pins(int type);   /* рядок підключення */
int ext_begin(int type, char *msg, int n); /* 0 — модуль відповів; інакше код RadioLib/помилки, msg — пояснення */
void ext_end(void);
int ext_type(void);               /* активний модуль або EXT_NONE */
int ext_bands(int type, const ext_band_t **bands); /* діапазони сканування RSSI */
/* Одна точка сканування: налаштувати частоту, почекати, зняти рівень. Повертає дБм для чипів RadioLib,
 * 0/1 для nRF24 (детектор носія), мВ для RX5808/TA8804. */
float ext_scan_point(float mhz, int *unit); /* unit: 0 дБм, 1 — так/ні, 2 — мВ */
/* Приймання пакетів (LoRa: SX127x/SX126x/SX128x; nRF24 — «нерозбірливий» режим). */
int ext_rx_start(float mhz);
int ext_rx_poll(char *line, int n);   /* 1 — рядок із пакетом (hex, RSSI/SNR) */
void ext_lora_get(ext_lora_t *p);
void ext_lora_set(const ext_lora_t *p);
const char *ext_lora_preset_next(ext_lora_t *p); /* перемикає відомі набори (433/868 приватний, LoRaWAN, Meshtastic); повертає назву */
int ext_lora_preset_count(void);                  /* наборів усього */
int ext_lora_preset_cur(void);                    /* вибраний (−1 — свій) */
const char *ext_lora_preset_label(int i, bool g24); /* назва; NULL — не для цієї сім'ї чипів (g24 — SX1280, 2,4 ГГц) */
const char *ext_lora_preset_pick(int i, ext_lora_t *p); /* вибрати набір i → назва (NULL — немає такого) */
/* Прямий режим OOK для пультів 433/315 МГц (ook.c): вихід даних приймача → GPIO2 (P3-1). CC1101 — GDO0 (уже там);
 * SX127x — дані на DIO2, його треба під'єднати до GPIO2 замість DIO0. on=false — назад у LoRa/standby. 0 — гаразд. */
int ext_ook_direct(float mhz, bool on);
/* Діагностика підключення для команди хоста EXT?: рівень MISO під підтяжками й сирі відповіді на команди читання SX127x/nRF24/CC1101. */
void ext_diag(char *out, int n);
#ifdef __cplusplus
}
#endif
