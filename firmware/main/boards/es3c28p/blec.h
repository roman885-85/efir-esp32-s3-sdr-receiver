/* Безперервний приймач реклами BLE (1M PHY, GFSK) на власному Wi-Fi-тракті ESP32-S3.
 * Кільце 16 MS/s → перший каскад FIR ring_capture.c (×8 → 2 MS/s, ядро 1) → blec_sink_feed (ядро 1, IRAM, лише внутрішня
 * DRAM): дискримінатор знаком Im(z·z̄prev), чотири фази біта (2 відліки на біт + 2 півфази з середнього сусідніх), збіг
 * адреси доступу 0x8E89BED6 із ≤ 1 помилкою, збір 336 сирих біт у слот. Після прогону ядро 0 (blec_collect) розгортає,
 * перевіряє CRC24 (ble.c) і зводить дублі з різних фаз. Гетеродин — на 4 МГц нижче каналу (fs/4), як у слуханні.
 * Ядро 1 в одноядерній збірці не має кешу: стан і слоти — у буфері SPEC (ring_capture_scratch), не в PSRAM і не в BSS.
 * Чистий C99: той самий файл збирається на комп'ютері (tools/blec_host_test.c) і перевіряється на записах з плати. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "ble.h"

#define BLEC_SLOT_WORDS 11            /* 336 біт: 16 заголовок + 37·8 корисних + 24 CRC */
#define BLEC_BITS 336u

typedef struct {
    uint32_t bits[BLEC_SLOT_WORDS];   /* сирі (загорнуті) біти після AA: біт n → слово n/32, розряд n%32 */
    uint32_t pw;                      /* сума Re(z·z̄prev)>>8 за зібрані відліки — середня потужність (≈ −1,5 дБ, бо cos 45°) */
    int32_t sim;                      /* сума Im(z·z̄prev)>>8: atan2(sim, pw) = середній крок фази = розстроювання пакета */
    uint32_t t;                       /* індекс відліку 2 MS/s, на якому збігся AA (відсів дублів між фазами) */
    uint16_t nbits;                   /* 336 — повний; менше — прогін закінчився раніше */
    uint8_t phase, aa_err;            /* фаза 0..3; 0/1 — помилок у AA */
} blec_slot_t;

typedef struct {
    int32_t pi, pq, im_prev;          /* попередній відлік і попереднє Im для півфаз */
    uint32_t sh[4], pat;              /* регістри зсуву фаз і шаблон AA (перший прийнятий біт — старший) */
    uint32_t sample;                  /* лічильник відліків 2 MS/s */
    int8_t col[4];                    /* слот, у який збирає фаза, або −1 */
    uint16_t col_n[4];
    uint32_t col_pw[4];
    int32_t col_im[4];
    unsigned nslots, used, matches, overflow;
    blec_slot_t *slots;
} blec_state_t;

typedef struct {
    uint32_t status, abandoned, matches, overflow, slots;
    uint64_t pairs, elapsed_us, lost_pairs; /* lost_pairs — пари, яких ядро 1 не встигло обробити */
    bool stopped_by_host;
} blec_run_info_t;

unsigned blec_state_bytes(unsigned nslots);
blec_state_t *blec_init(void *mem, unsigned bytes);  /* стан і слоти в mem (внутрішня DRAM); NULL — замало місця */
void blec_reset(blec_state_t *s);                      /* перед прогоном: слоти вільні, збирачі закриті */
void blec_sink_feed(blec_state_t *s, const int16_t *i, const int16_t *q, unsigned n); /* ядро 1 (IRAM) або хост-тест */
void blec_finish(blec_state_t *s);                     /* після прогону: закрити незавершені збирачі */
/* ядро 0: слоти → пакети з вірною CRC без дублів; повертає кількість. offs_hz (може бути NULL) — розстроювання кожного
 * пакета в Гц відносно центру каналу (додатне — передавач вище; зріз за знаком тримає ±100 кГц, тож медіану варто
 * підставити в гетеродин: blec_set_offset). */
int blec_collect(const blec_state_t *s, unsigned chan, ble_adv_t *out, int max, int *offs_hz);

#ifdef ESP_PLATFORM
bool blec_begin(void);                      /* стан у буфері SPEC; викликати при вході на сторінку */
void blec_tune(unsigned chan_idx);          /* 0..2 → канали 37/38/39: гетеродин на 4 МГц нижче (+ поправка), фільтр «авто» */
void blec_set_offset(int khz);              /* поправка гетеродина, кГц (авто-АПЧ за медіаною пакетів; 0 — скинути) */
int blec_offset_khz(void);
void blec_afc(bool on);                     /* авто-підстроювання після кожного прогону (типово увімкнено) */
bool blec_afc_on(void);
int blec_run(uint32_t ms, bool (*stop_poll)(void), blec_run_info_t *info); /* один прогін; ≥ 0 — слотів зібрано, < 0 — −status */
int blec_packets(ble_adv_t *out, int max);  /* пакети останнього прогону; за увімкненої АПЧ підстроює гетеродин */
unsigned blec_chan_mhz(void);
unsigned blec_chan_num(void);
void blec_end(void);
#endif
