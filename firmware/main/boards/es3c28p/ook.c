/* Декодер пультів PT2262/EV1527: див. ook.h. */
#include "ook.h"
#include <string.h>

#define GLITCH_US 60      /* коротше — збій, зливається з сусідами */
#define LAMBDA_MIN 150
#define LAMBDA_MAX 1200

void ook_init(ook_state_t *s) { memset(s, 0, sizeof(*s)); s->prev_level = -1; }

static int within(uint32_t v, uint32_t lo, uint32_t hi) { return v >= lo && v <= hi; }

/* 24 пари перед синхропаузою зібрано (останні 24 у кільці, без самої синхропари): перевірити співвідношення за λ, зібрати біти. */
static int finish_word(ook_state_t *s) {
    uint32_t hi[24], lo[24], shorts[24];
    for (int i = 0; i < 24; i++) { unsigned k = (unsigned)(s->wr + 32 - 25 + i) & 31; hi[i] = s->hi[k]; lo[i] = s->lo[k]; }
    /* λ — медіана коротких імпульсів: короткий із пари (високий або низький, що менший) */
    for (int i = 0; i < 24; i++) shorts[i] = hi[i] < lo[i] ? hi[i] : lo[i];
    for (int i = 1; i < 24; i++) for (int j = i; j > 0 && shorts[j - 1] > shorts[j]; j--) { uint32_t t = shorts[j]; shorts[j] = shorts[j - 1]; shorts[j - 1] = t; }
    uint32_t lam = shorts[12];
    if (!within(lam, LAMBDA_MIN, LAMBDA_MAX)) { s->bad++; return 0; }
    uint32_t code = 0;
    for (int i = 0; i < 24; i++) {
        uint32_t h = hi[i], l = lo[i];
        int bit;
        if (within(h, lam / 2, lam * 18 / 10) && within(l, lam * 22 / 10, lam * 42 / 10)) bit = 0;
        else if (within(h, lam * 22 / 10, lam * 42 / 10) && within(l, lam / 2, lam * 18 / 10)) bit = 1;
        else { s->bad++; return 0; }
        code = (code << 1) | (uint32_t)bit;
    }
    ook_code_t c; memset(&c, 0, sizeof(c));
    c.code = code; c.lambda_us = (uint16_t)lam; c.valid_pt2262 = 1;
    for (int i = 0; i < 12; i++) {
        unsigned pair = (code >> (22 - 2 * i)) & 3;
        c.tri[i] = pair == 0 ? '0' : pair == 3 ? '1' : pair == 1 ? 'F' : '?';
        if (pair == 2) c.valid_pt2262 = 0;
    }
    c.tri[12] = 0;
    c.repeats = (s->last.code == code && s->words) ? (uint16_t)(s->last.repeats + 1) : 1;
    c.t_ms = s->now_ms;
    s->last = c; s->words++;
    return 1;
}

int ook_feed(ook_state_t *s, int level, uint32_t dur_us) {
    s->now_ms += dur_us / 1000;
    /* збої: дуже короткий імпульс — зливаємо: він і наступний імпульс (того самого рівня, що попередній) додаються до попереднього */
    if (dur_us < GLITCH_US) { s->glitch += dur_us; return 0; }
    if (s->glitch) {
        if (level == s->prev_level) { /* попередній + збій + цей = один імпульс попереднього рівня */
            s->prev_dur += s->glitch + dur_us; s->glitch = 0;
            if (level) s->cur_hi = s->prev_dur; else s->lo[(s->wr + 31) & 31] = s->prev_dur; /* подовжити записаний імпульс */
            return 0;
        }
        s->glitch = 0;
    }
    int got = 0;
    if (level) {
        /* попередній низький — синхропауза (≈31λ після короткого високого)? тоді 24 пари перед нею — слово */
        if (s->prev_level == 0 && within(s->sync_high, LAMBDA_MIN / 2, LAMBDA_MAX * 2) && s->prev_dur >= s->sync_high * 20 && s->prev_dur <= s->sync_high * 45) {
            if (s->since_sync >= 25) got = finish_word(s); /* 24 пари слова + синхропара */
            s->since_sync = 0;
        }
        s->cur_hi = dur_us; s->have_high = 1; s->sync_high = dur_us;
    } else if (s->have_high) {
        s->hi[s->wr] = s->cur_hi; s->lo[s->wr] = dur_us; s->wr = (uint8_t)((s->wr + 1) & 31); s->have_high = 0;
        if (s->since_sync < 255) s->since_sync++;
    }
    s->prev_level = level; s->prev_dur = dur_us;
    return got;
}

#ifdef ESP_PLATFORM
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

#define RING 512
typedef struct { uint32_t dt; uint8_t level; } edge_t;
static edge_t *ring;                  /* внутрішня пам'ять (переривання в IRAM не має торкатись PSRAM) */
static volatile unsigned head, tail, edges;
static int64_t last_edge;
static int pin = -1;
static ook_state_t *state;

IRAM_ATTR static void ook_isr(void *arg) {
    (void)arg;
    int64_t now = esp_timer_get_time();
    int lvl = gpio_get_level((gpio_num_t)pin);
    unsigned h = head;
    if (h - tail < RING) { ring[h % RING].dt = (uint32_t)(now - last_edge); ring[h % RING].level = (uint8_t)!lvl; head = h + 1; } /* імпульс, що щойно скінчився, мав протилежний рівень */
    last_edge = now; edges++;
}

bool ook_gpio_start(int gpio, ook_state_t *s) {
    if (!ring) ring = heap_caps_malloc(RING * sizeof(edge_t), MALLOC_CAP_INTERNAL);
    if (!ring) return false;
    state = s; ook_init(s); pin = gpio; head = tail = 0; last_edge = esp_timer_get_time();
    gpio_config_t c = {.pin_bit_mask = 1ULL << gpio, .mode = GPIO_MODE_INPUT, .pull_up_en = 0, .pull_down_en = 0, .intr_type = GPIO_INTR_ANYEDGE};
    if (gpio_config(&c) != ESP_OK) return false;
    esp_err_t e = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return false;
    return gpio_isr_handler_add((gpio_num_t)gpio, ook_isr, NULL) == ESP_OK;
}
void ook_gpio_stop(void) {
    if (pin >= 0) { gpio_isr_handler_remove((gpio_num_t)pin); gpio_set_intr_type((gpio_num_t)pin, GPIO_INTR_DISABLE); }
    pin = -1;
}
int ook_poll(void) {
    int n = 0;
    while (tail != head) { edge_t e = ring[tail % RING]; tail++; if (state) n += ook_feed(state, e.level, e.dt); }
    if (state) state->now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    return n;
}
unsigned ook_edges(void) { return edges; }
#endif
