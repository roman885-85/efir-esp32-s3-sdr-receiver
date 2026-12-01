/* Декодер кадрів IEEE 802.15.4 (2,4 ГГц: O-QPSK з півсинусним імпульсом, 2 Мчіп/с, 250 кбіт/с, канали 11–26) зі знімка IQ
 * 16 MS/s. Гетеродин ставиться на offset_khz нижче каналу (типово 3000: сигнал на +3 МГц, подалі від витоку гетеродина).
 * Ланцюжок: спряження (S3: сигнал вище гетеродина — на від'ємній частоті) → зсув на −offset → ФНЧ ±1,5 МГц → ×4 (4 MS/s,
 * 2 відліки на чіп) → частотний дискримінатор (O-QPSK з півсинусом = MSK: частота ±500 кГц на чіп) → ковзне середнє
 * (розстроювання) → чіпи для двох фаз відліку → біти MSK-домену m[k] = c[k] ⊕ c[k−1] ⊕ (k mod 2) → пошук преамбули
 * (символ 0 ×8) і SFD 0xA7 за обох полярностей → PHR, PSDU, FCS (CRC-16 x¹⁶+x¹²+x⁵+1, від молодшого біта, init 0) →
 * розбір MHR (тип кадру, PAN, адреси). Знімок 2,3 мс (3 банки кільця) вміщує кадр до ~66 байт від початку знімка.
 * Чистий C99: збирається на комп'ютері (tools/zig_host_test.c — з модулятором O-QPSK, перевіряє відображення MSK і FCS). */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define ZIG_MAX_PSDU 127

typedef struct {
    uint8_t len;               /* довжина PSDU з PHR (разом із FCS) */
    uint8_t got;               /* скільки байт PSDU справді вміщує знімок */
    uint8_t psdu[ZIG_MAX_PSDU];
    bool fcs_ok, truncated;
    uint16_t fcf;
    uint8_t seq, frame_type;   /* 0 маяк, 1 дані, 2 підтвердження, 3 команда */
    uint8_t dst_mode, src_mode;/* 0 немає, 2 короткий (16 біт), 3 довгий (64 біт) */
    uint16_t dst_pan, src_pan;
    uint64_t dst, src;
    uint8_t payload_off;       /* зсув корисного навантаження в psdu (після MHR), 0 — не розібрано */
    unsigned chip_errors;      /* сума помилок чіпів по символах кадру */
    unsigned symbols;          /* символів у кадрі (з PHR) */
    float level_db;            /* середня потужність кадру, дБFS (10-бітна шкала, 512 = 0 дБ) */
    unsigned start_sample;     /* позиція початку PHR у знімку (відліки 16 MS/s) */
    uint8_t phase, polarity;   /* фаза відліку 0/1 і полярність дискримінатора */
} zig_frame_t;

unsigned zig_scratch_bytes(unsigned n);
/* in_i/in_q — відліки 16 MS/s (10-бітна шкала), n ≥ 4096; offset_khz — на скільки сигнал вище гетеродина.
 * Повертає кількість знайдених кадрів (з вірною і невірною FCS; truncated — обрізані знімком). */
int zig_decode(const int16_t *in_i, const int16_t *in_q, unsigned n, int offset_khz, zig_frame_t *out, int max, void *scratch);
unsigned zig_chan_mhz(unsigned chan);            /* 11..26 → 2405..2480 */
const char *zig_frame_type_name(unsigned t);
/* Таблиці для хост-тесту: чіп-послідовності (чіп k — біт k) і їх MSK-відображення. */
uint32_t zig_chip_seq(unsigned symbol);
uint32_t zig_msk_seq(unsigned symbol);           /* біти 1..31; біт 0 залежить від попереднього чіпа */
uint16_t zig_fcs(const uint8_t *p, unsigned n);  /* CRC-16/KERMIT: zig_fcs("123456789", 9) = 0x2189 */
