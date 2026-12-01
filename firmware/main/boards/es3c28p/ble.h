/* Декодер реклами BLE (1M PHY, GFSK) зі знімка IQ 16 MS/s. Гетеродин ставимо на 1 МГц нижче каналу
 * (щоб сигнал не сидів на DC, де тече гетеродин), декодер сам зсуває спектр на −1 МГц.
 * Чистий C99 без залежностей від ESP-IDF: той самий файл збирається на комп'ютері для перевірки на записах. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define BLE_MAX_PAYLOAD 37
typedef struct {
    uint8_t pdu_type, txadd, len;
    uint8_t addr[6];           /* адреса пристрою, як у пакеті (LSB перший) */
    uint8_t payload[BLE_MAX_PAYLOAD];
    char name[24];             /* з AD 0x08/0x09, якщо є */
    uint16_t company;          /* з AD 0xFF, 0 — немає */
    int8_t flags;              /* AD 0x01, −1 — немає */
    float level_db;            /* середня потужність пачки, дБFS (10-бітна шкала) */
    unsigned bit_pos;          /* позиція в бітовому потоці (для відсіву дублів) */
} ble_adv_t;

/* in_i/in_q — відліки 16 MS/s (будь-який масштаб, 10 або 8 біт), n — їх кількість (≥ 2048), chan — індекс каналу 37/38/39
 * (або 0..36 для даних). Повертає кількість знайдених пакетів з вірною CRC (до max_out). scratch — робочий буфер
 * щонайменше ble_scratch_bytes(n) байтів (можна у PSRAM). */
int ble_decode(const int16_t *in_i, const int16_t *in_q, unsigned n, unsigned chan, ble_adv_t *out, int max_out, void *scratch);
unsigned ble_scratch_bytes(unsigned n);
const char *ble_pdu_name(unsigned pdu_type);
/* Розбір уже нарізаних біт (по одному байту на біт, як вони йшли в ефірі одразу після адреси доступу): розгортання за
 * каналом, заголовок, CRC24. Для безперервного приймача blec.c, який збирає сирі біти на ядрі 1. */
bool ble_parse_bits(const uint8_t *raw, unsigned avail, unsigned chan, ble_adv_t *out);
