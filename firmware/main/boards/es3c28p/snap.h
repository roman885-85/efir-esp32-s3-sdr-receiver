/* Знімок 2,3 мс без розривів (3 банки кільця при 16 MS/s ≈ 36 864 пари) у масиви int16 (PSRAM) і готові обгортки для
 * декодерів, яким потрібен довший за 1 мс знімок: 802.15.4 (zig.c) і детектор чірпів LoRa 2,4 ГГц (lora24.c).
 * Гетеродин ставлять самі обгортки (802.15.4 — на 3 МГц нижче каналу; LoRa — на задану частоту); хто викликає, повертає
 * потім свою частоту (sdr_local_tune). Пам'ять виділяється один раз у PSRAM при першому виклику. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "zig.h"
#include "lora24.h"

#define SNAP_PAIRS 36864u

typedef struct { uint32_t status, units, pairs; } snap_info_t;

/* Захопити знімок у bi/bq (не менше SNAP_PAIRS елементів); повертає кількість пар або 0 (status — код кільця). */
int snap_capture(int16_t *bi, int16_t *bq, unsigned max, snap_info_t *info);

/* 802.15.4: один знімок на каналі chan (11..26) → кадри; повертає кількість (≥ 0) або −1, якщо нема пам'яті, −2 — знімок не вдався. */
int zig_run_once(unsigned chan, zig_frame_t *out, int max, snap_info_t *info);
/* LoRa 2,4: один знімок із гетеродином на centre_mhz (у розпізнаннях — зсув від нього, МГц, ефірний знак). */
int lora24_run_once(unsigned centre_mhz, lora24_det_t *out, int max, snap_info_t *info);
