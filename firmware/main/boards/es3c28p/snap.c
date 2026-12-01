/* Знімок 2,3 мс для декодерів: див. snap.h. */
#include "snap.h"
#include <string.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "sdr_local.h"
#include "ring_capture.h"

static int16_t *bi, *bq;
static void *scratch;
/* Без stop_poll ring_capture_run наприкінці «з'їдає» рядок команди хоста, що прийшов під час знімка (так задумано для
 * хост-прогонів); з будь-яким stop_poll вхід лишається парсеру. Дотик знімок 2,3 мс не перериває — він короткий. */
IRAM_ATTR static bool never(void) { return false; }
static unsigned scratch_bytes;

static bool buffers(unsigned need) {
    if (!bi) { bi = heap_caps_malloc(SNAP_PAIRS * sizeof(int16_t), MALLOC_CAP_SPIRAM); bq = heap_caps_malloc(SNAP_PAIRS * sizeof(int16_t), MALLOC_CAP_SPIRAM); }
    if (need > scratch_bytes) { heap_caps_free(scratch); scratch = heap_caps_malloc(need, MALLOC_CAP_SPIRAM); scratch_bytes = scratch ? need : 0; }
    return bi && bq && scratch;
}

int snap_capture(int16_t *oi, int16_t *oq, unsigned max, snap_info_t *info) {
    const ring_config_t c = {.mode = RING_MODE_CAPTURE, .rate = 6, .capture_units = 3, .stop_poll = never};
    ring_result_t r;
    sdr_local_iq_run(&c, &r);
    if (info) { info->status = r.status; info->units = r.units; info->pairs = (uint32_t)r.pairs; }
    if (r.status) return 0;
    unsigned n = 0;
    for (unsigned u = 0; u < r.units && n < max; u++) {
        const uint32_t *p = ring_capture_bank(r.cap[u].bank);
        unsigned first = r.cap[u].first, cnt = r.cap[u].count;
        for (unsigned k = 0; k < cnt && n < max; k++) { /* 10-бітні I (біти 0..9) і Q (10..19) зі слів кільця */
            uint32_t w = p[(first + k) & (RING_PAIRS - 1u)];
            oi[n] = (int16_t)((int32_t)(w << 22) >> 22); oq[n] = (int16_t)((int32_t)((w >> 10) << 22) >> 22); n++;
        }
    }
    return (int)n;
}

int zig_run_once(unsigned chan, zig_frame_t *out, int max, snap_info_t *info) {
    if (!buffers(zig_scratch_bytes(SNAP_PAIRS))) return -1;
    sdr_local_set_bandwidth(0);                       /* калібрований фільтр PHY: канал на +3 МГц усередині */
    sdr_local_tune(zig_chan_mhz(chan) - 3);
    int n = snap_capture(bi, bq, SNAP_PAIRS, info);
    if (n < 4096) return -2;
    return zig_decode(bi, bq, (unsigned)n, 3000, out, max, scratch);
}

int lora24_run_once(unsigned centre_mhz, lora24_det_t *out, int max, snap_info_t *info) {
    if (!buffers(lora24_scratch_bytes(SNAP_PAIRS))) return -1;
    if (centre_mhz % 20 == 0) centre_mhz += 1;          /* не ставити гетеродин на гармоніку кварцу (горб у центрі) */
    sdr_local_set_bandwidth(255);                      /* широкий фільтр: чірпи SX1280 до ±0,8 МГц і сусідні канали */
    sdr_local_tune(centre_mhz);
    int n = snap_capture(bi, bq, SNAP_PAIRS, info);
    if (n < 2048) return -2;
    return lora24_detect(bi, bq, (unsigned)n, out, max, scratch);
}
