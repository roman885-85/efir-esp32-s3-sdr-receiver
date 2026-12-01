/* Розділ «Розумний дім»: куди дістає сигнал пристрою Wi-Fi (автоматичні вимикачі, розумні розетки, перемикачі
 * навантаження, датчики й реле — Sonoff, Tuya, Shelly, eWeLink, ESPHome…). Приймач лише слухає канали Wi-Fi штатно
 * (sdr_local_sniff_*): кадри від пристроїв (не від роутерів) → перелік «хто поруч» із силою сигналу, мережею й
 * виробником; найсильніший пристрій пропонується «Стежити» сам. Стеження — один пристрій на його каналі: сила в дБм
 * (середнє за 3 с, раз на секунду), графік хвилини, межі «надійно / може губитись / на межі», тон і світлодіод,
 * позначки місць (на картку — DEVSIG.CSV). Малює поле 320×166 під шапкою; стан — у PSRAM. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

void devsig_enter(void);          /* почати слухати */
void devsig_leave(void);          /* зупинити, приймач — знову знімкам; тон і світлодіод вимкнути */
bool devsig_step(void);           /* канали, підсумки, малювання; true — малювала */
void devsig_redraw(void);
void devsig_paint(void);          /* лише перемалювати (такт прокрутки) */
bool devsig_tracking(void);
bool devsig_has_suggestion(void); /* є найближчий пристрій, якого варто запропонувати */
bool devsig_follow(int dev);      /* стежити: dev ≥ 0 — пристрій (з devsig_tap), −1 — запропонований */
void devsig_unfollow(void);       /* назад до переліку */
int devsig_tap(int y);            /* дотик (y на екрані): −2 — картка «Поруч», ≥ 0 — пристрій під пальцем, −1 — нічого */
void devsig_touch(void);          /* будь-який дотик: перелік не пересортовується ще 5 с (рядок не втече з-під пальця) */
void devsig_scroll(int px);
int devsig_list_h(void);
int devsig_list_area(void);
const char *devsig_title(char *buf, int n); /* шапка */
const char *devsig_hint(void);    /* рядок підказки */
int devsig_mark(char *note, int n); /* позначка місця → її номер (−1 — ще нічого не чути); note — що сказати в шапці */
void devsig_clear(void);          /* почати перелік заново */
bool devsig_tone(bool on);        /* клацання на кожен кадр, вище — сильніше; false — динамік не відкрився */
bool devsig_tone_on(void);
int devsig_debug(char *out, int n); /* DEV? — пристрої поруч для перевірки з комп'ютера */
int devsig_find(const uint8_t *mac);  /* номер пристрою за адресою або −1 */
int devsig_dump(bool (*emit)(const char *)); /* DEVL?: перелік і стеження для пульта на комп'ютері */
