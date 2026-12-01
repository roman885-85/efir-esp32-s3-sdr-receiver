/* ES3C28P (ESP32-S3 N16R8, 2,8" ILI9341V 320×240 IPS, сенсор FT6336, ES8311 + підсилювач FM8002E,
 * SD, WS2812, батарея): екранний інтерфейс SDR для бекенду S3.
 * API плати зберігає імена порту Cardputer ADV (cp_* / CP_*), щоб listen.c і scan.c перейшли майже без змін;
 * «клавіатура» — це тач-інтерфейс. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_attr.h"

#include "sdr_local.h"
#include "sdr_view.h"
#include "font_ui.h"

/* Екран: 320×240 ландшафт (Adafruit rotation 3, MADCTL 0xE8 — як у проєкту POTUZHNE RADIO). */
#define CP_LCD_W 320
#define CP_LCD_H 240
#define CP_STRIP_H 16
#define CP_STRIP_MAX_H 24 /* найбільша смуга, яку вміщує буфер: шапка й нижній рядок мають 20 рядків */
void cp_lcd_init(void);
void cp_lcd_flip(bool flipped);
/* Виводить w×h пікселів RGB565 (старший байт перший); після повернення буфер можна використовувати знову. */
void cp_lcd_blit(int x, int y, int w, int h, const uint16_t *pixels);
uint16_t *cp_lcd_strip(void); /* DMA-буфер CP_LCD_W × CP_STRIP_MAX_H пікселів */
void cp_lcd_backlight(unsigned percent);
void cp_lcd_diff(bool on); /* статична сторінка: не слати повноширинні смуги, що не змінились (швидкий рендер, прийом панелі HA) */
/* Копія останнього кадру для команди SCREEN? (PSRAM, RGB565 старшим байтом уперед), NULL — якщо нема. */
uint16_t *cp_lcd_shadow(void);
void cp_lcd_shadow_note(int x, int y, int w, int h, const uint16_t *pixels);

/* Сенсор FT6336 (I2C 16/15, INT 17, RST 18): задача опитування 100 разів/с, події в чергу — логіка з радіо (touch.c). */
enum { CP_TOUCH_DOWN = 1, CP_TOUCH_MOVE, CP_TOUCH_UP };
typedef struct { uint8_t type; int16_t x, y; uint32_t ms; } cp_touch_ev_t;
void cp_touch_init(void);
bool cp_touch_next(cp_touch_ev_t *ev);           /* наступна подія (екранні координати з поправкою); false — немає */
void cp_touch_flush(void);                        /* скинути накопичені події (після довгої дії) */
void cp_touch_inject(int x, int y, int hold_ms); /* синтетичний дотик (команда TAP) тим самим шляхом */
void cp_touch_inject_drag(int x0, int y0, int x1, int y1, int ms); /* синтетичне ведення (команда DRAG) */
void cp_touch_flip(bool flipped);
void cp_touch_raw(char *out, int n);             /* рядок стану сенсора для TOUCH? */
/* Поправка країв по осях (як у радіо): координати xl..xr → CP_CAL_LO..CP_CAL_XHI, yt..yb → CP_CAL_LO..CP_CAL_YHI. */
#define CP_CAL_LO 24
#define CP_CAL_XHI (CP_LCD_W - 1 - CP_CAL_LO)
#define CP_CAL_YHI (CP_LCD_H - 1 - CP_CAL_LO)
typedef struct { uint8_t valid; int16_t xl, xr, yt, yb; } cp_touch_cal_t;
void cp_touch_set_cal(const cp_touch_cal_t *c, bool save);
bool cp_touch_cal_valid(void);
void cp_touch_raw_mode(bool raw);                /* під час калібрування — без поправки */
void cp_touch_last_raw(int *ux, int *uy);        /* останній дотик без поправки */
IRAM_ATTR bool cp_kbd_pending(void);             /* лінія INT активна: завершує IQ-прогін */
bool cp_kbd_irq_ok(void);
void *cp_i2c_bus(void);                          /* i2c_master_bus_handle_t, спільна з кодеком */

/* «Клавіші» тач-інтерфейсу: UI кладе ASCII-коди (прив'язки Cardputer), які читає listen.c. */
int cp_kbd_read(void);
void cp_key_push(int k);
#define CP_KEY_ENTER '\n'
#define CP_KEY_BACKSPACE '\b'
#define CP_KEY_ESC 0x1b
#define CP_KEY_TAB '\t'
#define CP_KEY_UP 0x100
#define CP_KEY_DOWN 0x101
#define CP_KEY_LEFT 0x102
#define CP_KEY_RIGHT 0x103
#define CP_KEY_DEL 0x104
/* службові клавіші інтерфейсу (ui.c): головне меню, аркуш «Ще…», клавіатура частоти */
#define CP_KEY_HOME 0x200
#define CP_KEY_MORE 0x201
#define CP_KEY_FREQ 0x203
#define CP_KEY_INFO 0x202 /* «Що це і як користуватись» — опис поточного розділу */
#define CP_KEY_NAVBACK 0x21D /* «Назад» — туди, звідки прийшли (на першому рівні — головний екран) */
#define CP_KEY_LMODEPICK 0x21E /* «Слухати»: вибір режиму прийому зі списку */
#define CP_KEY_CTL 0x2BF  /* рядок із повзунком чи перемикачем варіантів (значення міняє сам дотик, не клавіша) */

/* Вигляд рядка списку (налаштування, аркуш «Ще…»): ▶ перехід, перемикач так/ні, лише показ, смужки сигналу,
 * перемикач варіантів (усі видно, вибраний підсвічено), повзунок. */
enum { RK_NAV, RK_TOGGLE, RK_INFO, RK_SIGNAL, RK_SEG, RK_SLIDER, RK_ACT }; /* RK_ACT — дія на місці: аркуш не закривається, у шапці — що сталось */
/* Що міняє рядок-перемикач чи повзунок (ui.c: ctl_*); L* — «Слухати» (listen.c: cp_listen_ctl_*). */
enum { CTL_BRIGHT, CTL_VOLUME, CTL_LANG, CTL_BATSAVE, CTL_GAINMODE, CTL_GAINLVL, CTL_FILTER, CTL_AVG, CTL_STEP, CTL_SPAN,
       CTL_EXTTYPE, CTL_EXTBAND, CTL_EXTPRESET, CTL_LVOL, CTL_LSQL, CTL_LSTEP, CTL_LMODE, CTL_LBAND, CTL_LSCAN, CTL_N };

/* Динамік: кодек ES8311 (I2C 0x18, MCLK 4, BCLK 5, LRCK 7, DOUT 8) + підсилювач FM8002E (GPIO1, LOW = увімк).
 * 31,25 кГц моно; кільце DMA I2S крутиться само, тож cp_audio_put працює із замаскованими перериваннями. */
#define CP_AUDIO_RATE 31250
bool cp_audio_init(void);
bool cp_audio_start(void);
void cp_audio_stop(void);
void cp_audio_put(int32_t sample); /* IRAM; обрізається до int16 */
void cp_audio_pause(void);
void cp_audio_tone(unsigned hz, unsigned amplitude);
void cp_audio_volume(unsigned percent); /* гучність ЦАП кодека 0..100 */
void cp_audio_status(char *out, int n);  /* рядок стану для AUDIO? */

/* WS2812 на GPIO42 і дільник батареї на GPIO9. */
void cp_led_init(void);
void cp_led_set(uint8_t r, uint8_t g, uint8_t b);
unsigned cp_battery_mv(void); /* 0 — якщо недоступно */
int cp_adc_mv(int gpio);        /* RSSI модулів: GPIO2 або GPIO3, мВ; −1 — помилка */
bool cp_usb_connected(void);

/* Режим слухання (listen.c) і сканер (scan.c), як на Cardputer. */
bool cp_listen_enter(unsigned khz, bool scan);
bool cp_listen_active(void);
void cp_listen_step(bool host_active);
unsigned cp_listen_khz(void);
void cp_listen_pan_begin(void);   /* свайп-настройка: запам'ятати частоту на початку жесту */
void cp_listen_pan(int dkhz);     /* підстроїти на dkhz кГц від початку жесту */
/* Повзунки й перемикачі аркуша «Ще…» слухання (малює й обробляє дотики ui.c); id — CTL_LVOL…CTL_LBAND. */
int cp_listen_ctl_count(int id);  /* варіантів (перемикач) чи положень (повзунок) */
int cp_listen_ctl_get(int id);
void cp_listen_ctl_set(int id, int v);
const char *cp_listen_ctl_text(int id, int i, char *buf, int n); /* підпис варіанта / значення повзунка */
int cp_listen_cfg_get(int id);          /* збережене налаштування слухання (CTL_LVOL/LSQL/LSTEP/LMODE) — для CFG? */
void cp_listen_cfg_set(int id, int v);  /* змінити й зберегти — для SET (повернути налаштування користувача після перевірок) */
enum { CP_SCAN_NARROW, CP_SCAN_WIDEFM, CP_SCAN_DATA };
typedef struct { unsigned khz; uint8_t kind, snr, pres; } cp_scan_hit_t;
void cp_scan_begin(void);
bool cp_scan_sweep(unsigned *pass, unsigned *mhz);
unsigned cp_scan_found(unsigned *left);
bool cp_scan_next(cp_scan_hit_t *hit);
void cp_scan_never(unsigned khz);
bool cp_scan_dead(unsigned khz);
void cp_scan_alive(unsigned khz);
const char *cp_scan_band(unsigned khz);
extern int cp_scan_band_id;          /* 0 — ISM 2300–2483, 1 — весь діапазон 1840–2720 */
void cp_scan_set_band(int id);

/* Спільне малювання (ui.c). */
#define cp_fill sv_fill
#define cp_rgb sv_rgb
/* Текст UTF-8 шрифтами Terminus; прозорий фон; повертає намальовану ширину. */
int cp_text(uint16_t *buf, int w, int h, int x, int y, const char *utf8, uint16_t fg, const cfont_t *f);
int cp_text_w(const char *utf8, const cfont_t *f);
void cp_ui_help(const char *const *lines, int n);
void cp_ui_frozen(unsigned listen_khz);
void cp_ui_listen_mark(unsigned khz); /* «Слухати»: риска частоти на спектрі — за пальцем під час свайпу */
void cp_ui_resume(bool host);
float *cp_ui_pano(unsigned lo_khz, unsigned hi_khz);
void cp_ui_pano_scale(const float *db);
#define CP_PANEL_Y 110 /* панель слухання — під спектром і віссю, до нижнього ряду кнопок (200) */
/* Кнопки сторінок, які малює listen.c: нижній ряд (до 5 по 64 px) і аркуш «Ще…» (рядки по 36 px). */
typedef struct { const char *label; int key; const char *hint; } cp_button_t; /* hint — сіре пояснення під рядком аркуша */
void cp_ui_bottom(const cp_button_t *b, int n);
void cp_ui_sheet(const cp_button_t *rows, int n, const uint8_t *kinds, const uint8_t *aux); /* kinds — RK_*, aux — CTL_* (NULL — звичайні рядки) */
void cp_ui_poll(void);    /* події сенсора → клавіші/дії; викликати перед cp_kbd_read */
bool cp_ui_animating(void); /* список чи опис котиться (палець чи накат): слуханню — короткі прогони, щоб прокрутка йшла плавно */
bool cp_ui_overlay(void); /* відкрито аркуш, опис або клавіатуру — сторінці не малювати */
void cp_ui_info(int text_id); /* показати опис (texts.h) поверх сторінки, з прокруткою */
int cp_ui_badge_state(void);  /* значок у шапці: 0 — немає, 1 — «?» (пояснення цього екрана), 2 — «×» (закрити пояснення) */
void cp_ui_badge_draw(uint16_t *b, int cx); /* намалювати значок у буфер шапки 320×20 з центром cx */
bool cp_touch_down(void);     /* палець зараз на екрані (за задачею опитування сенсора) */
