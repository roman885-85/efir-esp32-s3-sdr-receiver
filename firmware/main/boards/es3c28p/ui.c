/* ЕФІР — екранний інтерфейс під палець для ES3C28P (320×240, сенсор FT6336), переписаний з нуля 17.10.2026 за
 * зауваженнями користувача («меню переробити з нуля; сенсор не відкалібровано; зависає при перегортанні»).
 *
 *   +--------------------------------------------------+
 *   | шапка 20: сторінка · стан · пульс · батарея       |
 *   | вміст 180 (20…199): спектр / список / графік      |
 *   | нижній ряд 40 (200…239): 5 кнопок по 64 px        |
 *   +--------------------------------------------------+
 *
 * Головний екран — 9 плиток 106×73 на весь екран. На кожній сторінці ліворуч унизу завжди «Меню», праворуч — «Ще…»,
 * що відкриває аркуш решти дій рядками по 36 px (гортається веденням пальця). Частота вводиться великою клавіатурою.
 * Дотики приходять подіями із задачі опитування сенсора (touch.c, 100 разів/с, логіка з радіо): натиск, ведення,
 * відпускання → тут розпізнаються дотик, довгий дотик (600 мс) і ведення (горизонтальне на спектрі — перестройка).
 * Довгі операції (панорама, перешкоди, декодер) ідуть шматками по одному знімку за такт, тож кнопки відповідають
 * завжди; у шапці пульсує квадратик — видно, що пристрій живий. Команди хоста SCREEN? / TAP / KEYCODE / KEYS? /
 * CFG? / HEAP? / UP? (receiver.c) лишаються для перевірок із комп'ютера; 240 бінів спектра розтягнуто на 320 стовпців. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "es3c28p.h"
#include "esp_private/esp_gpio_reserve.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_core_dump.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "ring_capture.h"
#include "lang.h"
#include "decode.h"
#include "ext.h"
#include "ext_page.h"
#include "cal.h"
#include "pano.h"
#include "bands.h"
#include "interf.h"
#include "splash_logo.h"
#include "texts.h"
#include "icons.h"
#include "battery.h"
#include "sdcard.h"
#include "card_page.h"
#include "card_view.h"
#include "devsig.h"
#include "wifi_text.h"

int ui_lang; /* 0 — українська, 1 — English; зберігається у cfg.lang */

/* ---------- геометрія ---------- */
#define W CP_LCD_W
#define H CP_LCD_H
#define STATUS_H 20
#define CONTENT_Y 20
#define CONTENT_H 180
#define INFO_Y 186      /* рядок підказки/маркера — останні 14 px вмісту */
#define INFO_H 14
#define BOTTOM_Y 200
#define BOTTOM_H 40
#define NBOTTOM 5
#define BTN_W (W / NBOTTOM)
#define ROW_H 40        /* рядок аркуша «Ще…» і списку налаштувань: назва + сіре пояснення */
#define STRIP 20        /* смуга малювання вмісту (320×20 у буфер 320×24) */
#define SPEC_Y 20
#define SPEC_H 80
#define AXIS_Y 100
#define AXIS_H 10
#define WF_Y 110
#define WF_H 76
#define NBINS SV_BINS
#define PX2BIN(px) ((px) * NBINS / W)
#define TILE_W 106
#define TILE_H 73

#define FRAME_US 40000
#define SAVE_US 3000000
#define LONG_US 600000
#define NOTE_US 3000000
#define DRAG_PX 12
#define LISTEN_PAN_KHZ 2000u /* повний свайп по ширині екрана = 2 МГц: точна настройка слухання (не стрибає на десятки МГц) */
#define BAND_MHZ 2442 /* огляд 80 МГц: 2404,5–2479,5 МГц, канали Wi-Fi 1–13 */
#define CHANNELS 13
#define spans sv_spans
static const unsigned steps[] = {1, 2, 5, 10, 20};
#define NSTEPS 5

enum { PAGE_HOME, PAGE_SPEC, PAGE_PANO, PAGE_CHAN, PAGE_INTERF, PAGE_HUNT, PAGE_DECODE, PAGE_EXT, PAGE_SET, PAGE_CAL, PAGE_HELP, PAGE_CARD,
       PAGE_WIFI, PAGE_NETS, PAGE_NETSIG, PAGE_DEV, PAGES }; /* WIFI — розділ мереж; NETS — мережі навколо; NETSIG — сила сигналу однієї мережі;
                                                              * DEV — «Розумний дім»: куди дістає сигнал пристрою Wi-Fi */
/* службові клавіші інтерфейсу: сторінкам і listen.c не доходять */
#define K_HOME CP_KEY_HOME
#define K_MORE CP_KEY_MORE
#define K_FREQ CP_KEY_FREQ
#define K_UP 0x204
#define K_DOWN 0x205
#define K_HELP 0x206
#define K_CAL 0x207
#define K_RESETCFG 0x208
#define K_USB 0x20E
#define K_BACK 0x209
#define K_NOP 0x20A
#define K_BATSAVE 0x20B
#define K_INFO CP_KEY_INFO
#define K_PGUP 0x20C
#define K_PGDN 0x20D
#define K_CARD 0x20F /* сторінка «Картка» (рядок у налаштуваннях); 0x20E — K_USB */
#define K_UPNAV 0x215     /* «Назад» усередині групи налаштувань — до списку груп */
#define K_RESET_ASK 0x216 /* «Скинути налаштування» — спершу перепитати */
#define K_NAVBACK CP_KEY_NAVBACK /* «Назад» на кожній сторінці — туди, звідки прийшли (журнал переходів, а не сталий «батько») */
#define K_INFO_ACT 0x218  /* кнопка дії під поясненням, зібраним на льоту (картка мережі → «Стежити») */
#define K_DEC_MODEPICK 0x219 /* Декодер: список «Що слухати?» */
#define K_DEC_CHANPICK 0x21A /* Декодер: список «Який канал?» */
#define K_DEC_DIAG 0x21B     /* Декодер: технічні подробиці */
#define K_INFO_ACT2 0x21C    /* друга кнопка дії під поясненням (картка мережі → «Це моя» / «Не моя») */
#define K_PICK_MODE 0x280    /* + режим декодера 0..3 */
#define K_PICK_CHAN 0x2A0    /* + 0 «усі по черзі», + 1 + i — канал i */
#define K_RC_LO 0x2B2   /* Декодер пультів: задати початок діапазону свіпу (клавіатура частоти) */
#define K_RC_HI 0x2B3   /* … задати кінець діапазону свіпу */
#define K_W_NETS 0x230    /* рядки розділу Wi-Fi */
#define K_W_CHAN 0x231
#define K_W_INTERF 0x232
#define K_W_HUNT 0x233
#define K_W_SIGNAL 0x234
#define K_W_MYNET 0x235   /* «Моя мережа» — вибрати зі списку */
#define K_W_FORGET 0x236  /* «Забути мою мережу» */
#define K_W_QUIET 0x237   /* «Тихе сканування» так/ні */
#define K_W_REPORT 0x238  /* «Зберегти звіт на картку» */
#define K_SETGRP 0x220    /* + номер групи налаштувань (1..3) */
#define K_EXT_TYPEPICK 0x225 /* Модулі: список «Який модуль під'єднано?» (було — перебір по колу наосліп) */
#define K_EXT_BANDPICK 0x226 /* Модулі: список діапазонів */
#define K_EXT_PRESETPICK 0x227 /* Модулі: список наборів LoRa */
#define K_WIPE_ASK 0x228 /* Картка: «Очистити все» — спершу питання */
#define K_CV_PREV 0x229  /* перегляд файла картки: сусідній новіший */
#define K_CV_NEXT 0x22A  /* … старіший */
#define K_CV_DEL 0x22B   /* видалити вибраний файл — спершу питання */
#define K_CV_DELYES 0x22C
#define K_CV_FULL 0x22D  /* картинка на весь екран */
#define K_CV_PAIR 0x22E  /* знімок IQ ↔ його опис */
#define K_WIPE_YES 0x22F /* «Так, видалити все» */
#define K_DEV_FOLLOW 0x239 /* «Розумний дім»: стежити за найближчим */
#define K_DEV_MARK 0x23A   /* позначка місця */
#define K_DEV_TONE 0x23B   /* клацання на кожен кадр */
#define K_DEV_CLEAR 0x23C  /* перелік заново */
#define K_PRESETS 0x23D    /* «Канали одним дотиком» — список каналів протоколів */
#define K_PRESET 0x300     /* + номер каналу зі списку presets[] (до 32) */
#define K_OCC 0x23E        /* Панорама: вигляд «рівень / зайнятість» ('o' зайнято — переворот екрана) */
#define K_PICK_GEN 0x2C0  /* + варіант загального списку вибору (ctl_picker) */
#define NAV_N 8           /* журнал переходів для «Назад» */
#define HDR_SHOT_US 1500000 /* утримання шапки — знімок екрана; коротший дотик шапки — пояснення «?» */

/* Збережені налаштування (NVS "es3c28p"/"cfg"). */
static struct {
    uint32_t freq;
    uint8_t span, step, flip, dc_fix, avg, page, bright, volume;
    int8_t gain; /* −1: апаратне АРП */
    int8_t ref_db, range_db;
    uint8_t peak_hold, marker, lang, filter; /* filter: 0 авто за оглядом (80/40 → широкий, 16 → PHY), 1 — завжди широкий, 2 — 20 МГц */
    uint8_t bat_save; /* економія батареї: 0 вимк, 1..4 — 10/15/30/60 с без дотиків (як у радіо) */
} cfg = {2437, 0, 3, 0, 1, 2, PAGE_HOME, 80, 75, -1, -20, 70, 1, 1, 0, 0, 0};
#define CFG_V1_SIZE 20 /* розмір до поля bat_save: старі збережені налаштування переносимо */

static bool ok, paused, dirty_axis = true, auto_ref = true, host_shown, sniff, full_redraw = true, content_dirty = true;
static int sniff_cycles = -1;
static const char *note; /* разове повідомлення в рядку підказки */
#define NOTE_N 48
static char *note_buf; /* NOTE_N, у PSRAM */
static int64_t note_until, next_frame, save_at, hold_until;
static unsigned listen_mark; /* кГц, 0 — немає */
static unsigned pano_lo, pano_hi; /* кГц; панорама сканера на екрані, поки pano_hi */
static int8_t user_ref, user_range;
static float *spec, *peak, *scratch;
static uint8_t *wf;
static unsigned wf_top;
static uint16_t *lut;            /* 256, у PSRAM (BSS впритул до кільця приймача) */
#define LINE_N 160
static char *status_line, *bottom_line; /* LINE_N кожен, у PSRAM */
static int marker_px = -1; /* стовпець дотику (0..319), −1 — найсильніший */
static bool host_now, boot_cal, first_cal, home_after_leave;
/* Мережі Wi-Fi (сканування штатним драйвером) — сторінка КАНАЛИ. */
static wifi_ap_record_t *nets;
static int nnets = -1; /* −1 — ще не сканували */
static int64_t nets_at;
/* Зайнятість (сторінка КАНАЛИ). */
static uint32_t frames, busy_frames[CHANNELS];
static int64_t survey_us, survey_last;
static float live[CHANNELS], floor_db = -90;
/* Шукач. */
static float lock_mhz;
static float *hunt_hist; /* 60 точок по 0,5 с (PSRAM) */
static int hunt_n;
static int64_t hunt_last;
static bool hunt_source;
static float level_db = -90, level_peak = -90, top_db = -90;
static int top_bin;
/* Діагностика живості (UP?). */
static volatile unsigned long ui_beats;
static const char *volatile ui_stage = "init";
static uint8_t beat_phase;
/* Нижній ряд, аркуш «Ще…», список налаштувань, клавіатура. */
static cp_button_t bottom[NBOTTOM];
static int nbottom, pressed_btn = -1, pressed_tile = -1;
static const cp_button_t *sheet_rows;
static int nsheet;
static bool sheet_open;
#define LIST_MAX 40               /* рядків у списку чи аркуші (було 16 — у налаштуваннях мовчки зникали останні рядки); 40 — усі мережі */
#define NETS_MAX 40               /* мереж за одне сканування (було 20 — у багатоквартирних будинках частина губилась) */
static cp_button_t *own_rows;   /* LIST_MAX, у PSRAM */
#define ROW_N 64
static char (*row_text)[ROW_N];  /* LIST_MAX×ROW_N, у PSRAM */
static int rows_n;
/* Вигляд рядка (RK_*) і що міняє повзунок чи перемикач (CTL_*) — у es3c28p.h: спільні з listen.c. */
/* Новий стан інтерфейсу — одним блоком у PSRAM (BSS упритул до кільця приймача: тут лише вказівник). */
typedef struct {
    uint8_t set_group;          /* налаштування: 0 — список груп, 1..3 — група */
    uint8_t row_kind[LIST_MAX]; /* RK_* для рядків списку */
    uint8_t row_set[LIST_MAX];  /* RK_SEG/RK_SLIDER — CTL_*; RK_TOGGLE — 1 увімкнено; RK_SIGNAL — смужки 0..4 */
    const char *sheet_title;    /* заголовок аркуша поверх сторінки; NULL — «<сторінка> · інші дії» */
    const uint8_t *sheet_kinds, *sheet_aux;   /* вигляд рядків відкритого аркуша (NULL — звичайні) */
    const uint8_t *lsheet_kinds, *lsheet_aux; /* те саме для аркуша «Слухати» (дає listen.c) */
    uint8_t pick_ctl;           /* що міняє загальний список вибору (CTL_*) */
    str_id_t pick_title;        /* його заголовок і пояснення варіантів — щоб перебудувати список на місці після вибору */
    const hint_id_t *pick_hints;
    uint8_t sheet_more;         /* відкритий аркуш — «Ще…»: 1 сторінки, 2 «Слухати» (0 — інший: вибір, питання) */
    uint8_t back_sheet;         /* вибір чи пояснення відкрито з «Ще…» (1/2): «Назад» повертає в «Ще…», а не на сторінку */
    int more_pos;               /* де був прокручений «Ще…» — туди ж і повернутись */
    char cv_title[48];          /* шапка перегляду файла: «SC000007.PNG · 3 з 69» */
    char del_title[48];         /* «Видалити SC000007.PNG?» */
    char dv_title[48];          /* шапка «Розумного дому» */
    uint8_t cv_full;            /* картинка на весь екран: 1 — намалювати, 2 — намальовано (дотик — назад) */
    uint8_t nav[NAV_N], nav_n;  /* журнал переходів: сторінка | група налаштувань << 5 */
    bool nav_back;              /* перехід — крок назад (не записувати в журнал) */
    uint8_t listen_from;        /* сторінка, з якої ввімкнули «Слухати»: «Назад» повертає туди */
    bool pan_active;            /* спектр тягнуть пальцем: показ уже зсунуто, приймач — коли палець зупиниться */
    int pan_bins;               /* на скільки бінів зсунуто від початку свайпу */
    int64_t pan_move_us;        /* останній рух пальця */
    /* пояснення, зібране на льоту (картка мережі): текст, заголовок, кнопка дії */
    char dyn_text[2048];
    char dyn_title[40];
    int info_act, info_act2;
    const char *info_act_label, *info_act2_label;
    cp_button_t act_btn, act_btn2;
    /* мережі навколо: другий рядок кожної мережі й порядок за силою сигналу */
    char hint_text[LIST_MAX][ROW_N];
    uint8_t net_order[LIST_MAX];
    uint8_t nets_pick;          /* дотик по мережі в списку: 0 — картка, 1 — одразу стежити за сигналом, 2 — запам'ятати як мою */
    /* моя мережа й тихе сканування — окремими ключами NVS "mynet", "quiet" (структуру cfg не чіпаємо) */
    bool my_have, quiet;
    uint8_t my_bssid[6], my_chan; char my_ssid[33];
    /* сила сигналу: пошук лише на каналі мережі (кілька оновлень за секунду); не почули тричі — пошук по всіх каналах */
    bool scan_one;
    int ns_miss;
    unsigned ns_upd, ns_scan_ms; /* для перевірки (CFG?): скільки пошуків однієї мережі завершилось і скільки тривав останній */
    int64_t ns_hist_us;
    wifi_ap_record_t ns_rec[4];
    /* картка мережі (копія — список могли оновити, поки картка відкрита) */
    uint8_t card_bssid[6]; char card_ssid[33]; int card_chan;
    /* сила сигналу однієї мережі */
    uint8_t ns_bssid[6]; char ns_ssid[33]; int ns_chan;
    bool ns_have;               /* мережу вибрано */
    bool ns_seen;               /* хоч раз почули */
    int ns_rssi, ns_best;
    int64_t ns_heard_us, ns_scan_us;
    float ns_hist[60]; int ns_n;
    const char *hunt_name;      /* Шукач джерела перешкоди: назва в шапці */
} ui2_t;
static ui2_t *u2;
static const cp_button_t *listen_sheet;
static int nlisten_sheet;
/* Прокрутка — логіка з радіо (m2ui): ведення пальцем зі згладженою швидкістю, гумка за краями, накат із тертям,
 * пружина назад; дотик під час накату лише зупиняє список і нічого не натискає. */
typedef struct {
    float pos, vel, dvel, target;
    int scroll0, py0, ply, max;
    uint32_t last_move, dt_ms, fling_ms;
    bool drag, fling;
} scroller_t;
static scroller_t sheet_sc, set_sc, info_sc;
/* Опис розділу поверх сторінки (texts.h), рядки переносяться по словах. */
typedef struct { uint16_t off; uint8_t len, indent, style; } tline_t;
#define TL_MAX 220
static tline_t *tl;      /* TL_MAX, у PSRAM */
static int ntl, info_id = -1;
static bool info_open;
#define INFO_LH 18
static bool scrolling, tap_blocked;
static scroller_t *drag_sc; /* список, який почали вести; якщо його закрили посеред жесту — прокрутку скасовуємо (падіння 17.10: sc_move(NULL)) */
static int64_t last_scroll_draw;
static int64_t anim_at;
/* Батарея: попередження, економія екрана. */
static int64_t last_touch, beep_until, bat_note_until;
static bool dimmed, wake_only, beep_started_audio;
static char *bat_note; /* 64, у PSRAM */
static uint32_t step_max_us, meas_max_us;
static int64_t scan_t0; /* початок фонового сканування мереж */
static const char *step_max_stage = "-";
static char lbl_l[24], lbl_r[24];
static bool kp_active;
static char kp_buf[12];
static int kp_target; /* 0 — спектр, 1 — слухання (цифри йдуть у listen.c) */
/* Стан дотику. */
static bool down, long_done, dragging;
static int down_x, down_y, cur_x, cur_y;
static int64_t down_at;
static unsigned pan_freq0; /* частота на початку свайпу по спектру */
/* Журнал останніх клавіш для KEYS?: час (мс), код, джерело (0 — дотик, 1 — хост). */
typedef struct { uint32_t ms; int key; uint8_t src; } keylog_t;
static keylog_t *keylog; /* 16, у PSRAM */
static unsigned keylog_n;
static uint8_t key_src;
static void keylog_add(int k) { if (!keylog) return; keylog[keylog_n % 16] = (keylog_t){(uint32_t)(esp_timer_get_time() / 1000), k, key_src}; keylog_n++; }

/* ---------- текст шрифтами Terminus ---------- */
/* Наступний символ UTF-8; обірвана послідовність у кінці рядка (після обрізання буфера) не перескакує NUL. */
static int utf8_next(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    int c = *p++;
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    for (int i = 0; i < n; i++) if ((p[i] & 0xC0) != 0x80) {n = i; break;}
    if (n == 3) c = ((c & 7) << 18) | ((p[0] & 63) << 12) | ((p[1] & 63) << 6) | (p[2] & 63);
    else if (n == 2) c = ((c & 15) << 12) | ((p[0] & 63) << 6) | (p[1] & 63);
    else if (n == 1) c = ((c & 31) << 6) | (p[0] & 63);
    else if (c >= 0xC0) c = '?';
    *s = (const char *)(p + n);
    return c;
}
static int glyph_index(const cfont_t *f, int c) {
    int lo = 0, hi = f->n - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (f->codes[m] == c) return m;
        if (f->codes[m] < c) lo = m + 1; else hi = m - 1;
    }
    return c == '?' ? -1 : glyph_index(f, '?');
}
static uint16_t px_mix(uint16_t fg, uint16_t bg, int a); /* змішування з урахуванням переставлених байтів кадру (нижче) */
static int glyph_adv(const cfont_t *f, int c) { int gi = glyph_index(f, c); return gi >= 0 && f->adv ? f->adv[gi] : f->w; }
int cp_text(uint16_t *buf, int w, int h, int x, int y, const char *s, uint16_t fg, const cfont_t *f) {
    int x0 = x;
    while (*s) {
        int c = utf8_next(&s);
        int gi = glyph_index(f, c);
        if (gi < 0) { x += f->w; continue; }
        int adv = f->adv ? f->adv[gi] : f->w;
        const uint8_t *g = f->bits + (unsigned)gi * f->h * f->bpr;
        if (y + f->h > 0 && y < h)
            for (int cy = 0; cy < f->h; cy++) {
                int py = y + cy;
                if (py < 0 || py >= h) continue;
                const uint8_t *row = g + cy * f->bpr;
                for (int cx = 0; cx < f->w; cx++) {
                    int px = x + cx;
                    if (px < 0 || px >= w) continue;
                    int a; /* покриття 0..32 */
                    if (f->bpp == 4) { uint8_t by = row[cx >> 1]; int n = (cx & 1) ? (by & 0xF) : (by >> 4); if (!n) continue; a = (n * 32 + 7) / 15; }
                    else { if (!(row[cx >> 3] & (0x80 >> (cx & 7)))) continue; a = 32; }
                    buf[py * w + px] = a >= 32 ? fg : px_mix(fg, buf[py * w + px], a);
                }
            }
        x += adv;
    }
    return x - x0;
}
int cp_text_w(const char *s, const cfont_t *f) {
    int wd = 0;
    while (*s) wd += glyph_adv(f, utf8_next(&s));
    return wd;
}
/* Обрізати рядок до ширини px (пропорційний шрифт) з «…» наприкінці, не розриваючи символ UTF-8. */
static void fit_text(char *s, int cap, int px, const cfont_t *f) {
    if (cp_text_w(s, f) <= px) return;
    int ell = glyph_adv(f, 0x2026), wsum = 0, keep = 0;
    const char *p = s;
    while (*p) {
        const char *q = p; int c = utf8_next(&q);
        if (wsum + glyph_adv(f, c) + ell > px) break;
        wsum += glyph_adv(f, c); keep = (int)(q - s); p = q;
    }
    if (keep + 4 <= cap) { memcpy(s + keep, "…", 3); s[keep + 3] = 0; }
}
/* Символ, якщо він є у шрифті, інакше запасний напис. */
/* символ s, якщо шрифт його має, інакше fallback (відсутній символ glyph_index підміняє знаком «?» — його й відсіюємо) */
static const char *sym(const cfont_t *f, int code, const char *s, const char *fallback) { int g = glyph_index(f, code); return g >= 0 && (code == '?' || g != glyph_index(f, '?')) ? s : fallback; }

/* ---------- кольори ---------- */
#define C_BG cp_rgb(8, 10, 20)
#define C_BAR cp_rgb(20, 24, 40)
#define C_ICON cp_rgb(170, 182, 210) /* значки шапки — один нейтральний колір; кольорове — лише стан (зарядка, мало заряду) */
#define C_TEXT cp_rgb(230, 240, 255)
#define C_DIM cp_rgb(158, 170, 205)
#define C_GREEN cp_rgb(60, 255, 120)
#define C_YEL cp_rgb(255, 210, 0)
#define C_RED cp_rgb(255, 60, 60)
#define C_BTN cp_rgb(34, 40, 64)
#define C_BTN_ON cp_rgb(70, 90, 150)
#define C_BTN_EDGE cp_rgb(60, 70, 100)
#define C_BTN_EDGE2 cp_rgb(110, 130, 180) /* яскравіша рамка натиснутої плитки */
#define C_TILE cp_rgb(26, 32, 56)
#define C_ROW_A cp_rgb(14, 18, 32)
#define C_ROW_B cp_rgb(22, 27, 46)

/* ---------- віджети ---------- */
/* Прямокутник з рамкою і текстом (до двох рядків, по центру), смугами, що вміщуються в буфер 320×24. */
static void draw_box(int x, int y, int w, int h, uint16_t bg, uint16_t edge, const char *l1, const cfont_t *f1, uint16_t c1,
                     const char *l2, const cfont_t *f2, uint16_t c2) {
    uint16_t *b = cp_lcd_strip();
    int rows = (W * CP_STRIP_MAX_H) / w;
    int ty1 = l2 ? (h - f1->h - f2->h - 4) / 2 : (h - f1->h) / 2, ty2 = ty1 + f1->h + 4;
    for (int y0 = 0; y0 < h; y0 += rows) {
        int hh = h - y0 < rows ? h - y0 : rows;
        for (int yy = 0; yy < hh; yy++) {
            int yl = y0 + yy;
            for (int xx = 0; xx < w; xx++) b[yy * w + xx] = (yl == 0 || yl == h - 1 || xx == 0 || xx == w - 1) ? edge : bg;
        }
        if (l1) cp_text(b, w, hh, (w - cp_text_w(l1, f1)) / 2, ty1 - y0, l1, c1, f1);
        if (l2) cp_text(b, w, hh, (w - cp_text_w(l2, f2)) / 2, ty2 - y0, l2, c2, f2);
        cp_lcd_blit(x, y + y0, w, hh, b);
    }
}
static bool page_fullscreen(void) { return (cfg.page == PAGE_HOME || cfg.page == PAGE_CAL || kp_active) && !info_open; }

/* ---------- прокрутка (радіо) ---------- */
static int sc_pos(const scroller_t *s) { return (int)lroundf(s->pos); }
static void sc_reset(scroller_t *s, int max) { memset(s, 0, sizeof(*s)); s->max = max < 0 ? 0 : max; }
static void sc_set_max(scroller_t *s, int max) { s->max = max < 0 ? 0 : max; if (!s->drag && !s->fling && s->pos > s->max) s->pos = s->max; }
static bool sc_press(scroller_t *s, int y, uint32_t t) {
    bool caught = s->fling && fabsf(s->vel) > 40; /* палець зупинив накат: цей дотик нічого не натискає */
    s->fling = s->drag = false; s->vel = s->dvel = 0;
    if (s->pos < 0) s->pos = 0;
    if (s->pos > s->max) s->pos = s->max;
    s->target = s->pos; s->py0 = s->ply = y; s->last_move = t; s->dt_ms = 0;
    return caught;
}
static void sc_begin(scroller_t *s, int y, uint32_t t) { s->drag = true; s->scroll0 = sc_pos(s); s->py0 = s->ply = y; s->last_move = t; s->target = s->pos; s->dvel = s->vel = 0; s->dt_ms = 0; }
static void sc_move(scroller_t *s, int y, uint32_t t) {
    float target = s->scroll0 - (y - s->py0);
    if (target < 0) target *= 0.35f; /* гумка за краями */
    if (target > s->max) target = s->max + (target - s->max) * 0.35f;
    uint32_t dt = t - s->last_move;
    if (dt > 0) {
        float v = -(float)(y - s->ply) * 1000.0f / dt;
        s->vel = s->vel * 0.5f + v * 0.5f;          /* для накату після відпускання */
        float k = (float)dt / (float)(dt + 70);    /* стала часу 70 мс */
        s->dvel += (v - s->dvel) * k;
        if (s->dvel > 1800) s->dvel = 1800;
        if (s->dvel < -1800) s->dvel = -1800;
    }
    s->ply = y; s->last_move = t; s->target = target;
}
static void sc_release(scroller_t *s, uint32_t t) {
    if (!s->drag) return;
    if (t - s->last_move > 90) s->vel = 0;          /* палець зупинився перед відпусканням */
    s->drag = false; s->fling = true; s->fling_ms = 0;
}
static void sc_page(scroller_t *s, int dir) { /* кнопки ▲ ▼: на екран угору чи вниз */
    s->drag = false; s->fling = false; s->vel = 0;
    float p = s->pos + dir * (CONTENT_H - ROW_H);
    s->pos = p < 0 ? 0 : p > s->max ? s->max : p;
}
static bool sc_tick(scroller_t *s, uint32_t now) { /* true — позиція змінилась */
    int before = sc_pos(s);
    if (s->drag) {
        float dt = s->dt_ms ? (now - s->dt_ms) / 1000.0f : 0.016f;
        s->dt_ms = now;
        if (dt > 0.05f) dt = 0.05f;
        if (now - s->last_move > 60) s->dvel = 0; else s->dvel *= powf(0.22f, dt); /* палець стоїть — і список стає */
        s->pos += s->dvel * dt + (s->target - s->pos) * 9.0f * dt;
        if (s->pos - s->target > 0.5f) s->pos = s->target + 0.5f;     /* обганяти палець не даємо */
        if (s->pos - s->target < -14.0f) s->pos = s->target - 14.0f;  /* відставати — трохи */
    } else if (s->fling) {
        float dt = s->fling_ms ? (now - s->fling_ms) / 1000.0f : 0.016f;
        s->fling_ms = now;
        if (dt > 0.05f) dt = 0.05f;
        s->pos += s->vel * dt;
        s->vel *= powf(0.06f, dt);                  /* тертя */
        if (s->pos < 0) {s->pos += (0 - s->pos) * (dt * 14); s->vel *= 0.7f;}
        if (s->pos > s->max) {s->pos += (s->max - s->pos) * (dt * 14); s->vel *= 0.7f;}
        if (fabsf(s->vel) < 15 && s->pos >= -0.5f && s->pos <= s->max + 0.5f) {
            s->fling = false; s->vel = 0;
            if (s->pos < 0) s->pos = 0;
            if (s->pos > s->max) s->pos = s->max;
        }
    }
    return sc_pos(s) != before;
}
static bool sc_busy(const scroller_t *s) { return s->drag || s->fling; }
/* смуга прокрутки праворуч у полі вмісту */
static void scrollbar(uint16_t *b, int h, int y0, int total, int pos) {
    if (total <= CONTENT_H) return;
    int th = CONTENT_H * CONTENT_H / total;
    if (th < 16) th = 16;
    int ty = (int)((long)pos * (CONTENT_H - th) / (total - CONTENT_H));
    if (ty < 0) ty = 0;
    if (ty > CONTENT_H - th) ty = CONTENT_H - th;
    for (int yy = 0; yy < h; yy++) {
        int y = y0 + yy;
        uint16_t c = y >= ty && y < ty + th ? C_DIM : cp_rgb(30, 34, 50);
        b[yy * W + W - 3] = c; b[yy * W + W - 2] = c;
    }
}

/* ---------- нижній ряд: значок і підпис ---------- */
static const cp_button_t info_buttons[NBOTTOM] = {{NULL, K_BACK, NULL}, {NULL, K_PGUP, NULL}, {NULL, K_PGDN, NULL}, {NULL, 0, NULL}, {NULL, 0, NULL}};
static int key_icon(int k) {
    switch (k) {
    case K_HOME: return SI_HOME; case K_MORE: return SI_MORE; case K_BACK: case K_UPNAV: case K_NAVBACK: return SI_BACK;
    case CP_KEY_LMODEPICK: return SI_WAVE; case K_EXT_TYPEPICK: return SI_CHIP;
    case K_CV_PREV: return SI_LEFT; case K_CV_NEXT: return SI_RIGHT; case K_CV_DEL: return SI_TRASH; case K_CV_FULL: return SI_EXPAND;
    case K_CV_PAIR: return strstr(card_page_sel_name(), ".CS8") ? SI_INFO : SI_SPEC;
    case K_DEV_FOLLOW: return SI_TARGET; case K_DEV_MARK: return SI_CHECK; case K_DEV_TONE: return SI_NOTE; case K_DEV_CLEAR: return SI_RESET;
    case ',': return SI_LEFT; case '/': return SI_RIGHT; case 'l': return SI_SPEAKER; case 'x': case 'v': return SI_TRASH;
    case ' ': return cfg.page == PAGE_PANO && pano_paused() ? SI_RIGHT : SI_PAUSE; /* «Далі» — ▶ */ case 'S': return SI_SPEC; case 'w': return SI_WIFI; case 'I': return SI_BOLT;
    case 'R': case 'G': case 'c': case 'Q': return SI_RESET; case 'C': return SI_BARS; case 'H': return SI_TARGET; case 'L': return SI_LOCK;
    case 'n': return SI_NOTE; case 'N': return SI_CHIP; case 'P': return SI_CHECK; case 'A': case 'j': return SI_RADAR;
    case K_UP: case K_PGUP: return SI_UP; case K_DOWN: case K_PGDN: return SI_DOWN; case K_HELP: case K_INFO: return SI_INFO;
    case 'E': return SI_GEAR; case 'm': case 'M': return SI_WAVE; /* «Режим» декодера — зі значком, як усі кнопки */ case K_FREQ: return SI_KEYPAD;
    default: return -1;
    }
}
static const char *key_label(int k) {
    switch (k) {
    case K_BACK: return T(S_B_BACK); case K_PGUP: return T(S_B_UP); case K_PGDN: return T(S_B_DOWN);
    default: return NULL;
    }
}
static const cp_button_t *bar(int i) { /* кнопка i з урахуванням опису й аркуша поверх сторінки */
    static cp_button_t back = {NULL, K_BACK, NULL};
    if (info_open && i == 3 && u2 && u2->info_act) {u2->act_btn = (cp_button_t){u2->info_act_label, u2->info_act, NULL}; return &u2->act_btn;}
    if (info_open && i == 4 && u2 && u2->info_act2) {u2->act_btn2 = (cp_button_t){u2->info_act2_label, u2->info_act2, NULL}; return &u2->act_btn2;}
    if (info_open) return &info_buttons[i];
    if (sheet_open && i == 0) return &back;
    return &bottom[i];
}
static void draw_button(int i) {
    const cp_button_t *bt = bar(i);
    int k = bt->key;
    const char *l = bt->label ? bt->label : key_label(k);
    if (!l) l = "";
    if (k == K_PGUP || k == K_PGDN) l = "";
    bool en = k != 0;
    uint16_t bg = i == pressed_btn ? C_BTN_ON : en ? C_BTN : C_BAR, fg = en ? C_TEXT : C_DIM;
    uint16_t *b = cp_lcd_strip();
    for (int y = 0; y < BOTTOM_H; y++)
        for (int x = 0; x < BTN_W; x++) b[y * BTN_W + x] = (y == 0 || y == BOTTOM_H - 1 || x == 0 || x == BTN_W - 1) ? C_BTN_EDGE : bg;
    int ic = en ? key_icon(k) : -1;
    if (ic >= 0) {
        icon_small(ic, b, BTN_W, BOTTOM_H, BTN_W / 2, l[0] ? 13 : 20, k == K_HOME || k == K_BACK || k == K_UPNAV || k == K_NAVBACK ? C_YEL : fg, bg);
        if (l[0]) {const cfont_t *f = &f12; cp_text(b, BTN_W, BOTTOM_H, (BTN_W - cp_text_w(l, f)) / 2, 24, l, fg, f);} /* хвости літер не на рамці */
    } else if (l[0]) {
        const cfont_t *f = cp_text_w(l, &f16) <= BTN_W - 6 ? &f16 : &f12;
        cp_text(b, BTN_W, BOTTOM_H, (BTN_W - cp_text_w(l, f)) / 2, (BOTTOM_H - f->h) / 2, l, fg, f);
    }
    cp_lcd_blit(i * BTN_W, BOTTOM_Y, BTN_W, BOTTOM_H, b);
}
static void draw_bottom_bar(void) {
    if (page_fullscreen()) return;
    for (int i = 0; i < NBOTTOM; i++) draw_button(i);
}
static int hit_bottom(int x, int y) {
    if (page_fullscreen() || y < BOTTOM_Y) return -1;
    int i = x / BTN_W;
    if (i >= NBOTTOM) return -1;
    return bar(i)->key ? i : -1;
}

/* Рядки списку: перемикач так/ні праворуч; повзунок і перемикач варіантів (усі видно, вибраний підсвічено) — у вищих
 * рядках CROW_H: назва й значення згори, керування під ними. (Зауваження користувача: «−/+» не показували, на що змінилось
 * і які є варіанти.) */
#define SW_X 270     /* перемикач так/ні: x 270..309 */
#define CROW_H 58    /* рядок із повзунком чи перемикачем варіантів */
#define CTL_X0 10    /* керування — від x 10 до W−14 */
#define CTL_X1 (W - 14)
#define SEG_Y 25     /* перемикач варіантів: від верху рядка, висота SEG_H */
#define SEG_H 28
#define SLD_Y 40     /* середина смужки повзунка від верху рядка */
#define C_ON cp_rgb(34, 168, 100)     /* увімкнено / вибрано / заповнено */
#define C_TRACK cp_rgb(40, 47, 76)    /* доріжка перемикача й повзунка */
#define C_KNOB cp_rgb(245, 248, 255)  /* кругляш */
#define C_ACT cp_rgb(110, 200, 255)   /* рядок-дія (виконується тут же, аркуш лишається) */
/* Змішати два кольори буфера (RGB565 з переставленими байтами, як дає sv_rgb): a — частка fg, 0..32. */
static uint16_t px_mix(uint16_t fg, uint16_t bg, int a) {
    if (a >= 32) return fg;
    if (a <= 0) return bg;
    uint32_t f = (uint16_t)((fg >> 8) | (fg << 8)), g = (uint16_t)((bg >> 8) | (bg << 8));
    uint32_t rb = (((f & 0xF81Fu) * (uint32_t)a + (g & 0xF81Fu) * (uint32_t)(32 - a)) >> 5) & 0xF81Fu;
    uint32_t gg = (((f & 0x07E0u) * (uint32_t)a + (g & 0x07E0u) * (uint32_t)(32 - a)) >> 5) & 0x07E0u;
    uint16_t c = (uint16_t)(rb | gg);
    return (uint16_t)((c >> 8) | (c << 8));
}
/* Скруглений прямокутник зі згладженими краями в смугу b (ширина W, висота h): x, top — лівий верхній кут відносно смуги,
 * r — радіус кутів (r = hh/2 — «таблетка», w = hh = 2r — коло). Краї змішуються з тим, що вже намальовано під ними
 * (зауваження користувача 19.10: перемикачі квадратні, некрасиві). */
static void rrect(uint16_t *b, int h, int x, int top, int w, int hh, int r, uint16_t c) {
    float ix0 = x + r, ix1 = x + w - r, iy0 = top + r, iy1 = top + hh - r;
    for (int yy = top < 0 ? 0 : top; yy < h && yy < top + hh; yy++) {
        float py = yy + 0.5f, dy = py < iy0 ? iy0 - py : py > iy1 ? py - iy1 : 0;
        for (int xx = x < 0 ? 0 : x; xx < W && xx < x + w; xx++) {
            float px = xx + 0.5f, dx = px < ix0 ? ix0 - px : px > ix1 ? px - ix1 : 0;
            float d = dx > 0 && dy > 0 ? sqrtf(dx * dx + dy * dy) : dx + dy;
            int a = (int)((r + 0.5f - d) * 32);
            if (a > 0) b[yy * W + xx] = px_mix(c, b[yy * W + xx], a);
        }
    }
}
/* так/ні: «таблетка» 40×22, кругляш праворуч і зелена — увімкнено (top — верх рядка відносно смуги) */
static void toggle_sw(uint16_t *b, int h, int top, bool on) {
    rrect(b, h, SW_X, top + 9, 40, 22, 11, on ? C_ON : cp_rgb(62, 68, 96));
    rrect(b, h, on ? SW_X + 20 : SW_X + 2, top + 11, 18, 18, 9, C_KNOB);
}
/* Список рядків по 40 px: назва і сіре пояснення під нею (аркуш «Ще…», налаштування, довідка).
 * kinds/aux — вигляд правого краю рядка (RK_*), для налаштувань; NULL — «▶» у кожного активного рядка. */
/* смужки сили сигналу мережі 0..4 праворуч у рядку */
static void signal_bars(uint16_t *b, int h, int top, int bars) {
    uint16_t on = bars >= 3 ? C_GREEN : bars == 2 ? C_YEL : C_RED, off = cp_rgb(50, 56, 80);
    for (int k = 0; k < 4; k++) {
        int bh = 6 + k * 4, x = 280 + k * 8;
        for (int yy = 0; yy < h; yy++) {
            int ly = yy - top; /* 0..39 у рядку */
            if (ly < 29 - bh || ly >= 29) continue;
            for (int xx = 0; xx < 5; xx++) b[yy * W + x + xx] = k < bars ? on : off;
        }
    }
}
/* ---------- повзунки й перемикачі варіантів: що міняють (CTL_*), скільки варіантів, підписи ---------- */
static void apply_filter(void);
static void changed(void);
static void bottom_layout(void);
static void restart_view(void);
static void say(const char *s);
static int ext_band_count(void) { const ext_band_t *b; return ext_bands(ext_page_type(), &b); }
static int ctl_count(int id) {
    switch (id) {
    case CTL_BRIGHT: return 10;                        /* 10..100 % крок 10 */
    case CTL_VOLUME: return 21;                        /* 0..100 % крок 5 */
    case CTL_LANG: case CTL_GAINMODE: return 2;
    case CTL_BATSAVE: return 5;
    case CTL_GAINLVL: return (int)sdr_local_gain_max() + 1;
    case CTL_FILTER: case CTL_SPAN: return 3;
    case CTL_AVG: return 4;
    case CTL_STEP: return NSTEPS;
    case CTL_EXTTYPE: return EXT_COUNT;
    case CTL_EXTBAND: return ext_band_count();
    case CTL_EXTPRESET: return ext_lora_preset_count();
    default: return cp_listen_ctl_count(id);
    }
}
static int ctl_get(int id) {
    switch (id) {
    case CTL_BRIGHT: {int v = (cfg.bright + 5) / 10 - 1; return v < 0 ? 0 : v > 9 ? 9 : v;}
    case CTL_VOLUME: return (cfg.volume + 2) / 5 > 20 ? 20 : (cfg.volume + 2) / 5;
    case CTL_LANG: return cfg.lang & 1;
    case CTL_BATSAVE: return cfg.bat_save < 5 ? cfg.bat_save : 0;
    case CTL_GAINMODE: return cfg.gain >= 0;
    case CTL_GAINLVL: return cfg.gain >= 0 ? cfg.gain : (int)sdr_local_gain_max() / 2;
    case CTL_FILTER: return cfg.filter < 3 ? cfg.filter : 0;
    case CTL_AVG: return cfg.avg & 3;
    case CTL_STEP: return cfg.step;
    case CTL_SPAN: return cfg.span;
    case CTL_EXTTYPE: return ext_page_type();
    case CTL_EXTBAND: return ext_page_band();
    case CTL_EXTPRESET: return ext_lora_preset_cur();
    default: return cp_listen_ctl_get(id);
    }
}
static bool ctl_enabled(int id) { return id != CTL_GAINLVL || cfg.gain >= 0; } /* рівень — лише коли підсилення «вручну» */
static void ctl_set(int id, int v) {
    if (v < 0 || v >= ctl_count(id) || !ctl_enabled(id)) return;
    switch (id) {
    case CTL_BRIGHT: cfg.bright = (uint8_t)((v + 1) * 10); cp_lcd_backlight(cfg.bright); break;
    case CTL_VOLUME: cfg.volume = (uint8_t)(v * 5); cp_audio_volume(cfg.volume); break;
    case CTL_LANG: if ((cfg.lang & 1) != v) {cfg.lang = (uint8_t)v; ui_lang = v; bottom_layout(); restart_view();} break;
    case CTL_BATSAVE: cfg.bat_save = (uint8_t)v; break;
    case CTL_GAINMODE: if ((cfg.gain >= 0) != v) {cfg.gain = v ? (int8_t)(sdr_local_gain_max() / 2) : -1; sdr_local_set_gain(cfg.gain);} break;
    case CTL_GAINLVL: cfg.gain = (int8_t)v; sdr_local_set_gain(cfg.gain); break;
    case CTL_FILTER: cfg.filter = (uint8_t)v; apply_filter(); break;
    case CTL_AVG: cfg.avg = (uint8_t)v; break;
    case CTL_STEP: cfg.step = (uint8_t)v; bottom_layout(); full_redraw = true; break; /* підписи кнопок ◀ ▶ */
    case CTL_SPAN:
        if (cfg.span == v) return;
        cfg.span = (uint8_t)v; dirty_axis = true; apply_filter();
        for (int x = 0; x < NBINS; x++) {spec[x] = NAN; peak[x] = NAN;}
        break;
    case CTL_EXTTYPE: ext_page_set_type(v); return;     /* зберігає сама сторінка модулів */
    case CTL_EXTBAND: ext_page_set_band(v); return;
    case CTL_EXTPRESET: ext_page_set_preset(v); return;
    default: cp_listen_ctl_set(id, v); return;         /* стан слухання — у listen.c */
    }
    changed();
}
/* підпис варіанта (перемикач) чи значення в положенні i (повзунок) */
static const char *ctl_text(int id, int i, char *buf, int n) {
    static const unsigned bat_sec[5] = {0, 10, 15, 30, 60};
    static const str_id_t avg_s[4] = {S_OPT_OFF, S_OPT_AVG_LIGHT, S_OPT_AVG_MED, S_OPT_AVG_HEAVY};
    buf[0] = 0;
    switch (id) {
    case CTL_BRIGHT: snprintf(buf, n, "%d %%", (i + 1) * 10); break;
    case CTL_VOLUME: if (i) snprintf(buf, n, "%d %%", i * 5); else snprintf(buf, n, "%s", T(S_OPT_OFF)); break;
    case CTL_LANG: snprintf(buf, n, "%s", i ? "English" : "Українська"); break;
    case CTL_BATSAVE: if (i > 0 && i < 5) snprintf(buf, n, "%u %s", bat_sec[i], T(S_U_SEC)); else snprintf(buf, n, "%s", T(S_OPT_OFF)); break;
    case CTL_GAINMODE: snprintf(buf, n, "%s", T(i ? S_OPT_MANUAL : S_OPT_AUTO)); break;
    case CTL_GAINLVL: if (cfg.gain < 0) snprintf(buf, n, "%s", T(S_AGC)); else snprintf(buf, n, "%d / %u", i, (unsigned)sdr_local_gain_max()); break;
    case CTL_FILTER: snprintf(buf, n, "%s", T(i == 2 ? S_OPT_NARROW20 : i == 1 ? S_OPT_WIDE : S_OPT_AUTO)); break;
    case CTL_AVG: snprintf(buf, n, "%s", T(avg_s[i & 3])); break;
    case CTL_STEP: if (i >= 0 && i < NSTEPS) snprintf(buf, n, "%u", steps[i]); break;
    case CTL_SPAN: if (i >= 0 && i < 3) snprintf(buf, n, "%u", spans[i].msps); break;
    case CTL_EXTTYPE: snprintf(buf, n, "%s", ext_name(i)); break;
    case CTL_EXTBAND: {const ext_band_t *b; int nb = ext_bands(ext_page_type(), &b); if (i >= 0 && i < nb) snprintf(buf, n, b[i].name, T(S_MHZ), T(S_MHZ));} break;
    case CTL_EXTPRESET: {const char *s = ext_lora_preset_label(i, ext_page_type() == EXT_SX128X); if (s) snprintf(buf, n, "%s", s);} break;
    default: return cp_listen_ctl_text(id, i, buf, n);
    }
    return buf;
}
/* Рядок керування: назва (і значення повзунка) згори, під ними — сегменти з усіма варіантами або смужка з кругляшем. */
static void ctl_draw(uint16_t *b, int h, int top, int y0, int id, int kind, const char *title) {
    char v[64], t[96];
    int n = ctl_count(id), cur = ctl_get(id);
    bool on = ctl_enabled(id);
    if (n < 1) n = 1;
    int t0 = top - y0; /* верх рядка відносно смуги */
    if (kind == RK_SLIDER) {
        ctl_text(id, cur, v, sizeof(v));
        int vw = cp_text_w(v, &f20b);
        snprintf(t, sizeof(t), "%s", title); fit_text(t, sizeof(t), CTL_X1 - CTL_X0 - vw - 10, &f20b);
        cp_text(b, W, h, CTL_X0, t0 + 2, t, on ? C_TEXT : C_DIM, &f20b);
        cp_text(b, W, h, CTL_X1 - vw, t0 + 2, v, on ? C_GREEN : C_DIM, &f20b);
        /* доріжка «таблеткою», заповнена частина — зеленим, кругляш зі згладженими краями й темним обідком */
        int x0 = CTL_X0 + 10, x1 = CTL_X1 - 10, kx = n > 1 ? x0 + (x1 - x0) * cur / (n - 1) : x0, cy = t0 + SLD_Y;
        rrect(b, h, x0 - 3, cy - 3, x1 - x0 + 6, 6, 3, C_TRACK);
        if (kx > x0) rrect(b, h, x0 - 3, cy - 3, kx - x0 + 6, 6, 3, on ? C_ON : cp_rgb(80, 86, 110));
        rrect(b, h, kx - 11, cy - 11, 22, 22, 11, cp_rgb(12, 15, 28));
        rrect(b, h, kx - 10, cy - 10, 20, 20, 10, on ? C_KNOB : C_DIM);
        return;
    }
    /* перемикач варіантів: доріжка-«таблетка», вибраний варіант — зелена «таблетка» всередині, між невибраними — тонкі риски */
    snprintf(t, sizeof(t), "%s", title); fit_text(t, sizeof(t), CTL_X1 - CTL_X0, &f20b);
    cp_text(b, W, h, CTL_X0, t0 + 2, t, on ? C_TEXT : C_DIM, &f20b);
    int sy = t0 + SEG_Y, sw = (CTL_X1 - CTL_X0) / n;
    rrect(b, h, CTL_X0, sy, sw * n, SEG_H, SEG_H / 2, C_TRACK);
    for (int s = 0; s < n; s++) {
        int sx = CTL_X0 + s * sw;
        bool sel = s == cur;
        if (sel) rrect(b, h, sx + 2, sy + 2, sw - 4, SEG_H - 4, (SEG_H - 4) / 2, on ? C_ON : cp_rgb(80, 86, 110));
        else if (s > 0 && s - 1 != cur)
            for (int yy = 0; yy < h; yy++) if (yy >= sy + 7 && yy < sy + SEG_H - 7) b[yy * W + sx] = cp_rgb(66, 74, 106);
        ctl_text(id, s, v, sizeof(v));
        const cfont_t *f = cp_text_w(v, &f20b) <= sw - 10 ? &f20b : cp_text_w(v, &f16) <= sw - 8 ? &f16 : &f12;
        fit_text(v, sizeof(v), sw - 8, f);
        cp_text(b, W, h, sx + (sw - cp_text_w(v, f)) / 2, sy + (SEG_H - f->h) / 2, v, sel ? C_KNOB : on ? cp_rgb(195, 205, 230) : C_DIM, f);
    }
}
static int row_h(int kind) { return kind == RK_SEG || kind == RK_SLIDER ? CROW_H : ROW_H; }
static int list_total_h(int n, const uint8_t *kinds) {
    int t = 0;
    for (int i = 0; i < n; i++) t += kinds ? row_h(kinds[i]) : ROW_H;
    return t;
}
/* area — висота поля списку: CONTENT_H, або LISTAREA_H, коли під списком потрібен рядок підказки. Висота рядка — за виглядом. */
static void draw_list_a(const cp_button_t *rows, int n, int scroll, const uint8_t *kinds, const uint8_t *aux, int area) {
    uint16_t *b = cp_lcd_strip();
    char t[192]; /* сірі пояснення — до ~90 символів кирилицею (по 2 байти): у 72 байти різались посеред літери */
    int total = list_total_h(n, kinds);
    for (int y0 = 0; y0 < area; y0 += STRIP) {
        int h = area - y0 < STRIP ? area - y0 : STRIP;
        cp_fill(b, W, h, C_BG);
        int top = -scroll; /* відносно вмісту */
        for (int i = 0; i < n; top += kinds ? row_h(kinds[i]) : ROW_H, i++) {
            bool en = rows[i].key && rows[i].key != K_NOP;
            int kind = kinds ? kinds[i] : en ? RK_NAV : RK_INFO, rh = row_h(kind);
            if (top >= y0 + h || top + rh <= y0) continue;
            uint16_t rbg = (i & 1) ? C_ROW_B : C_ROW_A;
            for (int yy = 0; yy < h; yy++) {
                int y = y0 + yy;
                if (y < top || y >= top + rh) continue;
                uint16_t c = y == top + rh - 1 ? C_BTN_EDGE : rbg;
                for (int x = 0; x < W - 4; x++) b[yy * W + x] = c;
            }
            if (kind == RK_SEG || kind == RK_SLIDER) {ctl_draw(b, h, top, y0, aux ? aux[i] : 0, kind, rows[i].label); continue;}
            int tx = 10, room = kind == RK_TOGGLE ? SW_X - 6 - tx : kind == RK_SIGNAL ? 276 - 6 - tx : kind == RK_ACT ? W - 12 - tx : W - 24 - tx;
            if (rows[i].key == K_INFO) {icon_small(SI_INFO, b, W, h, 16, top + 13 - y0, C_YEL, rbg); tx = 32; room -= 22;}
            else if (rows[i].key == K_HOME) {icon_small(SI_HOME, b, W, h, 16, top + 13 - y0, C_YEL, rbg); tx = 32; room -= 22;} /* «Головне меню» */
            /* варіант списку вибору: без ▶ (це не перехід), вибраний — з галочкою й зеленим */
            bool pick = (rows[i].key >= K_PICK_MODE && rows[i].key < K_PICK_GEN + LIST_MAX && rows[i].key != CP_KEY_CTL)
                        || (rows[i].key >= K_PRESET && rows[i].key < K_PRESET + 32);
            bool chosen = pick && rows[i].label && (!strncmp(rows[i].label, "\xE2\x9C\x93", 3) || rows[i].label[0] == '*');
            const cfont_t *rf = cp_text_w(rows[i].label, &f20b) <= room ? &f20b : &f16b; /* великий шрифт, якщо напис влазить; довгий — болд-16 */
            snprintf(t, sizeof(t), "%s", rows[i].label); fit_text(t, sizeof(t), room, rf);
            cp_text(b, W, h, tx, top + (rows[i].hint ? 3 : 11) - y0, t,
                    en ? (rows[i].key == K_INFO || rows[i].key == K_HOME ? C_YEL : kind == RK_ACT ? C_ACT : chosen ? C_GREEN : C_TEXT) : C_DIM, rf);
            if (rows[i].hint) {snprintf(t, sizeof(t), "%s", rows[i].hint); fit_text(t, sizeof(t), room, &f12); cp_text(b, W, h, tx, top + 26 - y0, t, C_DIM, &f12);}
            if (kind == RK_TOGGLE) toggle_sw(b, h, top - y0, rows[i].key == CP_KEY_CTL && aux ? ctl_get(aux[i]) != 0 : aux && aux[i]);
            else if (kind == RK_SIGNAL) signal_bars(b, h, top - y0, aux ? aux[i] : 0);
            else if (kind == RK_NAV && en && !pick) cp_text(b, W, h, W - 22, top + 10 - y0, sym(&f20b, 0x25B6, "▶", ">"), C_DIM, &f20b);
        }
        scrollbar(b, h, y0, total, scroll);
        cp_lcd_blit(0, CONTENT_Y + y0, W, h, b);
    }
}
static void draw_list_k(const cp_button_t *rows, int n, int scroll, const uint8_t *kinds, const uint8_t *aux) { draw_list_a(rows, n, scroll, kinds, aux, CONTENT_H); }
static void draw_list(const cp_button_t *rows, int n, int scroll) { draw_list_k(rows, n, scroll, NULL, NULL); }
/* рядок під дотиком (y — на екрані) і відступ дотику від верху рядка (ry) */
static int list_hit_k(int n, const uint8_t *kinds, int scroll, int y, int area, int *ry) {
    if (y < CONTENT_Y || y >= CONTENT_Y + area) return -1;
    int yy = y - CONTENT_Y + scroll, t = 0;
    for (int i = 0; i < n; i++) {
        int rh = kinds ? row_h(kinds[i]) : ROW_H;
        if (yy >= t && yy < t + rh) {if (ry) *ry = yy - t; return i;}
        t += rh;
    }
    return -1;
}
static int list_hit_a(int n, int scroll, int y, int area) { return list_hit_k(n, NULL, scroll, y, area, NULL); }
static int list_hit(int n, int scroll, int y) { return list_hit_k(n, NULL, scroll, y, CONTENT_H, NULL); }
/* Дотик у рядку керування: варіант під пальцем чи положення на смужці повзунка; true — значення змінилось. */
static bool ctl_touch(int id, int kind, int x, int ry) {
    int n = ctl_count(id), v;
    if (!ctl_enabled(id) || n < 1) return false;
    if (kind == RK_SEG) {
        if (ry < SEG_Y - 6) return false; /* дотик до назви — нічого не міняє */
        v = (x - CTL_X0) / ((CTL_X1 - CTL_X0) / n);
    } else {
        if (ry < 18) return false;
        int x0 = CTL_X0 + 10, x1 = CTL_X1 - 10;
        v = n > 1 ? (int)lroundf((float)(x - x0) * (n - 1) / (x1 - x0)) : 0;
    }
    v = v < 0 ? 0 : v >= n ? n - 1 : v;
    if (v == ctl_get(id)) return false;
    ctl_set(id, v);
    return true;
}
static void sheet_set_k(const cp_button_t *rows, int n, const uint8_t *kinds, const uint8_t *aux) {
    sheet_rows = rows; nsheet = n;
    if (u2) {u2->sheet_kinds = kinds; u2->sheet_aux = aux;}
}
static void sheet_set(const cp_button_t *rows, int n) { sheet_set_k(rows, n, NULL, NULL); }
static void draw_sheet(void) { draw_list_a(sheet_rows, nsheet, sc_pos(&sheet_sc), u2 ? u2->sheet_kinds : NULL, u2 ? u2->sheet_aux : NULL, CONTENT_H); }
static void sheet_show_at(int pos) { /* pos — прокрутка (повернення в «Ще…» туди ж, де був) */
    sheet_open = true; if (u2) u2->sheet_more = 0;
    sc_reset(&sheet_sc, list_total_h(nsheet, u2 ? u2->sheet_kinds : NULL) - CONTENT_H);
    if (pos > 0) sheet_sc.pos = (float)(pos < sheet_sc.max ? pos : sheet_sc.max);
    draw_sheet(); draw_bottom_bar();
}
static void sheet_show(void) { sheet_show_at(0); }
static void sheet_hide(void) { sheet_open = false; if (u2) {u2->sheet_title = NULL; u2->sheet_more = 0;} restart_view(); }

/* ---------- опис розділу простими словами ---------- */
#define INFO_COLS ((W - 12) / 8) /* символів f16 у рядку */
static void wrap_text(const char *s) {
    ntl = 0;
    const char *p = s;
    int para = 0;
    while (*p && ntl < TL_MAX) {
        const char *e = strchr(p, '\n');
        if (!e) e = p + strlen(p);
        if (e == p) {tl[ntl++] = (tline_t){(uint16_t)(p - s), 0, 0, 0}; p = e + 1; para++; continue;}
        bool bullet = !strncmp(p, "•", strlen("•"));
        int indent = 0;
        const char *q = p;
        while (q < e && ntl < TL_MAX) {
            int cap = INFO_COLS - indent, n = 0;
            const char *r = q, *last_sp = NULL;
            while (r < e && n < cap) {if (*r == ' ') last_sp = r; utf8_next(&r); n++;}
            const char *cut = r >= e ? e : (last_sp && last_sp > q) ? last_sp : r;
            tl[ntl++] = (tline_t){(uint16_t)(q - s), (uint8_t)(cut - q), (uint8_t)indent, (uint8_t)(para == 0)};
            q = cut;
            while (q < e && *q == ' ') q++;
            if (bullet) indent = 2;
        }
        p = *e ? e + 1 : e;
    }
}
static int info_total(void) { return ntl * INFO_LH + 8; }
static void draw_info(void) {
    const char *txt = info_id >= 0 ? TX((text_id_t)info_id) : u2->dyn_text; /* −1 — зібране на льоту (картка мережі) */
    int pos = sc_pos(&info_sc);
    uint16_t *b = cp_lcd_strip();
    char tmp[200];
    for (int y0 = 0; y0 < CONTENT_H; y0 += STRIP) {
        int h = CONTENT_H - y0 < STRIP ? CONTENT_H - y0 : STRIP;
        cp_fill(b, W, h, C_BG);
        int first = (pos + y0 - 4) / INFO_LH - 1, last = (pos + y0 + h) / INFO_LH + 1;
        if (first < 0) first = 0;
        for (int i = first; i <= last && i < ntl; i++) {
            if (!tl[i].len) continue;
            int n = tl[i].len < sizeof(tmp) - 1 ? tl[i].len : (int)sizeof(tmp) - 1;
            memcpy(tmp, txt + tl[i].off, n); tmp[n] = 0;
            cp_text(b, W, h, 6 + tl[i].indent * 8, 4 + i * INFO_LH - pos - y0, tmp, tl[i].style ? C_YEL : C_TEXT, tl[i].style ? &f16b : &f16);
        }
        scrollbar(b, h, y0, info_total(), pos);
        cp_lcd_blit(0, CONTENT_Y + y0, W, h, b);
    }
}
static void draw_status(bool host);
static void info_show(int id) {
    if (!tl || id < 0 || id >= TX_COUNT) return;
    sheet_open = false; kp_active = false;
    info_id = id; info_open = true; note = NULL;
    if (u2) u2->info_act = u2->info_act2 = 0;
    wrap_text(TX((text_id_t)id));
    sc_reset(&info_sc, info_total() - CONTENT_H);
    status_line[0] = 0; draw_status(false);
    draw_info(); draw_bottom_bar();
}
/* Пояснення, зібране на льоту (текст — уже в u2->dyn_text): заголовок у шапці й до двох кнопок дії в нижньому ряду
 * (act — четверта кнопка, act2 — п'ята; 0 — немає). */
static void info_show_dyn2(const char *title, int act, const char *act_label, int act2, const char *act2_label) {
    if (!tl || !u2) return;
    sheet_open = false; kp_active = false;
    info_id = -1; info_open = true; note = NULL;
    snprintf(u2->dyn_title, sizeof(u2->dyn_title), "%s", title);
    u2->info_act = act; u2->info_act_label = act_label; u2->info_act2 = act2; u2->info_act2_label = act2_label;
    wrap_text(u2->dyn_text);
    sc_reset(&info_sc, info_total() - CONTENT_H);
    status_line[0] = 0; draw_status(false);
    draw_info(); draw_bottom_bar();
}
static void info_show_dyn(const char *title, int act, const char *act_label) { info_show_dyn2(title, act, act_label, 0, NULL); }
static void info_hide(void) { info_open = false; restart_view(); }
void cp_ui_info(int text_id) { info_show(text_id); }
static int page_text(void) {
    if (cp_listen_active()) return TX_LISTEN;
    switch (cfg.page) {
    case PAGE_SPEC: return TX_SPEC; case PAGE_PANO: return TX_PANO; case PAGE_CHAN: return TX_CHAN; case PAGE_INTERF: return TX_INTERF;
    case PAGE_HUNT: return TX_HUNT; case PAGE_EXT: return TX_EXT; case PAGE_SET: return TX_SET;
    case PAGE_DECODE: {int m = decode_page_mode(); return m == 4 ? TX_DEC_REMOTE : m == 2 ? TX_DEC_ZIG : m == 3 ? TX_DEC_LORA : TX_DEC_BLE;} /* пояснення поточного режиму */
    case PAGE_CAL: return TX_CAL; case PAGE_CARD: return TX_CARD;
    case PAGE_WIFI: return TX_WIFI; case PAGE_NETS: return TX_NETS; case PAGE_NETSIG: return TX_NETSIG; case PAGE_DEV: return TX_DEV; default: return TX_HELP;
    }
}

/* Головний екран: 9 плиток зі значками, що рухаються (анімація лише значків — дешево). */
static const struct { str_id_t label, sub; int page, icon, text; uint8_t r, g, b; } tiles[9] = {
    {S_TILE_SPEC, S_SUB_SPEC, PAGE_SPEC, ICON_SPEC, TX_SPEC, 60, 255, 120},
    {S_TILE_PANO, S_SUB_PANO, PAGE_PANO, ICON_PANO, TX_PANO, 80, 200, 255},
    {S_TILE_LISTEN, S_SUB_LISTEN, -1, ICON_LISTEN, TX_LISTEN, 255, 180, 60},
    {S_TILE_WIFI, S_SUB_WIFI, PAGE_WIFI, ICON_CHAN, TX_WIFI, 90, 170, 255}, /* мережі, канали, перешкоди — одним розділом */
    {S_TILE_HUNT, S_SUB_HUNT, PAGE_HUNT, ICON_HUNT, TX_HUNT, 255, 120, 200},
    {S_TILE_DECODE, S_SUB_DECODE, PAGE_DECODE, ICON_DECODE, TX_DECODE, 70, 140, 255},
    {S_TILE_EXT, S_SUB_EXT, PAGE_EXT, ICON_EXT, TX_EXT, 200, 160, 255},
    {S_TILE_SET, S_SUB_SET, PAGE_SET, ICON_SET, TX_SET, 200, 210, 230},
    {S_TILE_SMART, S_SUB_SMART, PAGE_DEV, ICON_SMART, TX_DEV, 120, 230, 160}, /* «Довідка» — жовтим «?» угорі й у налаштуваннях */
};
/* Головне меню — єдиний стиль із рештою (округлі «таблетки»): плитка — округла картка, значок статичний
 * (анімації лише там, де вони щось означають: натиск підсвічує картку). Малюється повноширинними смугами у тінь
 * кадру, тож на незмінному меню шина стоїть (cp_lcd_diff). */
#define TILE_GAP 3           /* проміжок між картками */
#define TILE_R 12            /* радіус заокруглення */
static void tile_xy(int i, int *x, int *y) { *x = 1 + (i % 3) * TILE_W; *y = CONTENT_Y + (i / 3) * TILE_H; }
/* Одна повноширинна смуга вмісту головного екрана у буфер b (висота h, від екранного y). */
/* Напис плитки по центру ширини cw, вертикальний центр у ycen. Великий шрифт (f20b),
   якщо влазить із відступом; інакше болд-16; найдовші назви — у два рядки. Так напис
   має поле з боків і не торкається країв картки (без дрібного підпису, що не читався). */
static void tile_label(uint16_t *bb, int Wd, int hh, int cx, int cw, int ycen, const char *label) {
    if (cp_text_w(label, &f20b) <= cw - 12) {
        cp_text(bb, Wd, hh, cx + (cw - cp_text_w(label, &f20b)) / 2, ycen - 10, label, C_TEXT, &f20b);
        return;
    }
    if (cp_text_w(label, &f16b) <= cw - 12) {
        cp_text(bb, Wd, hh, cx + (cw - cp_text_w(label, &f16b)) / 2, ycen - 8, label, C_TEXT, &f16b);
        return;
    }
    char a[48], bl[48];
    const char *sp = strrchr(label, ' ');
    if (sp && sp != label) {
        int n = (int)(sp - label); if (n > (int)sizeof(a) - 1) n = sizeof(a) - 1;
        memcpy(a, label, n); a[n] = 0; snprintf(bl, sizeof(bl), "%s", sp + 1);
    } else {
        const char *q = label; int len = (int)strlen(label);
        while ((int)(q - label) < len / 2) utf8_next(&q);
        int n = (int)(q - label); if (n > (int)sizeof(a) - 2) n = sizeof(a) - 2;
        memcpy(a, label, n); a[n] = '-'; a[n + 1] = 0; snprintf(bl, sizeof(bl), "%s", q); /* дефіс на переносі в середині слова */
    }
    cp_text(bb, Wd, hh, cx + (cw - cp_text_w(a, &f16b)) / 2, ycen - 15, a, C_TEXT, &f16b);  /* крок рядків 15 px — */
    cp_text(bb, Wd, hh, cx + (cw - cp_text_w(bl, &f16b)) / 2, ycen, bl, C_TEXT, &f16b);      /* обидва в межах картки */
}
static void home_strip(int y, int h, uint16_t *b) {
    cp_fill(b, W, h, C_BG);
    for (int i = 0; i < 9; i++) {
        int tx, ty; tile_xy(i, &tx, &ty);
        int cx = tx + TILE_GAP, cy = ty + TILE_GAP, cw = TILE_W - 1 - 2 * TILE_GAP, ch = TILE_H - 1 - 2 * TILE_GAP;
        if (cy >= y + h || cy + ch <= y) continue;                 /* картка не в цій смузі */
        bool pr = pressed_tile == i;
        rrect(b, h, cx, cy - y, cw, ch, TILE_R, pr ? C_BTN_EDGE2 : C_BTN_EDGE);        /* тонка рамка — відділити від тла, єдиний вид */
        rrect(b, h, cx + 2, cy - y + 2, cw - 4, ch - 4, TILE_R - 2, pr ? C_BTN_ON : C_TILE);
        const uint8_t rgb[3] = {tiles[i].r, tiles[i].g, tiles[i].b};
        char l[48];
        snprintf(l, sizeof(l), "%s", T(tiles[i].label));
        bool two = cp_text_w(l, &f16b) > cw - 12; /* назва у два рядки — значок вище, щоб не торкався тексту, а текст — рамки */
        icon_draw(tiles[i].icon, b, W, h, cx + cw / 2, ty + (two ? 18 : 24) - y, 0.0f, rgb); /* статичний значок (t=0) */
        tile_label(b, W, h, cx, cw, ty + (two ? 45 : 51) - y, l);
    }
}
static void draw_tiles(void) {
    uint16_t *b = cp_lcd_strip();
    for (int y = CONTENT_Y; y < H; y += STRIP) {int h = H - y < STRIP ? H - y : STRIP; home_strip(y, h, b); cp_lcd_blit(0, y, W, h, b);}
}
/* Перемалювати одну плитку (натиск/відпускання): лише смуги, які вона займає; дифф у cp_lcd_blit надішле тільки зміну. */
static void draw_tile(int i) {
    int tx, ty; tile_xy(i, &tx, &ty);
    uint16_t *b = cp_lcd_strip();
    int y0 = ty, y1 = ty + TILE_H - 1;
    y0 -= (y0 - CONTENT_Y) % STRIP;                                 /* на межу смуги */
    for (int y = y0; y < y1 && y < H; y += STRIP) {int h = H - y < STRIP ? H - y : STRIP; home_strip(y, h, b); cp_lcd_blit(0, y, W, h, b);}
}
static int hit_tile(int x, int y) {
    if (y < CONTENT_Y || x < 1) return -1;
    int c = (x - 1) / TILE_W, r = (y - CONTENT_Y) / TILE_H;
    return c > 2 || r > 2 ? -1 : r * 3 + c;
}

/* Клавіатура частоти: 4×4 великих клавіш під шапкою (вся висота), введення — в шапці. */
#define KP_KW 80
#define KP_KH 55
static const char *const kp_keys[16] = {"1", "2", "3", "<", "4", "5", "6", "C", "7", "8", "9", ".", "0", "OK", "", "X"};
static void draw_status(bool host);
static void draw_keypad(void) {
    for (int i = 0; i < 16; i++) {
        int r = i / 4, c = i % 4;
        if (i == 14) continue; /* «OK» на дві клітинки */
        int w = i == 13 ? KP_KW * 2 : KP_KW;
        const char *l = kp_keys[i];
        if (i == 3) l = T(S_B_DEL); else if (i == 7) l = T(S_B_CLR); else if (i == 15) l = T(S_B_CANCEL);
        const cfont_t *f = strlen(l) <= 2 ? &f20b : &f16;
        draw_box(c * KP_KW, CONTENT_Y + r * KP_KH, w, KP_KH, i == 13 ? cp_rgb(30, 90, 50) : i == 15 ? cp_rgb(90, 30, 40) : C_BTN, C_BTN_EDGE, l, f, C_TEXT, NULL, NULL, 0);
    }
}
static void kp_open(int target) { kp_active = true; kp_target = target; kp_buf[0] = 0; status_line[0] = 0; draw_status(false); draw_keypad(); }
static void kp_close(void) { kp_active = false; restart_view(); }
static void retune(unsigned mhz);
static void say(const char *s);
static void kp_tap(int x, int y) {
    int c = x / KP_KW, r = (y - CONTENT_Y) / KP_KH;
    if (y < CONTENT_Y || r > 3 || c > 3) return;
    int i = r * 4 + c;
    if (i == 14) i = 13;
    size_t n = strlen(kp_buf);
    if (i == 3) {if (n) kp_buf[n - 1] = 0;}
    else if (i == 7) kp_buf[0] = 0;
    else if (i == 15) {kp_close(); return;}
    else if (i == 13) {
        if (n) {
            if (kp_target == 1) { /* слухання: цифри й Enter у його чергу клавіш (режим «Частота») */
                cp_key_push('f');
                for (size_t k = 0; k < n; k++) cp_key_push(kp_buf[k]);
                cp_key_push(CP_KEY_ENTER);
            } else if (kp_target == 2 || kp_target == 3) { /* межі свіпу пультів: початок / кінець */
                float v = strtof(kp_buf, NULL);
                unsigned mhz = (unsigned)lroundf(v);
                if (mhz >= PANO_LO_MHZ && mhz <= PANO_HI_MHZ) {if (kp_target == 2) decode_page_set_sweep_lo((int)mhz); else decode_page_set_sweep_hi((int)mhz);}
                else {snprintf(note_buf, NOTE_N, "%u–%u %s", PANO_LO_MHZ, PANO_HI_MHZ, T(S_MHZ)); say(note_buf);}
            } else {
                float v = strtof(kp_buf, NULL);
                unsigned mhz = (unsigned)lroundf(v);
                if (mhz >= PANO_LO_MHZ && mhz <= PANO_HI_MHZ) retune(mhz);
                else {snprintf(note_buf, NOTE_N, "%u–%u %s", PANO_LO_MHZ, PANO_HI_MHZ, T(S_MHZ)); say(note_buf);}
            }
        }
        kp_close(); return;
    } else if (n < sizeof(kp_buf) - 1 && (kp_keys[i][0] != '.' || !strchr(kp_buf, '.'))) {kp_buf[n] = kp_keys[i][0]; kp_buf[n + 1] = 0;}
    status_line[0] = 0;
    draw_status(false);
}

/* ---------- вимірювання ---------- */
static float column_mhz(int px) {
    float bin = (float)px * NBINS / W;
    if (pano_hi) return (pano_lo + bin * (pano_hi - pano_lo) / NBINS) / 1000;
    return sv_bin_mhz(cfg.freq, cfg.span, bin);
}
static float px_of_mhz(float mhz) {
    float bin = pano_hi ? (mhz * 1000 - pano_lo) * NBINS / (pano_hi - pano_lo) : sv_mhz_bin(cfg.freq, cfg.span, mhz);
    return bin * W / NBINS;
}
static float view_mhz(void) { return sv_bin_mhz(cfg.freq, cfg.span, NBINS - 1) - sv_bin_mhz(cfg.freq, cfg.span, 0); }
/* Власна завада плати: непарні кратні 48 МГц (тактова USB) — замір 01.12 зайнятістю на Панорамі: 1968, 2064, 2256, 2352, 2448,
 * 2544 МГц стоять 96–100 % часу; на Спектрі маркер «пік» ловив 2447,8 МГц (48×51) замість справжнього сигналу. Після цього
 * він зачепився за 2440,06 — гармоніку кварцу 40 МГц (на Панорамі кратні 40 уже прибрано). Пік шукаємо поза ±1 МГц від
 * кратних 40 МГц і непарних кратних 48 МГц; на графіку й водоспаді вони лишаються як є. */
static bool own_spur(float mhz) { /* + парні кратні 48 (2016, 2688 — видно пультом на стовпцях 0,25 МГц, 01.12) */
    float u = mhz / 48.0f, v = mhz / 40.0f;
    return fabsf(u - roundf(u)) * 48.0f < 1.0f || fabsf(v - roundf(v)) * 40.0f < 1.0f;
}
static int strongest_bin(void) {
    int mx = -1;
    for (int x = 0; x < NBINS; x++) {
        float f = pano_hi ? (pano_lo + (float)x * (pano_hi - pano_lo) / NBINS) / 1000 : sv_bin_mhz(cfg.freq, cfg.span, (float)x);
        if (own_spur(f)) continue;
        if (mx < 0 || spec[x] > spec[mx]) mx = x;
    }
    return mx < 0 ? 0 : mx;
}
static int marker_bin(void) { return marker_px >= 0 ? PX2BIN(marker_px) : strongest_bin(); }

/* 10-й процентиль смуги: медіана потрапляє всередину сигналів, коли канали 1, 6 і 11 усі в ефірі. */
static float survey_floor(const float *db) {
    const int k = NBINS / 10;
    memcpy(scratch, db, NBINS * sizeof(float));
    for (int i = 0; i <= k; i++)
        for (int j = i + 1; j < NBINS; j++)
            if (scratch[j] < scratch[i]) {float t = scratch[i]; scratch[i] = scratch[j]; scratch[j] = t;}
    return scratch[k];
}
/* Зайнятість: середнє каналу проти медіани бінів того самого кадру (+6 дБ) — не залежить від сильної мережі поруч
 * (перевірено на хості 17.10: 10-й процентиль лежить на ~5 дБ нижче середнього шуму, «дно + 5» давало зайнятість навмання). */
static void survey(const float *db) {
    int64_t now = esp_timer_get_time();
    floor_db = survey_floor(db);
    memcpy(scratch, db, NBINS * sizeof(float));
    for (int i = 0; i <= NBINS / 2; i++) for (int j = i + 1; j < NBINS; j++) if (scratch[j] < scratch[i]) {float tt = scratch[i]; scratch[i] = scratch[j]; scratch[j] = tt;}
    const float med = scratch[NBINS / 2];
    if (survey_last) survey_us += now - survey_last < 200000 ? now - survey_last : 200000;
    survey_last = now;
    frames++;
    for (int c = 0; c < CHANNELS; c++) {
        float fc = 2412 + 5 * c;
        int a = (int)ceilf(sv_mhz_bin(BAND_MHZ, 0, fc - 8)), z = (int)floorf(sv_mhz_bin(BAND_MHZ, 0, fc + 8));
        if (a < 0) a = 0;
        if (z > NBINS - 1) z = NBINS - 1;
        float p = 0;
        for (int i = a; i <= z; i++) p += powf(10, db[i] / 10);
        float mean = 10 * log10f(p / (z - a + 1));
        bool busy = mean > med + 6;
        busy_frames[c] += busy;
        live[c] += ((float)busy - live[c]) * 0.05f;
    }
}
static void reset_survey(void) {
    frames = 0;
    survey_us = survey_last = 0;
    memset(busy_frames, 0, sizeof(busy_frames));
    memset(live, 0, sizeof(live));
}
static int best_channel(void) {
    static const int candidates[] = {1, 6, 11};
    int best = 1; float bestcost = 1e9f;
    for (int i = 0; i < 3; i++) {
        int c = candidates[i], k = 0;
        for (int j = 0; nnets > 0 && j < nnets; j++) if (nets[j].primary >= c - 2 && nets[j].primary <= c + 2) k++;
        float cost = (frames ? (float)busy_frames[c - 1] / frames : 0) + 0.15f * k;
        if (cost < bestcost) {bestcost = cost; best = c;}
    }
    return best;
}

static void hue(float t, uint8_t *r, uint8_t *g, uint8_t *b) {
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    if (t < 0.33f) {float f = t / 0.33f; *r = 0; *g = (uint8_t)(255 * f); *b = (uint8_t)(255 * (1 - f));}
    else if (t < 0.66f) {float f = (t - 0.33f) / 0.33f; *r = (uint8_t)(255 * f); *g = 255; *b = 0;}
    else {float f = (t - 0.66f) / 0.34f; *r = 255; *g = (uint8_t)(255 * (1 - f)); *b = 0;}
}

/* Один знімок → spec[] у дБFS на бін, плюс статистика зайнятості та шукача. */
static bool measure(void) {
    unsigned centre = cfg.page == PAGE_CHAN ? BAND_MHZ : cfg.freq;
    uint8_t span = cfg.page == PAGE_CHAN ? 0 : cfg.span;
    int64_t mt0 = esp_timer_get_time();
    sdr_local_tune(centre);
    const float *db = sv_measure(span, cfg.dc_fix);
    uint32_t md = (uint32_t)(esp_timer_get_time() - mt0);
    if (md > meas_max_us) meas_max_us = md;
    if (!db) return false;
    beat_phase++;
    static const float alpha[] = {1.0f, 0.5f, 0.3f, 0.15f};
    float a = alpha[cfg.avg & 3];
    for (int x = 0; x < NBINS; x++) {
        spec[x] = isfinite(spec[x]) && a < 1 ? spec[x] + a * (db[x] - spec[x]) : db[x];
        if (!cfg.peak_hold || !isfinite(peak[x]) || spec[x] > peak[x]) peak[x] = spec[x];
        else peak[x] -= 0.15f;
    }
    if (centre == BAND_MHZ && span == 0) survey(db);
    else floor_db = sv_floor(db, NBINS, scratch);
    top_bin = 0;
    for (int i = 1; i < NBINS; i++) if (db[i] > db[top_bin]) top_bin = i;
    top_db = db[top_bin];
    float lvl = top_db;
    if (lock_mhz > 0) {
        int c = (int)lroundf(sv_mhz_bin(centre, span, lock_mhz));
        lvl = -200;
        for (int i = c - 2; i <= c + 2; i++)
            if (i >= 0 && i < NBINS && db[i] > lvl) lvl = db[i];
    }
    level_db += (lvl - level_db) * 0.5f;
    level_peak = lvl > level_peak ? lvl : level_peak - 0.3f;
    if (hunt_hist && esp_timer_get_time() - hunt_last > 500000) {
        hunt_last = esp_timer_get_time();
        if (hunt_n < 60) hunt_hist[hunt_n++] = level_db;
        else {memmove(hunt_hist, hunt_hist + 1, 59 * sizeof(float)); hunt_hist[59] = level_db;}
    }
    uint8_t r, g, b;
    float snr = lvl - floor_db;
    hue((snr - 6) / 34, &r, &g, &b);
    unsigned bright = cfg.page == PAGE_HUNT ? 60 : snr < 6 ? 3 : 10;
    cp_led_set((uint8_t)(r * bright / 100), (uint8_t)(g * bright / 100), (uint8_t)(b * bright / 100));
    return true;
}
static void autoscale(void) { sv_autoscale(spec, NBINS, scratch, &cfg.ref_db, &cfg.range_db); }

/* ---------- шапка, рядок підказки ---------- */
static const char *page_title(void) {
    switch (cfg.page) {
    case PAGE_CHAN: return T(S_PAGE_CHAN);
    case PAGE_HUNT: return T(S_PAGE_HUNT);
    case PAGE_SET: return T(S_PAGE_SET);
    case PAGE_HELP: return T(S_PAGE_HELP);
    case PAGE_DECODE: return T(S_PAGE_DEC);
    case PAGE_EXT: return T(S_PAGE_EXT);
    case PAGE_CAL: return T(S_PAGE_CAL);
    case PAGE_PANO: return T(S_PAGE_PANO);
    case PAGE_INTERF: return T(S_PAGE_INTERF);
    case PAGE_CARD:
        if (card_page_viewing() && u2) {snprintf(u2->cv_title, sizeof(u2->cv_title), T(S_CV_TITLE), card_page_sel_name(), card_page_sel() + 1, card_page_files()); return u2->cv_title;}
        return T(S_PAGE_CARD);
    case PAGE_WIFI: return T(S_PAGE_WIFI);
    case PAGE_DEV: if (u2) return devsig_title(u2->dv_title, sizeof(u2->dv_title)); return T(S_PAGE_DEV);
    case PAGE_NETS: return T(S_PAGE_NETS);
    case PAGE_NETSIG: return T(S_PAGE_NETSIG);
    default: return "ЕФІР";
    }
}
/* Коротка назва сторінки — для заголовка аркуша «Ще…». */
static const char *page_name(void) {
    if (cp_listen_active()) return T(S_TILE_LISTEN);
    if (cfg.page == PAGE_SPEC) return T(S_TILE_SPEC);
    return page_title();
}
/* Значок у шапці: 0 — немає (клавіатура частоти, калібрування, керує комп'ютер), 1 — «?», 2 — «×» (пояснення відкрите). */
int cp_ui_badge_state(void) {
    if (kp_active || host_now || cfg.page == PAGE_CAL) return 0;
    return info_open ? 2 : 1;
}
/* Значок у буфер шапки 320×20 з центром cx: жовте коло з «?» чи «×». Уся шапка — зона дотику (значок малий для пальця). */
void cp_ui_badge_draw(uint16_t *b, int cx) {
    int st = cp_ui_badge_state();
    if (!st) return;
    uint16_t c = st == 2 ? C_YEL : C_ICON;                 /* відкрите пояснення («×») — жовтим, звичайне «?» — як інші значки */
    rrect(b, STATUS_H, cx - 9, 1, 18, 18, 9, c);           /* тонке згладжене кільце… */
    rrect(b, STATUS_H, cx - 7, 3, 14, 14, 7, C_BAR);       /* …всередині — колір шапки */
    const char *g = st == 2 ? sym(&f16b, 0xD7, "×", "x") : "?";
    cp_text(b, W, STATUS_H, cx - cp_text_w(g, &f16b) / 2, (STATUS_H - f16b.h) / 2 + 1, g, c, &f16b);
}
static const char *info_title(void) { return info_id >= 0 && info_id < TX_COUNT ? TXT((text_id_t)info_id) : u2 ? u2->dyn_title : ""; }
static void draw_status(bool host) {
    char line[128], gain[24]; /* «підс. 45» — 13 байт у UTF-8 (кирилиця по 2) — у 12 обрізалось до «підс. 4» */
    if (cfg.gain < 0) snprintf(gain, sizeof(gain), "%s", T(S_AGC));
    else snprintf(gain, sizeof(gain), T(S_GAIN_FMT), cfg.gain);
    if (kp_active) snprintf(line, sizeof(line), "%s: %s_", T(S_KP_TITLE), kp_buf);
    else if (host) snprintf(line, sizeof(line), T(S_HOST_STATUS), (unsigned)cfg.freq);
    else if (cfg.page == PAGE_HOME) snprintf(line, sizeof(line), "ЕФІР · %s", (esp_timer_get_time() / 4000000) & 1 ? T(S_HOME_TIP) : T(S_HOME_SUB));
    else if (cfg.page == PAGE_CHAN) snprintf(line, sizeof(line), T(S_CHAN_STATUS), page_title(), gain);
    else if (cfg.page == PAGE_SPEC) snprintf(line, sizeof(line), T(S_SPEC_STATUS), paused ? T(S_HOLD) : "", (unsigned)cfg.freq, gain,
                                             sniff ? T(S_TONE) : ""); /* ширина огляду видна на осі; «ПАУЗА» — першою, щоб не обрізалась */
    else if (cfg.page == PAGE_HUNT && hunt_source && u2 && u2->hunt_name) snprintf(line, sizeof(line), T(S_HUNT_SRC_HDR), u2->hunt_name);
    else if (cfg.page == PAGE_HUNT) snprintf(line, sizeof(line), T(S_HUNT_STATUS), page_title(), (unsigned)cfg.freq, T(S_MHZ), gain, sniff ? T(S_TONE) : "");
    else if (cfg.page == PAGE_NETS && nnets >= 0) snprintf(line, sizeof(line), T(S_NETS_HDR), nnets, (int)((esp_timer_get_time() - nets_at) / 1000000));
    else if (cfg.page == PAGE_DECODE) snprintf(line, sizeof(line), T(S_DEC_HDR), decode_page_mode_short(), decode_page_paused() ? T(S_DEC_PAUSED) : "");
    else if (cfg.page == PAGE_NETSIG && u2 && u2->ns_have) snprintf(line, sizeof(line), T(S_NS_HDR), u2->ns_ssid);
    else snprintf(line, sizeof(line), "%s", page_title());
    if (info_open && !host && info_id < 0) snprintf(line, sizeof(line), "%s · %s", page_name(), info_title()); /* картка рядка — під назвою сторінки */
    else if (info_open && !host) snprintf(line, sizeof(line), T(S_INFO_HDR), info_title());
    else if (sheet_open && !host && !kp_active) {
        if (u2 && u2->sheet_title) snprintf(line, sizeof(line), "%s", u2->sheet_title);
        else snprintf(line, sizeof(line), T(S_SHEET_HDR), page_name());
    }
    bool noting = note && esp_timer_get_time() < note_until && !kp_active && !host; /* разове повідомлення — у шапці */
    if (noting) snprintf(line, sizeof(line), "%s", note);
    if (!noting && bat_note && esp_timer_get_time() < bat_note_until && !kp_active && !host) {snprintf(line, sizeof(line), "%s", bat_note); noting = true;}
    int pct = cp_bat_pct();
    bool chg = cp_bat_charging(), full_chg = cp_bat_charged(), low = cp_bat_low();
    char bat[16];
    if (pct >= 0) snprintf(bat, sizeof(bat), "%d%%", pct); else bat[0] = 0;
    char full[LINE_N];
    int badge = host ? 0 : cp_ui_badge_state();
    snprintf(full, sizeof(full), "%s|%s|%d%d%d|%u|%d", line, bat, chg, full_chg, low, beat_phase & 3, badge);
    if (!strcmp(full, status_line) && !full_redraw) return;
    snprintf(status_line, LINE_N, "%s", full);
    uint16_t *b = cp_lcd_strip();
    cp_fill(b, W, STATUS_H, C_BAR);
    int bx = W - 12;
    int room = (pct >= 0 ? W - 30 - cp_text_w(bat, &f12) - 16 : W - 16) - 3 - (badge ? 24 : 0); /* місце до значка, пульсу й батареї */
    fit_text(line, sizeof(line), room, &f16b);
    cp_text(b, W, STATUS_H, 4, (STATUS_H - f16b.h) / 2 + 1, line, host || noting ? C_YEL : kp_active ? C_GREEN : C_TEXT, &f16b);
    if (pct >= 0) { /* батарея: звичайно — нейтральна, як інші значки; зарядка — зелена з блискавкою; мало — помаранчева/червона */
        uint16_t fc = chg || full_chg ? C_GREEN : pct < 10 ? C_RED : pct < 30 ? cp_rgb(255, 150, 0) : C_ICON;
        int tw = cp_text_w(bat, &f12);
        icon_battery(b, W, STATUS_H, W - 27, 4, pct, chg, fc, low ? C_RED : C_ICON, C_YEL);
        cp_text(b, W, STATUS_H, W - 30 - tw, (STATUS_H - f12.h) / 2 + 1, bat, low ? C_RED : C_ICON, &f12);
        bx = W - 30 - tw - 12;
    }
    /* пульс: кругла крапка міняє яскравість з кожним знімком — пристрій живий */
    uint16_t pc = paused ? cp_rgb(70, 78, 100) : (beat_phase & 2) ? C_GREEN : cp_rgb(30, 110, 60);
    rrect(b, STATUS_H, bx + 1, 7, 7, 7, 3, pc);
    if (badge) cp_ui_badge_draw(b, bx - 13);
    for (int x = 0; x < W; x++) b[(STATUS_H - 1) * W + x] = C_BTN_EDGE; /* тонка межа шапки — відділяє від вмісту */
    cp_lcd_blit(0, 0, W, STATUS_H, b);
}
static void draw_bottom(const char *text, uint16_t colour) {
    if (!strcmp(text, bottom_line) && !full_redraw) return;
    snprintf(bottom_line, LINE_N, "%s", text);
    uint16_t *b = cp_lcd_strip();
    cp_fill(b, W, INFO_H, C_BG);
    char t[LINE_N]; snprintf(t, sizeof(t), "%s", text); fit_text(t, sizeof(t), W - 6, &f12); /* довгий текст — з «…», а не за край */
    cp_text(b, W, INFO_H, 3, 1, t, colour, &f12);
    cp_lcd_blit(0, INFO_Y, W, INFO_H, b);
}

/* ---------- спектр, водоспад ---------- */
static void draw_axis(void) {
    uint16_t *b = cp_lcd_strip();
    cp_fill(b, W, AXIS_H, 0);
    char s[16];
    for (int i = 0; i < 3; i++) {
        int x = i * (W - 1) / 2;
        snprintf(s, sizeof(s), "%.0f", column_mhz(x));
        int tx = i == 0 ? 0 : i == 1 ? x - cp_text_w(s, &f12) / 2 : W - cp_text_w(s, &f12);
        cp_text(b, W, AXIS_H, tx, -1, s, cp_rgb(160, 170, 190), &f12);
    }
    snprintf(s, sizeof(s), "%d", cfg.ref_db);
    cp_text(b, W, AXIS_H, W / 4 - cp_text_w(s, &f12) / 2, -1, s, cp_rgb(90, 110, 90), &f12);
    snprintf(s, sizeof(s), "%d %s", cfg.range_db, T(S_U_DB));
    cp_text(b, W, AXIS_H, 3 * W / 4 - cp_text_w(s, &f12) / 2, -1, s, cp_rgb(90, 110, 90), &f12);
    cp_lcd_blit(0, AXIS_Y, W, AXIS_H, b);
}
static int db_to_y(float db) {
    float t = (cfg.ref_db - db) / cfg.range_db;
    int y = (int)(t * (SPEC_H - 1));
    return y < 0 ? 0 : y > SPEC_H - 1 ? SPEC_H - 1 : y;
}
static void draw_spectrum(void) {
    uint16_t grid = cp_rgb(30, 36, 50), fillc = cp_rgb(0, 70, 40), line = C_GREEN;
    uint16_t pk = cp_rgb(255, 200, 0), mk = cp_rgb(255, 80, 200);
    int mb = marker_bin(), mx = marker_px >= 0 ? marker_px : mb * W / NBINS;
    int lx = listen_mark ? (int)lroundf(px_of_mhz(listen_mark / 1000.0f)) : -1;
    uint16_t *b = cp_lcd_strip();
    for (int y0 = 0; y0 < SPEC_H; y0 += STRIP) {
        int h = SPEC_H - y0 < STRIP ? SPEC_H - y0 : STRIP;
        for (int yy = 0; yy < h; yy++) {
            int y = y0 + yy;
            bool hgrid = y % 16 == 0;
            for (int x = 0; x < W; x++) b[yy * W + x] = hgrid || x % 80 == 0 || x == W / 2 ? grid : 0;
        }
        for (int x = 0; x < W; x++) {
            int bin = PX2BIN(x);
            if (!isfinite(spec[bin])) continue;
            int y = db_to_y(spec[bin]);
            int pb = x ? PX2BIN(x - 1) : bin;
            int prev = isfinite(spec[pb]) ? db_to_y(spec[pb]) : y;
            int top = y < prev ? y : prev, bot = y < prev ? prev : y;
            for (int yy = 0; yy < h; yy++) {
                int yl = y0 + yy;
                uint16_t *p = &b[yy * W + x];
                if (yl > bot) *p = fillc;
                if (yl >= top && yl <= bot) *p = line;
            }
            if (cfg.peak_hold && !pano_hi && isfinite(peak[bin])) {
                int py = db_to_y(peak[bin]) - y0;
                if (py >= 0 && py < h) b[py * W + x] = pk;
            }
            if (cfg.marker && x == mx)
                for (int yy = 0; yy < h; yy++) if ((y0 + yy) % 3 == 0) b[yy * W + x] = mk;
            if (x == lx)
                for (int yy = 0; yy < h; yy++) if ((y0 + yy) % 4 < 2) b[yy * W + x] = C_RED;
        }
        /* шкала діапазонів: кольорова смужка знизу графіка + тьмяні вертикальні межі + назви */
        int nameEnd = -1000;
        for (int bi = 0; bi < RF_BANDS; bi++) {
            int xa = (int)lroundf(px_of_mhz((float)rf_bands[bi].lo));
            int xb = (int)lroundf(px_of_mhz((float)rf_bands[bi].hi));
            if (xb < 0 || xa > W - 1) continue;
            int ca = xa < 0 ? 0 : xa, cb = xb > W ? W : xb;
            uint16_t col = cp_rgb(rf_bands[bi].r, rf_bands[bi].g, rf_bands[bi].b);
            uint16_t dim = cp_rgb(rf_bands[bi].r / 3, rf_bands[bi].g / 3, rf_bands[bi].b / 3);
            for (int yy = 0; yy < h; yy++) {
                int y = y0 + yy;
                if (y >= SPEC_H - 3) { for (int x = ca; x < cb; x++) b[yy * W + x] = col; }
                else if (y & 1) { if (xa >= 0 && xa < W) b[yy * W + xa] = dim; if (xb >= 0 && xb < W) b[yy * W + xb] = dim; }
            }
            if (SPEC_H - 15 >= y0 && SPEC_H - 15 < y0 + h && cb - ca > 12) {
                const char *nm = T(rf_bands[bi].name);
                int tw = cp_text_w(nm, &f12), tx = (ca + cb) / 2 - tw / 2;
                if (tx < 0) tx = 0;
                if (tx > W - tw) tx = W - tw;
                if (tx > nameEnd + 2) { cp_text(b, W, h, tx, (SPEC_H - 15) - y0, nm, col, &f12); nameEnd = tx + tw; }
            }
        }
        if (cfg.marker && y0 == 0 && isfinite(spec[mb])) {
            char s[24];
            snprintf(s, sizeof(s), "%.2f %.0f%s", column_mhz(mx), spec[mb], T(S_U_DB));
            int tw = cp_text_w(s, &f12);
            int tx = mx + 4 + tw > W ? mx - 4 - tw : mx + 4;
            cp_text(b, W, h, tx, 2, s, mk, &f12);
        }
        cp_lcd_blit(0, SPEC_Y + y0, W, h, b);
    }
}
static void push_waterfall(void) {
    wf_top = (wf_top + WF_H - 1) % WF_H;
    uint8_t *row = wf + wf_top * NBINS;
    float lo = cfg.ref_db - cfg.range_db;
    for (int x = 0; x < NBINS; x++) {
        float t = isfinite(spec[x]) ? (spec[x] - lo) / cfg.range_db * 255 : 0;
        row[x] = t < 0 ? 0 : t > 255 ? 255 : (uint8_t)t;
    }
}
static void draw_waterfall(void) {
    uint16_t *b = cp_lcd_strip();
    for (int y0 = 0; y0 < WF_H; y0 += STRIP) {
        int h = WF_H - y0 < STRIP ? WF_H - y0 : STRIP;
        for (int yy = 0; yy < h; yy++) {
            const uint8_t *row = wf + ((wf_top + y0 + yy) % WF_H) * NBINS;
            for (int x = 0; x < W; x++) b[yy * W + x] = lut[row[PX2BIN(x)]];
        }
        cp_lcd_blit(0, WF_Y + y0, W, h, b);
    }
}

/* ---------- мережі, канали, шукач ---------- */
#define LISTAREA_H (INFO_Y - CONTENT_Y) /* поле вмісту без рядка підказки: 166 */
static void draw_chan(void) {
    char s[96];
    int best = best_channel(), my = u2 && u2->my_have ? u2->my_chan : 0; /* канал вашої мережі — блакитним */
    const int top = 22, bars = 106, label_y = 150, bw = 20, gap = 3, x0 = 7;
    const uint16_t c_my = cp_rgb(80, 210, 235);
    uint16_t *b = cp_lcd_strip();
    for (int y0 = 0; y0 < LISTAREA_H; y0 += STRIP) {
        int h = LISTAREA_H - y0 < STRIP ? LISTAREA_H - y0 : STRIP;
        cp_fill(b, W, h, C_BG);
        if (frames) {snprintf(s, sizeof(s), T(S_CHAN_ADVICE), best); cp_text(b, W, h, 4, 1 - y0, s, C_GREEN, &f16b);} /* порада — крупно, першою */
        else cp_text(b, W, h, 4, 1 - y0, T(S_CHAN_TITLE_WAIT), C_DIM, &f16);
        if (my >= 1 && my <= CHANNELS) {
            if (frames && my == best) snprintf(s, sizeof(s), "%s", T(S_CHAN_MINE_OK)); else snprintf(s, sizeof(s), T(S_CHAN_MINE), my);
            cp_text(b, W, h, W - 4 - cp_text_w(s, &f12), 4 - y0, s, c_my, &f12);
        }
        for (int c = 0; c < CHANNELS; c++) {
            float air = frames ? (float)busy_frames[c] / frames : 0;
            int x = x0 + c * (bw + gap), bh = (int)(air * bars + 0.5f);
            if (air > 0 && bh < 1) bh = 1;
            uint16_t col = air < 0.2f ? cp_rgb(0, 200, 90) : air < 0.5f ? cp_rgb(240, 220, 0) : cp_rgb(255, 60, 0);
            int live_y = top + bars - 1 - (int)(live[c] * (bars - 1) + 0.5f);
            for (int yy = 0; yy < h; yy++) {
                int y = y0 + yy;
                for (int xx = x; xx < x + bw; xx++) {
                    uint16_t *p = &b[yy * W + xx];
                    if (y >= top + bars - bh && y < top + bars) *p = col;
                    else if (y >= top && y < top + bars) *p = cp_rgb(16, 20, 30);
                    if (y == live_y && frames) *p = cp_rgb(255, 255, 255);
                }
            }
            snprintf(s, sizeof(s), "%d", c + 1);
            uint16_t lc = c + 1 == my ? c_my : c + 1 == best && frames ? C_GREEN : (c == 0 || c == 5 || c == 10) ? C_TEXT : C_DIM;
            cp_text(b, W, h, x + bw / 2 - cp_text_w(s, &f12) / 2, label_y - y0, s, lc, &f12);
            if (c + 1 == my) for (int yy = 0; yy < h; yy++) if (y0 + yy == label_y + 14 || y0 + yy == label_y + 15) /* риска під номером вашого каналу */
                for (int xx = x + 2; xx < x + bw - 2; xx++) b[yy * W + xx] = c_my;
            if (nnets > 0) {
                int k = 0;
                for (int i = 0; i < nnets; i++) if (nets[i].primary == c + 1) k++;
                if (k) {snprintf(s, sizeof(s), "%d", k); cp_text(b, W, h, x + bw / 2 - cp_text_w(s, &f12) / 2, top - 14 - y0 + 12, s, C_YEL, &f12);}
            }
            if (frames) {
                snprintf(s, sizeof(s), "%d", (int)(air * 100 + 0.5f));
                cp_text(b, W, h, x + bw / 2 - cp_text_w(s, &f12) / 2, top + bars + 2 - y0, s, C_DIM, &f12);
            }
        }
        cp_lcd_blit(0, CONTENT_Y + y0, W, h, b);
    }
    if (frames) {
        char t[128];
        snprintf(t, sizeof(t), T(S_CHAN_BOTTOM),
                 (int)(100.0f * busy_frames[0] / frames), (int)(100.0f * busy_frames[5] / frames), (int)(100.0f * busy_frames[10] / frames));
        draw_bottom(t, C_DIM);
    } else draw_bottom(T(S_CHAN_MEASURING), C_DIM);
}
static void draw_hunt(void) {
    char s[96];
    float snr = level_db - floor_db;
    float mhz = lock_mhz > 0 ? lock_mhz : sv_bin_mhz(cfg.freq, cfg.span, (float)top_bin);
    int bar = (int)(snr * (W - 8) / 50);
    bar = bar < 0 ? 0 : bar > W - 8 ? W - 8 : bar;
    int pk = (int)((level_peak - floor_db) * (W - 8) / 50);
    pk = pk < 0 ? 0 : pk > W - 8 ? W - 8 : pk;
    uint16_t *b = cp_lcd_strip();
    for (int y0 = 0; y0 < LISTAREA_H; y0 += STRIP) {
        int h = LISTAREA_H - y0 < STRIP ? LISTAREA_H - y0 : STRIP;
        cp_fill(b, W, h, C_BG);
        cp_text(b, W, h, 4, 1 - y0, hunt_source ? T(S_HUNT_SOURCE) : lock_mhz > 0 ? T(S_HUNT_LOCKED) : T(S_HUNT_STRONGEST), lock_mhz > 0 ? cp_rgb(255, 120, 200) : C_DIM, &f12);
        snprintf(s, sizeof(s), "%.1f", mhz);
        cp_text(b, W, h, 4, 14 - y0, s, C_TEXT, &f28b);
        cp_text(b, W, h, 8 + cp_text_w(s, &f28b), 22 - y0, T(S_MHZ), C_DIM, &f16);
        snprintf(s, sizeof(s), "%.0f", level_db);
        cp_text(b, W, h, 170, 14 - y0, s, cp_rgb(255, 255, 255), &f28b);
        cp_text(b, W, h, 174 + cp_text_w(s, &f28b), 22 - y0, T(S_DBFS), C_DIM, &f16);
        snprintf(s, sizeof(s), T(S_HUNT_SNR), snr);
        cp_text(b, W, h, 4, 48 - y0, s, C_GREEN, &f16);
        for (int yy = 0; yy < h; yy++) {
            int y = y0 + yy;
            if (y < 68 || y > 86) continue;
            for (int x = 0; x < W - 8; x++)
                b[yy * W + 4 + x] = y == 68 || y == 86 ? cp_rgb(70, 80, 100)
                                  : x == pk ? cp_rgb(255, 255, 255)
                                  : x < bar ? (x < 90 ? cp_rgb(0, 200, 90) : x < 200 ? cp_rgb(240, 220, 0) : cp_rgb(255, 60, 0))
                                            : 0;
        }
        snprintf(s, sizeof(s), T(S_HUNT_FLOOR), floor_db, level_peak);
        cp_text(b, W, h, 4, 90 - y0, s, C_DIM, &f12);
        if (hunt_hist && hunt_n > 1) { /* тренд: графік рівня за 30 с і стрілка «ближче/далі» (різниця з рівнем 10 с тому) */
            float lo = 1e9f, hi = -1e9f;
            for (int i = 0; i < hunt_n; i++) {if (hunt_hist[i] < lo) lo = hunt_hist[i]; if (hunt_hist[i] > hi) hi = hunt_hist[i];}
            if (hi - lo < 10) {float m = (hi + lo) / 2; lo = m - 5; hi = m + 5;}
            for (int i = 0; i < hunt_n; i++) {
                int x = 4 + i * 4, yy = 160 - (int)((hunt_hist[i] - lo) / (hi - lo) * 50) - y0;
                for (int k = 0; k < 4; k++) if (yy >= 0 && yy < h && x + k < W - 80) b[yy * W + x + k] = C_GREEN;
            }
            float ref = hunt_hist[hunt_n > 20 ? hunt_n - 21 : 0], d = hunt_hist[hunt_n - 1] - ref;
            snprintf(s, sizeof(s), "%s%+.0f", d > 2 ? "▲" : d < -2 ? "▼" : "=", d);
            cp_text(b, W, h, W - 72, 112 - y0, s, d > 2 ? C_GREEN : d < -2 ? C_RED : C_DIM, &f20b);
            cp_text(b, W, h, W - 72, 136 - y0, d > 2 ? T(S_HUNT_CLOSER) : d < -2 ? T(S_HUNT_FARTHER) : T(S_HUNT_SAME), C_DIM, &f12);
        } else cp_text(b, W, h, 4, 120 - y0, T(S_HUNT_LED1), C_DIM, &f12);
        cp_lcd_blit(0, CONTENT_Y + y0, W, h, b);
    }
    draw_bottom(lock_mhz > 0 ? T(S_HUNT_HINT_UNLOCK) : T(S_HUNT_HINT_LOCK), C_DIM);
}

/* ---------- налаштування (список), довідка ---------- */
static void radd(int key, hint_id_t hint, const char *fmt, ...) {
    if (rows_n >= LIST_MAX) return;
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(row_text[rows_n], ROW_N, fmt, ap);
    va_end(ap);
    if (n >= ROW_N) { /* обрізано: прибрати обірваний символ UTF-8 у кінці */
        unsigned char *t = (unsigned char *)row_text[rows_n];
        int e = ROW_N - 2;
        while (e > 0 && (t[e] & 0xC0) == 0x80) e--;
        int need = t[e] >= 0xF0 ? 4 : t[e] >= 0xE0 ? 3 : t[e] >= 0xC0 ? 2 : 1;
        if (ROW_N - 1 - e < need) t[e] = 0;
    }
    own_rows[rows_n] = (cp_button_t){row_text[rows_n], key, HN(hint)};
    if (u2) {u2->row_kind[rows_n] = key && key != K_NOP ? RK_NAV : RK_INFO; u2->row_set[rows_n] = 0;}
    rows_n++;
}
/* рядок, обрізаний snprintf'ом за байтами, не повинен закінчуватись половиною літери UTF-8 */
static void utf8_cut(char *s) {
    int n = (int)strlen(s), i = n - 1;
    if (n <= 0) return;
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) i--;
    unsigned char c = (unsigned char)s[i];
    if (i + (c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1) > n) s[i] = 0;
}
/* Вигляд щойно доданого рядка: RK_TOGGLE + увімкнено, RK_SIGNAL + смужки, RK_SEG/RK_SLIDER + CTL_*. */
static void rkind(int kind, int aux) { if (u2 && rows_n) {u2->row_kind[rows_n - 1] = (uint8_t)kind; u2->row_set[rows_n - 1] = (uint8_t)aux;} }
/* рядок-повзунок чи перемикач варіантів: назва — з таблиці, значення й варіанти малює ctl_draw */
static void ctl_row(int id, str_id_t name) {
    radd(CP_KEY_CTL, H_NONE, "%s", T(name));
    if (rows_n) own_rows[rows_n - 1].hint = NULL;
    static const uint8_t kind[CTL_N] = {RK_SLIDER, RK_SLIDER, RK_SEG, RK_SEG, RK_SEG, RK_SLIDER, RK_SEG, RK_SEG, RK_SEG, RK_SEG,
                                        RK_SEG, RK_SEG, RK_SEG, RK_SLIDER, RK_SLIDER, RK_SEG, RK_SEG, RK_SEG, RK_TOGGLE};
    rkind(kind[id], id);
}
static const char *gain_text(char *buf, int n) {
    if (cfg.gain < 0) snprintf(buf, n, "%s", T(S_AGC)); else snprintf(buf, n, "%d/%u", cfg.gain, (unsigned)sdr_local_gain_max());
    return buf;
}
static const char *filter_text(void) { return cfg.filter == 2 ? T(S_SET_FILTER_20) : cfg.filter == 1 ? T(S_SET_FILTER_WIDE) : T(S_SET_FILTER_AUTO); }
static const char *batinfo_text(char *buf, int n) {
    unsigned mv = cp_bat_mv();
    int pct = cp_bat_pct();
    const char *src = cp_bat_charging() ? T(S_BAT_CHARGING) : cp_bat_charged() ? T(S_BAT_CHARGED) : cp_bat_on_power() ? T(S_BAT_ON_USB) : T(S_BAT_ON_BATTERY);
    if (pct < 0 || mv < 2500) snprintf(buf, n, "—");
    else snprintf(buf, n, "%u%s%02u %s · %d%% · %s", mv / 1000, T(S_U_DEC), (mv % 1000) / 10, T(S_U_V), pct, src);
    return buf;
}
/* Налаштування — групами: 0 — список груп (під кожною — що в ній зараз), 1 — екран і звук, 2 — приймач, 3 — пристрій.
 * Кожен параметр видно цілком (зауваження користувача «−/+ — незрозуміло, на що змінилось і які є варіанти»): числа —
 * повзунком зі значенням, вибір — перемикачем з усіма варіантами (вибраний підсвічено), так/ні — перемикачем. */
static void settings_rows(void) {
    char t[48], g[16];
    rows_n = 0;
    switch (u2 ? u2->set_group : 0) {
    default:
        radd(K_INFO, H_INFO, "%s", T(S_R_INFO));
        radd(K_SETGRP + 1, H_SETG_SCREEN, "%s", T(S_SETG_SCREEN));
        if (u2 && rows_n) {snprintf(u2->hint_text[rows_n - 1], ROW_N, T(S_SUM_SCREEN), (unsigned)cfg.bright, (unsigned)cfg.volume); utf8_cut(u2->hint_text[rows_n - 1]); own_rows[rows_n - 1].hint = u2->hint_text[rows_n - 1];}
        radd(K_SETGRP + 2, H_SETG_RX, "%s", T(S_SETG_RX));
        if (u2 && rows_n) {snprintf(u2->hint_text[rows_n - 1], ROW_N, T(S_SUM_RX), gain_text(g, sizeof(g)), filter_text()); utf8_cut(u2->hint_text[rows_n - 1]); own_rows[rows_n - 1].hint = u2->hint_text[rows_n - 1];}
        radd(K_SETGRP + 3, H_SETG_DEVICE, "%s", T(S_SETG_DEVICE));
        radd(K_HELP, H_HELP, "%s", T(S_R_HELP));
        break;
    case 1:
        ctl_row(CTL_BRIGHT, S_C_BRIGHT);
        ctl_row(CTL_VOLUME, S_C_VOLUME);
        ctl_row(CTL_LANG, S_C_LANG);
        ctl_row(CTL_BATSAVE, S_C_BATSAVE);
        radd('o', H_FLIP, T(S_R_FLIP), cfg.flip ? T(S_YES) : T(S_NO)); rkind(RK_TOGGLE, cfg.flip);
        break;
    case 2:
        ctl_row(CTL_GAINMODE, S_C_GAINMODE);
        ctl_row(CTL_GAINLVL, S_C_GAINLVL);
        ctl_row(CTL_FILTER, S_C_FILTER);
        ctl_row(CTL_AVG, S_C_AVG);
        radd('p', H_PEAK, T(S_R_PEAK), cfg.peak_hold ? T(S_YES) : T(S_NO)); rkind(RK_TOGGLE, cfg.peak_hold);
        radd('m', H_MARKER, T(S_R_MARKER), cfg.marker ? T(S_YES) : T(S_NO)); rkind(RK_TOGGLE, cfg.marker);
        radd('d', H_DC, T(S_R_DC), cfg.dc_fix ? T(S_YES) : T(S_NO)); rkind(RK_TOGGLE, cfg.dc_fix);
        break;
    case 3:
        radd(K_NOP, H_BATINFO, T(S_R_BATINFO), batinfo_text(t, sizeof(t)));
        radd(K_CARD, H_CARD, "%s", T(S_R_CARD));
        radd(K_CAL, H_CAL, "%s", T(S_R_CAL));
        radd(K_USB, H_USB, "%s", T(S_TOPIC_USB));
        radd(K_RESET_ASK, H_RESETCFG, "%s", T(S_R_RESETCFG));
        break;
    }
}
static void draw_settings(void) {
    settings_rows();
    sc_set_max(&set_sc, list_total_h(rows_n, u2 ? u2->row_kind : NULL) - CONTENT_H);
    draw_list_k(own_rows, rows_n, sc_pos(&set_sc), u2 ? u2->row_kind : NULL, u2 ? u2->row_set : NULL);
}
/* Довідка — усі теми (порядок у texts.h, ui_help_order); опис кожної — простими словами, із прокруткою. */
static void help_rows(void) {
    rows_n = 0;
    for (int i = 0; i < HELP_N; i++) radd(i < 2 ? K_INFO : K_HELP, H_NONE, "%s", TXL((text_id_t)ui_help_order[i]));
}
static void draw_help(void) {
    help_rows();
    sc_set_max(&set_sc, rows_n * ROW_H - CONTENT_H);
    draw_list(own_rows, rows_n, sc_pos(&set_sc));
}

/* ---------- розділ Wi-Fi: мережі, канал, перешкоди, сила сигналу своєї мережі ---------- */
static void set_page(int p);
/* «Назад» — туди, звідки прийшли: журнал переходів (до NAV_N кроків, у PSRAM); з першого рівня — головний екран.
 * (Було: сталий «батько» лише в розділу Wi-Fi, решта сторінок мала тільки «Меню» — з Панорами в Спектр і назад не
 * повернутись, зауваження користувача 19.10.) Налаштування повертаються в ту саму групу. */
static void nav_back(void) {
    if (!u2 || !u2->nav_n) {set_page(PAGE_HOME); return;}
    uint8_t e = u2->nav[--u2->nav_n];
    u2->nav_back = true;
    set_page(e & 31);
    u2->nav_back = false;
    if ((e & 31) == PAGE_SET && u2->set_group != (e >> 5)) {u2->set_group = (uint8_t)(e >> 5); sc_reset(&set_sc, 0); bottom_layout(); restart_view();}
}
/* «Моя мережа» й тихе сканування — окремими ключами NVS, як "dec": структуру cfg не чіпаємо (відкат прошивки не зітре налаштувань). */
typedef struct { uint8_t bssid[6], chan; char ssid[33]; } mynet_t;
static void wifi_prefs_load(void) {
    nvs_handle_t h;
    if (!u2 || nvs_open("es3c28p", NVS_READONLY, &h) != ESP_OK) return;
    uint8_t q = 0;
    if (nvs_get_u8(h, "quiet", &q) == ESP_OK) u2->quiet = q & 1;
    mynet_t m; size_t l = sizeof(m);
    if (nvs_get_blob(h, "mynet", &m, &l) == ESP_OK && l == sizeof(m)) {
        memcpy(u2->my_bssid, m.bssid, 6); u2->my_chan = m.chan; memcpy(u2->my_ssid, m.ssid, sizeof(u2->my_ssid)); u2->my_ssid[32] = 0; u2->my_have = true;
    }
    nvs_close(h);
}
static void wifi_prefs_save(void) {
    nvs_handle_t h;
    if (!u2 || nvs_open("es3c28p", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "quiet", u2->quiet ? 1 : 0);
    if (u2->my_have) {
        mynet_t m; memcpy(m.bssid, u2->my_bssid, 6); m.chan = u2->my_chan; memcpy(m.ssid, u2->my_ssid, sizeof(m.ssid));
        nvs_set_blob(h, "mynet", &m, sizeof(m));
    } else nvs_erase_key(h, "mynet");
    nvs_commit(h); nvs_close(h);
}
static bool is_mine(const uint8_t *bssid) { return u2 && u2->my_have && !memcmp(u2->my_bssid, bssid, 6); }
static void mynet_set(const uint8_t *bssid, const char *ssid, int chan) {
    if (!u2) return;
    memcpy(u2->my_bssid, bssid, 6); snprintf(u2->my_ssid, sizeof(u2->my_ssid), "%s", ssid ? ssid : "");
    u2->my_chan = (uint8_t)chan; u2->my_have = true;
    wifi_prefs_save();
}
static void wifi_rows(void) {
    rows_n = 0;
    radd(K_INFO, H_INFO, "%s", T(S_R_INFO));
    radd(K_W_NETS, H_W_NETS, "%s", T(S_W_NETS));
    radd(K_W_CHAN, H_W_CHAN, "%s", T(S_W_CHAN));
    radd(K_W_INTERF, H_W_INTERF, "%s", T(S_W_INTERF));
    radd(K_W_HUNT, H_W_HUNT, "%s", T(S_W_HUNT));
    radd(K_W_SIGNAL, H_W_SIGNAL, "%s", T(S_W_SIGNAL));
    if (u2 && u2->my_have) { /* «вибрати» й «забути» — парою */
        radd(K_W_MYNET, H_W_MYNET, T(S_W_MYNET), u2->my_ssid[0] ? u2->my_ssid : T(S_U_HIDDEN));
        radd(K_W_FORGET, H_W_FORGET, "%s", T(S_W_FORGET));
    } else radd(K_W_MYNET, H_W_MYNET, "%s", T(S_W_MYNET_NONE));
    radd(K_W_QUIET, H_W_QUIET, T(S_W_QUIET), u2 && u2->quiet ? T(S_YES) : T(S_NO)); rkind(RK_TOGGLE, u2 && u2->quiet);
    radd(K_W_REPORT, H_W_REPORT, "%s", T(S_W_REPORT));
}
static void draw_wifi(void) {
    wifi_rows(); sc_set_max(&set_sc, rows_n * ROW_H - CONTENT_H);
    draw_list_k(own_rows, rows_n, sc_pos(&set_sc), u2 ? u2->row_kind : NULL, u2 ? u2->row_set : NULL);
}
/* Пошук мереж фоном (~2 с; інтерфейс живий, приймач не чіпаємо); результат забирає board_ui_step. Показуємо й мережі з
 * прихованою назвою; «тихе сканування» — лише слухати маяки, без запитів зі своєю адресою. */
static void nets_scan_start(void) {
    if (!nets) nets = heap_caps_malloc(NETS_MAX * sizeof(wifi_ap_record_t), MALLOC_CAP_SPIRAM);
    if (!nets || sdr_local_wifi_scanning()) return;
    sdr_scan_opts_t o = {0, NULL, true, u2 && u2->quiet, 0};
    if (!sdr_local_wifi_scan_start_ex(&o)) {snprintf(note_buf, NOTE_N, T(S_NET_FAIL), 1); say(note_buf); return;}
    if (u2) u2->scan_one = false;
    scan_t0 = esp_timer_get_time();
}
/* Мережі навколо — від найсильнішої: назва (обрізка по літерах) і смужки; під нею канал, якість, захист, стандарт. */
static void nets_rows(void) {
    rows_n = 0;
    if (!u2 || !nets || nnets < 0) return;
    if (nnets == 0) {radd(K_NOP, H_NONE, "%s", T(S_NET_NONE)); return;}
    int n = nnets < NETS_MAX ? nnets : NETS_MAX;
    if (n > LIST_MAX) n = LIST_MAX;
    for (int i = 0; i < n; i++) u2->net_order[i] = (uint8_t)i;
    for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++)
        if (nets[u2->net_order[j]].rssi > nets[u2->net_order[i]].rssi) {uint8_t t = u2->net_order[i]; u2->net_order[i] = u2->net_order[j]; u2->net_order[j] = t;}
    for (int i = 0; i < n; i++) {
        const wifi_ap_record_t *a = &nets[u2->net_order[i]];
        radd(K_W_NETS, H_NONE, "%s%s", is_mine(a->bssid) ? sym(&f16, 0x2713, "✓ ", "* ") : "", /* ваша мережа — з галочкою */
             a->ssid[0] ? (const char *)a->ssid : T(S_U_HIDDEN));
        wt_net_row2(a, u2->hint_text[i], ROW_N);
        own_rows[rows_n - 1].hint = u2->hint_text[i];
        rkind(RK_SIGNAL, wt_bars(a->rssi));
    }
}
static void draw_nets_list(void) {
    nets_rows();
    sc_set_max(&set_sc, rows_n * ROW_H - LISTAREA_H);
    draw_list_a(own_rows, rows_n, sc_pos(&set_sc), u2->row_kind, u2->row_set, LISTAREA_H);
    const char *hint = u2->nets_pick == 2 ? T(S_NET_PICK_MY) : u2->nets_pick ? T(S_NET_PICK) : T(S_NET_HINT);
    draw_bottom(hint, u2->nets_pick ? C_YEL : C_DIM);
}
/* Сила сигналу однієї мережі: стежимо за її адресою (MAC) повторними пошуками лише на її каналі. */
static void netsig_start(const uint8_t *bssid, const char *ssid, int chan) {
    if (!u2) return;
    memcpy(u2->ns_bssid, bssid, 6);
    snprintf(u2->ns_ssid, sizeof(u2->ns_ssid), "%s", ssid && ssid[0] ? ssid : T(S_U_HIDDEN));
    u2->ns_chan = chan; u2->ns_have = true; u2->ns_seen = false; u2->ns_n = 0; u2->ns_best = -127; u2->ns_rssi = -127;
    u2->ns_heard_us = 0; u2->ns_scan_us = 0; u2->nets_pick = 0; u2->ns_miss = 0; u2->ns_hist_us = 0;
    for (int i = 0; nets && i < nnets; i++) if (!memcmp(nets[i].bssid, bssid, 6)) { /* відразу показати останнє відоме значення */
        u2->ns_rssi = u2->ns_best = nets[i].rssi; u2->ns_seen = true; u2->ns_heard_us = nets_at; u2->ns_hist[u2->ns_n++] = nets[i].rssi;
    }
    set_page(PAGE_NETSIG);
}
/* Пошук лише на каналі мережі й лише її адреси — кілька оновлень за секунду (повний пошук по 13 каналах — ~2 с).
 * Не почули тричі поспіль (роутер міг перейти на інший канал) — один пошук по всіх каналах. */
static void netsig_scan_start(void) {
    if (!u2 || !u2->ns_have || sdr_local_wifi_scanning()) return;
    bool all = u2->ns_miss >= 3 || u2->ns_chan < 1 || u2->ns_chan > 14;
    sdr_scan_opts_t o = {all ? 0 : (uint8_t)u2->ns_chan, u2->ns_bssid, true, u2->quiet, all ? 0 : (u2->quiet ? 120 : 30)};
    if (!sdr_local_wifi_scan_start_ex(&o)) return;
    u2->scan_one = true; scan_t0 = esp_timer_get_time();
    if (all) u2->ns_miss = 0;
}
static void netsig_update(const wifi_ap_record_t *recs, int n, int64_t now) {
    if (!u2 || !u2->ns_have) return;
    int found = -1;
    for (int i = 0; i < n; i++) if (!memcmp(recs[i].bssid, u2->ns_bssid, 6)) {found = i; break;}
    if (found >= 0) {
        int r = recs[found].rssi;
        u2->ns_miss = 0;
        u2->ns_rssi = r; u2->ns_seen = true; u2->ns_heard_us = now; u2->ns_chan = recs[found].primary;
        if (r > u2->ns_best) u2->ns_best = r;
        if (!u2->ns_n || now - u2->ns_hist_us >= 500000) { /* графік — точка на пів секунди: 60 точок ≈ 30 с */
            if (u2->ns_n == 60) {memmove(u2->ns_hist, u2->ns_hist + 1, 59 * sizeof(float)); u2->ns_n = 59;}
            u2->ns_hist[u2->ns_n++] = (float)r; u2->ns_hist_us = now;
        }
        if (sniff) {int cyc = (r + 95) * 23 / 60; cyc = cyc < 1 ? 1 : cyc > 23 ? 23 : cyc; cp_audio_tone((unsigned)cyc * CP_AUDIO_RATE / 240, 6000);} /* вищає, коли сильніше */
        if (r >= -67) cp_led_set(0, 50, 0); else if (r >= -78) cp_led_set(50, 40, 0); else cp_led_set(60, 0, 0);
        if (is_mine(u2->ns_bssid) && u2->my_chan != recs[found].primary) {u2->my_chan = recs[found].primary; wifi_prefs_save();} /* роутер змінив канал */
    } else {
        u2->ns_miss++;
        if (sniff) cp_audio_tone(0, 0);
        cp_led_set(0, 0, 30); /* синій — мережу зараз не чути */
    }
    content_dirty = true;
}
/* «Зберегти звіт на картку»: мережі (NETS.CSV), зайнятість каналів (CHAN.CSV), перешкоди (INTF.CSV) — те, що вже виміряно;
 * підсумок — карткою: що записано і чого бракує (куди зайти, щоб з'явилось). */
static int chan_log_csv(void) { /* рядок на канал: зайнятість, мереж на ньому, чи порадений, чи там ваша мережа → рядків, −1 — помилка, −2 — даних немає */
    if (!frames) return -2;
    int fd = sd_open_append("CHAN.CSV", "uptime_s;frames;channel;mhz;busy_pct;networks;advice;my_network\n");
    if (fd < 0) return -1;
    char s[96];
    int w = 0, best = best_channel();
    unsigned long up = (unsigned long)(esp_timer_get_time() / 1000000);
    for (int c = 1; c <= CHANNELS; c++) {
        int k = 0;
        for (int i = 0; nets && i < nnets; i++) if (nets[i].primary == c) k++;
        snprintf(s, sizeof(s), "%lu;%lu;%d;%d;%.0f;%d;%d;%d\n", up, (unsigned long)frames, c, 2407 + 5 * c, 100.0f * busy_frames[c - 1] / frames, k,
                 c == best ? 1 : 0, u2 && u2->my_have && u2->my_chan == c ? 1 : 0);
        if (sd_write_line(fd, s)) w++;
    }
    sd_close(fd);
    return w;
}
static void wifi_report(void) {
    if (!u2) return;
    char *out = u2->dyn_text;
    int p = 0, n = sizeof(u2->dyn_text);
#define RAP(...) do { if (p < n - 1) {int k_ = snprintf(out + p, n - p, __VA_ARGS__); if (k_ > 0) p += k_; if (p > n - 1) p = n - 1;} } while (0)
    int rn = nets && nnets >= 0 ? sd_log_networks(nets, nnets) : -2;
    int rc = rn == -1 ? -1 : chan_log_csv();                                        /* картки немає — далі не пробуємо */
    int ri = rn == -1 || rc == -1 ? -1 : interf_has_report() ? interf_log_csv() : -2;
    if (rn == -1 || rc == -1 || ri == -1) RAP(T(S_REP_FAIL), sd_error_text());
    else {
        RAP("%s\n\n", T(S_REP_HEAD));
        if (rn >= 0) RAP(T(S_REP_NETS), rn); else RAP("%s", T(S_REP_NETS_NO));
        RAP("\n");
        if (rc >= 0) RAP(T(S_REP_CHAN), rc); else RAP("%s", T(S_REP_CHAN_NO));
        RAP("\n");
        if (ri >= 0) RAP(T(S_REP_INTF), ri); else RAP("%s", T(S_REP_INTF_NO));
        RAP("\n\n%s", T(S_REP_TAIL));
    }
#undef RAP
    info_show_dyn(T(S_REP_TITLE), 0, NULL);
}
static void draw_netsig(void) {
    char s[64];
    int64_t now = esp_timer_get_time();
    bool fresh = u2->ns_seen && now - u2->ns_heard_us < 8000000;
    int r = u2->ns_rssi, bar = (r + 95) * (W - 8) / 60, bestx = (u2->ns_best + 95) * (W - 8) / 60;
    bar = !u2->ns_seen || bar < 0 ? 0 : bar > W - 8 ? W - 8 : bar;
    bestx = bestx < 0 ? 0 : bestx > W - 9 ? W - 9 : bestx;
    uint16_t qc = r >= -67 ? C_GREEN : r >= -78 ? C_YEL : C_RED;
    uint16_t *b = cp_lcd_strip();
    for (int y0 = 0; y0 < LISTAREA_H; y0 += STRIP) {
        int h = LISTAREA_H - y0 < STRIP ? LISTAREA_H - y0 : STRIP;
        cp_fill(b, W, h, C_BG);
        snprintf(s, sizeof(s), T(S_CH_ONE), u2->ns_chan);
        cp_text(b, W, h, 4, 1 - y0, s, C_DIM, &f12);
        bool live = u2->ns_seen && now - u2->ns_heard_us < 2000000; /* оновлення кілька разів на секунду — «наживо» */
        if (live) snprintf(s, sizeof(s), "%s", T(S_NS_LIVE));
        else if (sdr_local_wifi_scanning()) snprintf(s, sizeof(s), "%s", T(S_NS_UPDATING));
        else if (u2->ns_seen) snprintf(s, sizeof(s), T(S_NS_AGO), (int)((now - u2->ns_heard_us) / 1000000));
        else s[0] = 0;
        cp_text(b, W, h, W - 4 - cp_text_w(s, &f12), 1 - y0, s, live ? C_GREEN : sdr_local_wifi_scanning() ? C_YEL : C_DIM, &f12); /* видно, що оновлюється */
        if (!u2->ns_seen) cp_text(b, W, h, 4, 40 - y0, T(S_NS_WAIT), C_YEL, &f16);
        else {
            snprintf(s, sizeof(s), "%d", r);
            cp_text(b, W, h, 4, 16 - y0, s, fresh ? C_TEXT : C_DIM, &f28b);
            cp_text(b, W, h, 8 + cp_text_w(s, &f28b), 26 - y0, T(S_U_DBM), C_DIM, &f16);
            const char *q = wt_quality(r);
            cp_text(b, W, h, W - 4 - cp_text_w(q, &f20b), 22 - y0, q, fresh ? qc : C_DIM, &f20b);
            for (int yy = 0; yy < h; yy++) { /* смуга: −95…−35 дБм; біла риска — найкраще */
                int y = y0 + yy;
                if (y < 52 || y > 68) continue;
                for (int x = 0; x < W - 8; x++)
                    b[yy * W + 4 + x] = y == 52 || y == 68 ? cp_rgb(70, 80, 100) : x == bestx ? cp_rgb(255, 255, 255)
                                      : x < bar ? (x < (W - 8) * 17 / 60 ? C_RED : x < (W - 8) * 28 / 60 ? C_YEL : C_GREEN) : 0;
            }
            snprintf(s, sizeof(s), T(S_NS_BEST), u2->ns_best);
            cp_text(b, W, h, 4, 72 - y0, s, C_DIM, &f12);
            if (!fresh) {snprintf(s, sizeof(s), T(S_NS_LOST), (int)((now - u2->ns_heard_us) / 1000000)); cp_text(b, W, h, W - 4 - cp_text_w(s, &f12), 72 - y0, s, C_RED, &f12);}
            for (int i = 0; i < u2->ns_n; i++) { /* графік останніх ~2 хв: −95 (низ) … −35 дБм (верх) */
                int x = 4 + i * 5, yy = 160 - (int)((u2->ns_hist[i] + 95) * 66 / 60) - y0;
                for (int k = 0; k < 4; k++) if (yy >= 0 && yy < h && x + k < W - 4) b[yy * W + x + k] = C_GREEN;
            }
        }
        cp_lcd_blit(0, CONTENT_Y + y0, W, h, b);
    }
    draw_bottom(T(S_NS_HINT), C_DIM);
}
void cp_ui_help(const char *const *lines, int n) {
    uint16_t *b = cp_lcd_strip();
    for (int y0 = 0; y0 < CONTENT_H; y0 += STRIP) {
        int h = CONTENT_H - y0 < STRIP ? CONTENT_H - y0 : STRIP;
        cp_fill(b, W, h, C_BG);
        for (int i = 0; i < n; i++)
            cp_text(b, W, h, 3, 2 + i * 13 - y0, lines[i], i ? C_TEXT : C_GREEN, &f12);
        cp_lcd_blit(0, CONTENT_Y + y0, W, h, b);
    }
}

/* ---------- керування ---------- */
static void changed(void) { save_at = esp_timer_get_time() + SAVE_US; }
/* Фільтр приймача за оглядом: калібрований PHY-код ≈ канал Wi-Fi 20 МГц, на 80/40 МГц він малює «горб» ±15 дБ — тому широкий. */
static void apply_filter(void) {
    uint8_t span = cfg.page == PAGE_CHAN ? 0 : cfg.span; /* КАНАЛИ завжди міряють 80 МГц — фільтр за фактичним оглядом */
    unsigned bw = cfg.filter == 2 ? 20 : cfg.filter == 1 ? 255 : (span == 2 ? 0 : 255);
    sdr_local_set_bandwidth(bw);
}
static void say(const char *s) { note = s; note_until = esp_timer_get_time() + NOTE_US; }
static void draw_splash(void);
static void restart_view(void) { status_line[0] = 0; bottom_line[0] = 0; dirty_axis = true; full_redraw = true; content_dirty = true; pressed_btn = -1; pressed_tile = -1; }
static void retune(unsigned mhz) {
    if (mhz < PANO_LO_MHZ || mhz > PANO_HI_MHZ) return; /* фізичні межі приймача на цій платі (замір 17.10.2026) */
    if (mhz % 20 == 0) mhz += 1; /* гетеродин на сітці 20 МГц (гармоніки кварцу 40 МГц) дає горб у центрі */
    cfg.freq = mhz;
    sdr_local_tune(mhz);
    dirty_axis = true;
    for (int x = 0; x < NBINS; x++) peak[x] = NAN;
    marker_px = -1;
    changed();
}
/* ---------- свайп по спектру: частоти тягнуться за пальцем ----------
 * Зауваження користувача: «тягнеш — і тягнуться частоти». Раніше кожен крок свайпу перестроював приймач (з калібруванням
 * ~20–30 мс) і картинка чекала нового знімка — рухалась ривками, а водоспад узагалі стояв. Тепер під час свайпу зсуваються
 * самі дані (спектр, піки, водоспад) на стільки бінів, на скільки змінилась частота, і шкала з ними — одразу, як карта під
 * пальцем; приймач перестроюється, коли палець зупинився (знімки доповнюють відкрите з краю) і після відпускання. */
static void shift_view(int nb) {
    if (!nb) return;
    int k = nb > 0 ? nb : -nb;
    if (k >= NBINS) {for (int x = 0; x < NBINS; x++) spec[x] = peak[x] = NAN; memset(wf, 0, WF_H * NBINS); return;}
    if (nb > 0) { /* частота вгору — усе їде ліворуч, справа відкривається нове */
        memmove(spec, spec + k, (NBINS - k) * sizeof(float)); memmove(peak, peak + k, (NBINS - k) * sizeof(float));
        for (int x = NBINS - k; x < NBINS; x++) spec[x] = peak[x] = NAN;
        for (int r = 0; r < WF_H; r++) {uint8_t *row = wf + r * NBINS; memmove(row, row + k, NBINS - k); memset(row + NBINS - k, 0, k);}
    } else {
        memmove(spec + k, spec, (NBINS - k) * sizeof(float)); memmove(peak + k, peak, (NBINS - k) * sizeof(float));
        for (int x = 0; x < k; x++) spec[x] = peak[x] = NAN;
        for (int r = 0; r < WF_H; r++) {uint8_t *row = wf + r * NBINS; memmove(row + k, row, NBINS - k); memset(row, 0, k);}
    }
}
static void pan_to(float mhz) { /* показ — на частоту mhz (ціле МГц) з даними, зсунутими відносно початку свайпу */
    long f = lroundf(mhz);
    if (f < PANO_LO_MHZ) f = PANO_LO_MHZ;
    if (f > PANO_HI_MHZ) f = PANO_HI_MHZ;
    if (!u2 || (unsigned)f == cfg.freq) return;
    float bw = sv_bin_mhz(pan_freq0, cfg.span, 1) - sv_bin_mhz(pan_freq0, cfg.span, 0); /* МГц на бін */
    int total = (int)lroundf(((float)f - (float)pan_freq0) / bw);
    shift_view(total - u2->pan_bins);
    u2->pan_bins = total;
    cfg.freq = (unsigned)f; dirty_axis = true; marker_px = -1;
    u2->pan_active = true; u2->pan_move_us = esp_timer_get_time();
}
static void pan_end(void) { /* палець відпущено: гетеродин не на сітці 20 МГц (горб у центрі, як у retune), приймач — сюди */
    if (!u2 || !u2->pan_active) return;
    if (cfg.freq % 20 == 0 && cfg.freq + 1 <= PANO_HI_MHZ) pan_to((float)cfg.freq + 1);
    u2->pan_active = false;
    sdr_local_tune(cfg.freq); dirty_axis = true; changed();
}
static void bset(int i, str_id_t s, int key) { bottom[i] = (cp_button_t){T(s), key, NULL}; }
static void bottom_layout(void) {
    nbottom = NBOTTOM;
    for (int i = 0; i < NBOTTOM; i++) bottom[i] = (cp_button_t){"", 0, NULL};
    bset(0, S_B_BACK, K_NAVBACK); /* «Назад» на кожній сторінці — туди, звідки прийшли; головний екран — «Ще…» → «Головне меню» */
    switch (cfg.page) {
    case PAGE_SPEC: bset(1, S_B_LEFT, ','); bset(2, S_B_RIGHT, '/'); bset(3, S_BTN_LISTEN, 'l'); bset(4, S_B_MORE, K_MORE);
        snprintf(lbl_l, sizeof(lbl_l), "−%u %s", steps[cfg.step], T(S_MHZ)); snprintf(lbl_r, sizeof(lbl_r), "+%u %s", steps[cfg.step], T(S_MHZ));
        bottom[1].label = lbl_l; bottom[2].label = lbl_r; break;
    case PAGE_PANO: bset(1, S_BTN_CLEAR, 'x'); bset(2, pano_paused() ? S_BTN_RESUME : S_BTN_PAUSE, ' '); bset(3, S_BTN_SPEC, 'S'); bset(4, S_B_MORE, K_MORE); break; /* стан — на кнопці */
    case PAGE_CHAN: bset(1, S_BTN_NETS, 'w'); bset(2, S_BTN_INTERF, 'I'); bset(3, S_BTN_RESET, 'R'); bset(4, S_B_MORE, K_MORE); break;
    case PAGE_INTERF: bset(1, S_B_AGAIN, 'G'); bset(2, S_B_UP, K_UP); bset(3, S_B_DOWN, K_DOWN); bset(4, S_B_MORE, K_MORE); bottom[2].label = ""; bottom[3].label = ""; break;
    case PAGE_WIFI: bset(1, S_B_UP, K_UP); bset(2, S_B_DOWN, K_DOWN); bottom[1].label = ""; bottom[2].label = ""; break;
    case PAGE_NETS: bset(1, S_B_AGAIN, 'w'); bset(2, S_B_UP, K_UP); bset(3, S_B_DOWN, K_DOWN); bset(4, S_B_MORE, K_MORE); bottom[2].label = ""; bottom[3].label = ""; break;
    case PAGE_NETSIG: bset(1, sniff ? S_BTN_TONE_ON : S_BTN_TONE, 'n'); bset(4, S_B_MORE, K_MORE); break; /* на кнопці видно, чи звук увімкнено */
    case PAGE_DEV: /* перелік: «Стежити» за найближчим; стеження: позначка місця й тон (на кнопці — чи ввімкнено) */
        if (devsig_tracking()) {bset(1, S_B_MARK, K_DEV_MARK); bset(2, devsig_tone_on() ? S_BTN_TONE_ON : S_BTN_TONE, K_DEV_TONE);}
        else bset(1, S_B_FOLLOW, K_DEV_FOLLOW);
        bset(4, S_B_MORE, K_MORE); break;
    case PAGE_HUNT: bset(1, lock_mhz > 0 ? S_BTN_UNLOCK : S_BTN_LOCK, 'L'); bset(2, sniff ? S_BTN_TONE_ON : S_BTN_TONE, 'n'); bset(3, S_BTN_SPEC, 'S'); bset(4, S_B_MORE, K_MORE); break;
    case PAGE_DECODE: bset(1, S_BTN_MODE, 'M'); bset(2, decode_page_mode() == 4 ? S_BTN_RANGE : S_BTN_CHANNEL, 'c'); bset(3, S_BTN_CLEAR, 'x'); bset(4, S_B_MORE, K_MORE); break;
    case PAGE_EXT: bset(1, S_BTN_MODULE, K_EXT_TYPEPICK); bset(2, S_BTN_PROBE, 'P'); bset(3, S_BTN_SCANRSSI, 'A'); bset(4, S_B_MORE, K_MORE); break; /* «Модуль» — список, не перебір */
    case PAGE_SET: if (u2 && u2->set_group) bset(0, S_B_BACK, K_UPNAV); /* у групі — «Назад» до списку груп */
        bset(1, S_B_UP, K_UP); bset(2, S_B_DOWN, K_DOWN); bset(3, S_BTN_HELP, K_HELP); bottom[1].label = ""; bottom[2].label = ""; break;
    case PAGE_CARD:
        if (card_page_viewing()) { /* перегляд файла: сусідні файли, видалити, на весь екран / пара знімка IQ */
            bset(1, S_B_PREV, K_CV_PREV); bset(2, S_B_NEXT, K_CV_NEXT); bset(3, S_B_DELETE, K_CV_DEL);
            if (cv_kind() == CV_IMG) bset(4, S_B_FULL, K_CV_FULL);
            else if (card_page_pair() >= 0) bset(4, strstr(card_page_sel_name(), ".CS8") ? S_B_DESC : S_BTN_SPEC, K_CV_PAIR);
            break;
        }
        bset(1, S_B_UP, K_UP); bset(2, S_B_DOWN, K_DOWN); bset(3, S_B_DELETE, K_CV_DEL); bset(4, S_B_MORE, K_MORE); bottom[1].label = ""; bottom[2].label = ""; break;
    case PAGE_HELP: bset(1, S_B_UP, K_UP); bset(2, S_B_DOWN, K_DOWN); bottom[1].label = ""; bottom[2].label = ""; break;
    default: nbottom = 1;
    }
}
/* Аркуш «Ще…» поточної сторінки: значення — повзунками й перемикачами з усіма варіантами (міняються тут же, аркуш
 * лишається відкритим), далі дії й переходи, останнім — «Головне меню». */
static void sheet_build(void) {
    char v[64];
    rows_n = 0;
    if (u2) u2->sheet_title = NULL;
    radd(K_INFO, H_INFO, "%s", T(S_R_INFO));
    switch (cfg.page) {
    case PAGE_SPEC:
        radd(K_FREQ, H_FREQ, "%s", T(S_R_FREQ));
        radd(K_PRESETS, H_PRESETS, "%s", T(S_R_PRESETS));
        ctl_row(CTL_STEP, S_C_STEP); ctl_row(CTL_SPAN, S_C_SPAN); ctl_row(CTL_GAINMODE, S_C_GAINMODE); ctl_row(CTL_GAINLVL, S_C_GAINLVL);
        radd(' ', H_PAUSE, "%s", T(S_R_PAUSE)); rkind(RK_TOGGLE, paused);          /* так/ні — видно на перемикачі, аркуш не закривається */
        radd('r', H_AUTOSCALE, "%s", T(S_R_AUTOSCALE)); rkind(RK_ACT, 0);          /* дії — на місці, у шапці — що сталось */
        radd('i', H_RECORD, "%s", T(S_R_RECORD)); rkind(RK_ACT, 0);
        radd('j', H_SCAN, "%s", T(S_R_SCAN));
        radd('O', H_PANO, "%s", T(S_R_PANO)); radd('H', H_HUNT, "%s", T(S_R_HUNT)); radd('C', H_CHAN, "%s", T(S_R_CHAN));
        radd(K_SETGRP + 2, H_SETG_RX, "%s", T(S_R_RXSET)); /* ширина прийому, згладжування, піки, позначка — у налаштуваннях приймача */
        break;
    case PAGE_PANO: radd(K_OCC, H_OCC, "%s", T(S_R_OCC)); rkind(RK_TOGGLE, pano_occ_view());
        radd('C', H_CHAN, "%s", T(S_R_CHAN)); radd('H', H_HUNT, "%s", T(S_R_HUNT)); radd('I', H_INTERF, "%s", T(S_R_INTERF)); radd('t', H_SERIES, "%s", T(S_R_SERIES)); break;
    case PAGE_CHAN: radd('R', H_RESET_SURVEY, "%s", T(S_R_RESET_SURVEY)); rkind(RK_ACT, 0);
        radd('S', H_SPEC, "%s", T(S_R_SPEC)); radd('H', H_HUNT, "%s", T(S_R_HUNT)); radd('I', H_INTERF, "%s", T(S_R_INTERF)); break;
    case PAGE_INTERF: radd('f', H_LOGCSV, "%s", T(S_R_LOGCSV)); rkind(RK_ACT, 0); radd('S', H_SPEC, "%s", T(S_R_SPEC)); radd('w', H_NETS, "%s", T(S_R_NETS)); break;
    case PAGE_NETS: radd(K_W_CHAN, H_W_CHAN, "%s", T(S_W_CHAN)); radd(K_W_INTERF, H_W_INTERF, "%s", T(S_W_INTERF)); break;
    case PAGE_DEV: radd(K_DEV_CLEAR, H_DV_CLEAR, "%s", T(S_R_DEV_CLEAR)); rkind(RK_ACT, 0); radd(K_W_NETS, H_W_NETS, "%s", T(S_W_NETS)); break;
    case PAGE_CARD: radd('i', H_RECORD, "%s", T(S_R_RECORD)); rkind(RK_ACT, 0); radd('J', H_SHOT, "%s", T(S_R_SHOT));
        radd('Q', H_REFRESH, "%s", T(S_R_REFRESH)); rkind(RK_ACT, 0);
        radd(K_WIPE_ASK, H_WIPE, "%s", T(S_R_WIPE)); break; /* спершу питання; «Ні» повертає сюди */
    case PAGE_HUNT: ctl_row(CTL_GAINMODE, S_C_GAINMODE); ctl_row(CTL_GAINLVL, S_C_GAINLVL);
        radd(K_FREQ, H_FREQ, "%s", T(S_R_FREQ)); radd(K_PRESETS, H_PRESETS, "%s", T(S_R_PRESETS)); radd('C', H_CHAN, "%s", T(S_R_CHAN)); radd('I', H_INTERF, "%s", T(S_R_INTERF)); radd('l', H_LISTEN, "%s", T(S_R_LISTEN)); break;
    case PAGE_DECODE: radd(' ', H_PAUSE, "%s", T(S_R_PAUSE)); rkind(RK_TOGGLE, decode_page_paused());
        if (decode_page_mode() == 1) {radd('F', H_AFC, T(S_R_AFC), decode_page_afc_on() ? T(S_ON) : T(S_OFF), decode_page_offset_khz()); rkind(RK_TOGGLE, decode_page_afc_on());} /* АПЧ — лише «Bluetooth — швидко» */
        radd(K_DEC_DIAG, H_DEC_DIAG, "%s", T(S_DEC_DIAG_T)); radd('S', H_SPEC, "%s", T(S_R_SPEC)); radd('H', H_HUNT, "%s", T(S_R_HUNT)); break;
    case PAGE_EXT: {
        int t = ext_page_type();
        radd('K', H_PACKETS, "%s", T(S_R_PACKETS)); radd('u', H_REMOTES, "%s", T(S_R_REMOTES));
        if (ext_band_count() > 0) ctl_row(CTL_EXTBAND, S_C_EXTBAND);            /* діапазони модуля — усі видно */
        if (t == EXT_SX127X || t == EXT_SX126X || t == EXT_SX128X) {           /* набір LoRa — списком (назви довгі) */
            int p = ext_lora_preset_cur();
            if (p >= 0 && ctl_text(CTL_EXTPRESET, p, v, sizeof(v))[0]) radd(K_EXT_PRESETPICK, H_PRESET, T(S_R_PRESET_V), v);
            else radd(K_EXT_PRESETPICK, H_PRESET, "%s", T(S_R_PRESET));
        }
        radd('x', H_STOP, "%s", T(S_R_STOP)); rkind(RK_ACT, 0); break;
    }
    }
    radd(K_HOME, H_HOME, "%s", T(S_R_HOME)); /* на головний екран — з будь-якої сторінки */
    sheet_set_k(own_rows, rows_n, u2 ? u2->row_kind : NULL, u2 ? u2->row_set : NULL);
}
/* Вибір зі списку — для того, що не вміщається перемикачем у рядок (модуль, набір LoRa, режим прийому): усі варіанти,
 * поточний — з галочкою; дотик — вибрати. hints — сірі пояснення варіантів (NULL — без них). */
static void ctl_picker_rows(int id, const hint_id_t *hints) {
    char v[64];
    int n = ctl_count(id), cur = ctl_get(id);
    rows_n = 0;
    for (int i = 0; i < n && rows_n < LIST_MAX; i++) {
        if (!ctl_text(id, i, v, sizeof(v))[0]) continue; /* варіант не для цього випадку (набір LoRa іншого діапазону) */
        radd(K_PICK_GEN + i, hints ? hints[i] : H_NONE, "%s%s", i == cur ? sym(&f16, 0x2713, "✓ ", "* ") : "", v);
    }
    sheet_set(own_rows, rows_n);
}
static void ctl_picker(int id, str_id_t title, const hint_id_t *hints) {
    ctl_picker_rows(id, hints);
    if (u2) {u2->pick_ctl = (uint8_t)id; u2->pick_title = title; u2->pick_hints = hints; u2->sheet_title = T(title);}
    sheet_show(); status_line[0] = 0;
}
static void set_page(int p) {
    ui_stage = "set_page";
    if (u2 && p != cfg.page) { /* журнал для «Назад» */
        if (p == PAGE_HOME) u2->nav_n = 0;
        else if (!u2->nav_back) {
            if (u2->nav_n && (u2->nav[u2->nav_n - 1] & 31) == p) u2->nav_n--; /* знову туди, звідки прийшли, — це крок назад, а не вперед */
            else if (cfg.page != PAGE_HOME) {
                if (u2->nav_n == NAV_N) {memmove(u2->nav, u2->nav + 1, NAV_N - 1); u2->nav_n--;}
                u2->nav[u2->nav_n++] = (uint8_t)(cfg.page | (cfg.page == PAGE_SET ? u2->set_group << 5 : 0));
            }
        }
    }
    sheet_open = false; kp_active = false; info_open = false;
    if (u2) {u2->back_sheet = 0; u2->sheet_more = 0;}
    if (p == PAGE_HUNT) level_peak = -200;
    if (p != PAGE_HUNT) {lock_mhz = 0; hunt_source = false;}
    if (p == PAGE_HUNT && !hunt_hist) hunt_hist = heap_caps_malloc(60 * sizeof(float), MALLOC_CAP_SPIRAM);
    if (cfg.page == PAGE_DECODE && p != PAGE_DECODE) {decode_page_leave(); sdr_local_tune(cfg.freq);}
    if (cfg.page == PAGE_EXT && p != PAGE_EXT) ext_page_leave();
    if (cfg.page == PAGE_CARD && p != PAGE_CARD) card_page_close(); /* буфери перегляду — звільнити */
    if (cfg.page == PAGE_DEV && p != PAGE_DEV) devsig_leave();     /* приймач — знову знімкам; тон і світлодіод вимкнути */
    if (u2) u2->cv_full = 0;
    if (cfg.page == PAGE_CAL && p != PAGE_CAL) cal_page_leave();
    if ((cfg.page == PAGE_INTERF || cfg.page == PAGE_PANO) && p != cfg.page) {sdr_local_tune(cfg.freq); apply_filter();}
    if (p == PAGE_DECODE) decode_page_enter();
    if (p == PAGE_EXT) ext_page_enter();
    if (p == PAGE_CAL) cal_page_enter(first_cal);
    if (p == PAGE_PANO) {pano_enter(); sdr_local_set_bandwidth(255);}
    if (p == PAGE_INTERF) {interf_enter(true); interf_set_mychan(u2 && u2->my_have ? u2->my_chan : 0); sdr_local_set_bandwidth(255);} /* свіжі (до 2 хв) рядки лишаються — «Назад» із Шукача */
    if (cfg.page == PAGE_NETSIG && p != PAGE_NETSIG) {cp_led_set(0, 0, 0); if (sniff) cp_audio_tone(0, 0);}
    if (p == PAGE_CARD) card_page_enter();
    if (p == PAGE_DEV && cfg.page != PAGE_DEV) devsig_enter();
    if (cfg.page == PAGE_PANO && p != PAGE_PANO) sd_series_abort();
    if (p == PAGE_CHAN && cfg.page != PAGE_CHAN) reset_survey();
    if (p == PAGE_SET && cfg.page != PAGE_SET && u2) u2->set_group = 0; /* у налаштування — завжди зі списку груп */
    if (p == PAGE_SET || p == PAGE_HELP || p == PAGE_WIFI || p == PAGE_NETS || p == PAGE_INTERF || p == PAGE_DECODE || p == PAGE_DEV) sc_reset(&set_sc, 0);
    cfg.page = (uint8_t)p;
    if (p == PAGE_CHAN || p == PAGE_SPEC || p == PAGE_HUNT) apply_filter();
    if (p == PAGE_NETS && (nnets < 0 || esp_timer_get_time() - nets_at > 30000000)) nets_scan_start(); /* список старший за 30 с — оновити */
    bottom_layout();
    restart_view();
    changed();
}
static void save_now(void) {
    nvs_handle_t h;
    if (nvs_open("es3c28p", NVS_READWRITE, &h) == ESP_OK) {nvs_set_blob(h, "cfg", &cfg, sizeof(cfg)); nvs_commit(h); nvs_close(h);}
}

/* ---------- гачки слухання і сканера ---------- */
/* «Слухати», свайп-підстройка: риска частоти на спектрі їде за пальцем (перемальовуємо, лише коли зсунулась на піксель) */
void cp_ui_listen_mark(unsigned khz) {
    int px = (int)lroundf(px_of_mhz(khz / 1000.0f)), old = listen_mark ? (int)lroundf(px_of_mhz(listen_mark / 1000.0f)) : -1;
    listen_mark = khz;
    if (px != old && !cp_ui_overlay()) draw_spectrum();
}
void cp_ui_frozen(unsigned listen_khz) {
    listen_mark = listen_khz;
    if (cp_ui_overlay()) return; /* сканер біжить під відкритим аркушем — спектр не малювати поверх (після закриття слухання намалює все) */
    full_redraw = true;
    draw_axis();
    draw_spectrum();
}
float *cp_ui_pano(unsigned lo_khz, unsigned hi_khz) {
    if (!pano_hi) {user_ref = cfg.ref_db; user_range = cfg.range_db;}
    pano_lo = lo_khz; pano_hi = hi_khz;
    return spec;
}
void cp_ui_pano_scale(const float *db) { sv_autoscale(db, NBINS, scratch, &cfg.ref_db, &cfg.range_db); }
void cp_ui_resume(bool host) {
    listen_mark = 0;
    if (pano_hi) {
        pano_hi = pano_lo = 0;
        cfg.ref_db = user_ref; cfg.range_db = user_range;
        for (int x = 0; x < NBINS; x++) spec[x] = peak[x] = NAN;
        paused = false;
    }
    sdr_local_tune(host ? sdr_local_freq() : cfg.freq);
    apply_filter();
    memset(wf, 0, WF_H * NBINS);
    listen_sheet = NULL; nlisten_sheet = 0;
    if (home_after_leave) set_page(PAGE_HOME);
    else if (u2 && u2->listen_from != PAGE_SPEC) nav_back(); /* «Назад» — туди, звідки ввімкнули «Слухати» (головний, Шукач…) */
    else set_page(PAGE_SPEC);
    home_after_leave = false;
    next_frame = 0;
    if (sniff && !cp_audio_start()) sniff = false;
    sniff_cycles = -1;
}
void cp_ui_bottom(const cp_button_t *b, int n) {
    nbottom = n > NBOTTOM ? NBOTTOM : n;
    for (int i = 0; i < nbottom; i++) bottom[i] = b[i];
    for (int i = nbottom; i < NBOTTOM; i++) bottom[i] = (cp_button_t){"", 0, NULL};
    nbottom = NBOTTOM;
    draw_bottom_bar();
}
void cp_ui_sheet(const cp_button_t *rows, int n, const uint8_t *kinds, const uint8_t *aux) {
    listen_sheet = rows; nlisten_sheet = n;
    if (u2) {u2->lsheet_kinds = kinds; u2->lsheet_aux = aux;}
}
bool cp_ui_overlay(void) { return sheet_open || kp_active || info_open; }

static void say_speaker_failed(void) {
    snprintf(note_buf, NOTE_N, T(S_NOTE_SPEAKER), (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA)); /* без статичного буфера: BSS впритул до кільця */
    say(note_buf);
}
static void listen(void) {
    if (!isfinite(spec[0])) {measure(); measure(); autoscale(); auto_ref = false; dirty_axis = true;}
    int mb = marker_bin();
    float mhz = cfg.marker && isfinite(spec[mb]) ? column_mhz(marker_px >= 0 ? marker_px : mb * W / NBINS) : (float)cfg.freq;
    cp_audio_volume(cfg.volume);
    if (u2) u2->listen_from = cfg.page;
    if (cfg.page != PAGE_SPEC) set_page(PAGE_SPEC);
    if (!cp_listen_enter((unsigned)lroundf(mhz * 1000), false)) say_speaker_failed();
    restart_view();
}
static void scan(void) {
    cp_audio_volume(cfg.volume);
    if (u2) u2->listen_from = cfg.page;
    if (cfg.page != PAGE_SPEC) set_page(PAGE_SPEC);
    if (!cp_listen_enter(cfg.freq * 1000u, true)) say_speaker_failed();
    restart_view();
}
static void sniff_update(void) {
    uint16_t hist[64] = {0};
    float top = -200;
    for (int x = 0; x < NBINS; x++) {
        if (!isfinite(spec[x])) return;
        int bin = (int)((spec[x] + 140) / 2);
        hist[bin < 0 ? 0 : bin > 63 ? 63 : bin]++;
        if (spec[x] > top) top = spec[x];
    }
    int bin = 0;
    for (unsigned seen = 0; bin < 63 && (seen += hist[bin]) < NBINS / 2; bin++) {}
    float snr = top - (bin * 2 - 140);
    int cycles = snr < 6 ? 0 : 2 + (int)((snr - 6) / 3);
    if (cycles > 23) cycles = 23;
    if (cycles != sniff_cycles) {sniff_cycles = cycles; cp_audio_tone((unsigned)cycles * CP_AUDIO_RATE / 240, 6000);}
}
static void reset_cfg(void) {
    nvs_handle_t h;
    if (nvs_open("es3c28p", NVS_READWRITE, &h) == ESP_OK) { /* калібрування "tcal2" — ні */
        nvs_erase_key(h, "cfg"); nvs_erase_key(h, "dec"); nvs_erase_key(h, "quiet"); nvs_erase_key(h, "mynet"); nvs_commit(h); nvs_close(h);
    }
    decode_page_load();
    if (u2) {u2->quiet = false; u2->my_have = false;}
    uint8_t page = cfg.page;
    typeof(cfg) d = {2437, 0, 3, 0, 1, 2, PAGE_HOME, 80, 75, -1, -20, 70, 1, 1, 0, 0, 0};
    cfg = d; cfg.page = page; ui_lang = 0;
    cp_lcd_backlight(cfg.bright); cp_audio_volume(cfg.volume); cp_lcd_flip(false); cp_touch_flip(false);
    sdr_local_set_gain(-1); apply_filter(); retune(cfg.freq);
    say(T(S_RESET_DONE)); restart_view(); save_at = 0;
}

/* Канали одним дотиком: найуживаніші канали протоколів 2,4 ГГц — без вводу частоти (за вивченням Web ESP SDR, 30.11).
 * Wi-Fi n = 2407+5n; рекламні BLE 37/38/39; Zigbee k = 2405+5(k−11); nRF24 n = 2400+n. */
static const struct { const char *brand; uint8_t ch, grp; uint16_t mhz; } presets[] = {
    {"Wi-Fi", 1, 0, 2412}, {"Wi-Fi", 6, 0, 2437}, {"Wi-Fi", 11, 0, 2462}, {"Wi-Fi", 13, 0, 2472},
    {"Bluetooth", 37, 1, 2402}, {"Bluetooth", 38, 1, 2426}, {"Bluetooth", 39, 1, 2480},
    {"Zigbee", 11, 2, 2405}, {"Zigbee", 15, 2, 2425}, {"Zigbee", 20, 2, 2450}, {"Zigbee", 25, 2, 2475}, {"Zigbee", 26, 2, 2480},
    {"nRF24", 2, 3, 2402}, {"nRF24", 26, 3, 2426}, {"nRF24", 50, 3, 2450}, {"nRF24", 76, 3, 2476},
};
#define NPRESETS (int)(sizeof(presets) / sizeof(presets[0]))
static void preset_rows(void) {
    static const hint_id_t hint[4] = {H_PS_WIFI, H_PS_BLE, H_PS_ZIG, H_PS_NRF};
    rows_n = 0;
    for (int i = 0; i < NPRESETS; i++) {
        bool cur = abs((int)cfg.freq - (int)presets[i].mhz) <= 1; /* retune зсуває кратні 20 МГц на +1 */
        radd(K_PRESET + i, hint[presets[i].grp], "%s%s %u · %u %s", cur ? sym(&f16, 0x2713, "✓ ", "* ") : "",
             presets[i].brand, (unsigned)presets[i].ch, (unsigned)presets[i].mhz, T(S_MHZ));
    }
    sheet_set(own_rows, rows_n);
}
/* Декодер: списки «Що слухати?» і «Який канал?» — усі варіанти, поточний з галочкою. */
static void dec_pick_rows(bool chan) {
    rows_n = 0;
    if (!chan) {
        static const uint8_t order[5] = {1, 0, 2, 3, 4}; /* «Bluetooth — швидко» першим (рекомендовано), пульти — останнім */
        static const hint_id_t hints[5] = {H_DM_SNAP, H_DM_CONT, H_DM_ZIG, H_DM_LORA, H_DM_REMOTE};
        for (int i = 0; i < 5; i++) {
            int m = order[i];
            radd(K_PICK_MODE + m, hints[m], "%s%s", m == decode_page_mode() ? sym(&f16, 0x2713, "✓ ", "* ") : "", T(m == 4 ? S_DMN_REMOTE : (str_id_t)(S_DMN_SNAP + m)));
        }
    } else if (decode_page_mode() == 4) { /* пульти: вибір діапазону свіпу — пресети + ручні межі */
        char lab[48]; int lo = decode_page_sweep_lo(), hi = decode_page_sweep_hi();
        bool full = lo == 1840 && hi == 2720, b24 = lo == 2400 && hi == 2483;
        radd(K_PICK_CHAN,     H_DEC_CH_AUTO, "%s%s", full ? sym(&f16, 0x2713, "✓ ", "* ") : "", T(S_RC_RANGE_FULL));
        radd(K_PICK_CHAN + 1, H_NONE,        "%s%s", b24  ? sym(&f16, 0x2713, "✓ ", "* ") : "", T(S_RC_RANGE_24));
        snprintf(lab, sizeof lab, T(S_RC_RANGE_LO), (unsigned)lo); radd(K_RC_LO, H_NONE, "%s", lab);
        snprintf(lab, sizeof lab, T(S_RC_RANGE_HI), (unsigned)hi); radd(K_RC_HI, H_NONE, "%s", lab);
    } else {
        char lab[40]; int sel = decode_page_chan_sel(), nch = decode_page_chan_count();
        radd(K_PICK_CHAN, H_DEC_CH_AUTO, "%s%s", sel < 0 ? sym(&f16, 0x2713, "✓ ", "* ") : "", T(S_DEC_CH_AUTO));
        for (int i = 0; i < nch; i++) {decode_page_chan_label(i, lab, sizeof(lab)); radd(K_PICK_CHAN + 1 + i, H_NONE, "%s%s", sel == i ? sym(&f16, 0x2713, "✓ ", "* ") : "", lab);}
    }
    sheet_set(own_rows, rows_n);
}
/* Клавіша зі сторінки, аркуша або від хоста (KEY/KEYCODE): прив'язки Cardputer плюс клавіші сторінок. */
static void key(int k) {
    if (cfg.page == PAGE_EXT && ext_page_key(k)) {content_dirty = true; if (k == 'P' || k == 'A' || k == 'K') {cp_touch_flush(); down = false; pressed_btn = -1;} return;}
    if (cfg.page == PAGE_CAL && cal_page_key(k)) return;
    if (cfg.page == PAGE_CARD && card_page_key(k)) {content_dirty = true; return;}
    if (host_now && (k == 'l' || k == 'j' || k == 'n')) {say(T(S_NOTE_HOST_BUSY)); return;}
    if (sdr_local_wifi_scanning() && (k == 'l' || k == 'j')) {say(T(S_BUSY_WIFI)); return;} /* радіо зайняте скануванням */
    /* налаштування: групи, «Назад» до груп, «−»/«+», підтвердження скидання */
    if (u2 && ((k > K_SETGRP && k <= K_SETGRP + 3) || k == K_UPNAV)) {
        if (cfg.page != PAGE_SET) set_page(PAGE_SET); /* «Налаштування приймача» з «Ще…» Спектра — одразу в групу; «Назад» поверне на Спектр */
        u2->set_group = k == K_UPNAV ? 0 : (uint8_t)(k - K_SETGRP);
        sc_reset(&set_sc, 0); bottom_layout(); restart_view(); return;
    }
    if (k == K_NAVBACK) {
        if (cfg.page == PAGE_CARD && card_page_viewing()) {card_page_close(); bottom_layout(); restart_view(); return;} /* з перегляду — до переліку */
        if (cfg.page == PAGE_DEV && devsig_tracking()) {devsig_unfollow(); sc_reset(&set_sc, 0); bottom_layout(); restart_view(); return;} /* зі стеження — до переліку */
        nav_back(); return;
    }
    /* Модулі: тип і набір LoRa — списком (було — перебір по колу наосліп) */
    if (k == K_EXT_TYPEPICK || (k == 'N' && cfg.page == PAGE_EXT)) {ctl_picker(CTL_EXTTYPE, S_PICK_MODULE, NULL); return;}
    if (k == K_EXT_PRESETPICK) {ctl_picker(CTL_EXTPRESET, S_PICK_PRESET, NULL); return;}
    if (k >= K_PICK_GEN && k < K_PICK_GEN + LIST_MAX) {if (u2) ctl_set(u2->pick_ctl, k - K_PICK_GEN); bottom_layout(); restart_view(); return;}
    /* розділ Wi-Fi */
    if (k == K_INFO_ACT) {if (u2) netsig_start(u2->card_bssid, u2->card_ssid, u2->card_chan); return;}
    if (k == K_INFO_ACT2) { /* картка мережі: «Це моя» / «Не моя» (картка лишається відкритою, підтвердження — у шапці) */
        if (!u2 || !info_open) return;
        if (is_mine(u2->card_bssid)) {u2->my_have = false; wifi_prefs_save(); say(T(S_MYNET_FORGOT));}
        else {mynet_set(u2->card_bssid, u2->card_ssid, u2->card_chan); say(T(S_MYNET_SAVED));}
        u2->info_act2_label = is_mine(u2->card_bssid) ? T(S_ACT_NOTMINE) : T(S_ACT_MINE);
        draw_bottom_bar(); return;
    }
    if (k == K_W_NETS) {if (u2) u2->nets_pick = 0; set_page(PAGE_NETS); return;}
    if (k == K_W_CHAN) {set_page(PAGE_CHAN); return;}
    if (k == K_W_INTERF) {set_page(PAGE_INTERF); return;}
    if (k == K_W_HUNT) {set_page(PAGE_INTERF); interf_pick(true); return;}
    if (k == K_W_SIGNAL) { /* своя мережа вибрана — одразу стежити за нею; інакше — вибрати (і запам'ятати як свою) */
        if (u2 && u2->my_have) netsig_start(u2->my_bssid, u2->my_ssid, u2->my_chan);
        else if (u2 && u2->ns_have) set_page(PAGE_NETSIG);
        else {if (u2) u2->nets_pick = 1; set_page(PAGE_NETS);}
        return;
    }
    if (k == K_W_MYNET) {if (u2) u2->nets_pick = 2; set_page(PAGE_NETS); return;}
    if (k == K_W_FORGET) {if (u2 && u2->my_have) {u2->my_have = false; wifi_prefs_save(); say(T(S_MYNET_FORGOT)); sc_reset(&set_sc, 0); content_dirty = true;} return;}
    if (k == K_W_QUIET) {if (u2) {u2->quiet = !u2->quiet; wifi_prefs_save(); content_dirty = true;} return;}
    if (k == K_W_REPORT) {wifi_report(); return;}
    /* Декодер: списки вибору замість перебору наосліп, технічні подробиці */
    if (cfg.page == PAGE_DECODE && (k == 'M' || k == K_DEC_MODEPICK || k == 'c' || k == K_DEC_CHANPICK)) {
        bool ch = k == 'c' || k == K_DEC_CHANPICK;
        dec_pick_rows(ch); if (u2) u2->sheet_title = T(ch ? (decode_page_mode() == 4 ? S_DEC_PICK_RANGE : S_DEC_PICK_CHAN) : S_DEC_PICK_MODE); sheet_show(); status_line[0] = 0; return;
    }
    if (cfg.page == PAGE_DECODE && k >= K_PICK_MODE && k < K_PICK_MODE + 5) {decode_page_set_mode(k - K_PICK_MODE); bottom_layout(); restart_view(); return;} /* лише на сторінці: рушій живе лише там */
    if (cfg.page == PAGE_DECODE && k >= K_PICK_CHAN && k <= K_PICK_CHAN + 16) {decode_page_set_chan(k - K_PICK_CHAN - 1); restart_view(); return;}
    if (k == K_OCC && cfg.page == PAGE_PANO) {pano_occ_toggle(); content_dirty = true; return;}
    if (k == K_PRESETS) {preset_rows(); if (u2) u2->sheet_title = T(S_PRESETS_T); sheet_show(); status_line[0] = 0; return;}
    if (k >= K_PRESET && k < K_PRESET + NPRESETS) { /* канал зі списку: Спектр (чи Шукач) одразу на ньому */
        int i = k - K_PRESET;
        if (cfg.page != PAGE_SPEC && cfg.page != PAGE_HUNT) set_page(PAGE_SPEC);
        retune(presets[i].mhz);
        snprintf(note_buf, NOTE_N, "%s %u · %u %s", presets[i].brand, (unsigned)presets[i].ch, (unsigned)presets[i].mhz, T(S_MHZ));
        say(note_buf);
        return;
    }
    if (cfg.page == PAGE_DECODE && (k == K_RC_LO || k == K_RC_HI)) {if (sheet_open) sheet_hide(); kp_open(k == K_RC_LO ? 2 : 3); return;} /* задати межі свіпу пультів */
    if (k == K_DEC_DIAG) {if (u2) {decode_page_diag(u2->dyn_text, sizeof(u2->dyn_text)); info_show_dyn(T(S_DEC_DIAG_T), 0, NULL);} return;}
    /* Розумний дім */
    if (k == K_DEV_FOLLOW) {if (devsig_follow(-1)) {bottom_layout(); restart_view();} else say(T(S_DV_NOSUG)); return;}
    if (k == K_DEV_MARK) {devsig_mark(note_buf, NOTE_N); say(note_buf); return;}
    if (k == K_DEV_TONE) {if (!devsig_tone(!devsig_tone_on())) say_speaker_failed(); bottom_layout(); draw_bottom_bar(); return;}
    if (k == K_DEV_CLEAR) {devsig_clear(); say(T(S_DV_CLEARED)); return;}
    /* Картка: перегляд файлів на самому пристрої */
    if (k == K_CV_PREV || k == K_CV_NEXT) {
        if (!card_page_view_rel(k == K_CV_PREV ? -1 : 1)) say(T(k == K_CV_PREV ? S_CV_FIRST : S_CV_LAST));
        sc_reset(&set_sc, 0); bottom_layout(); restart_view(); return;
    }
    if (k == K_CV_PAIR) {int i = card_page_pair(); if (i >= 0) card_page_open(i); sc_reset(&set_sc, 0); bottom_layout(); restart_view(); return;}
    if (k == K_CV_FULL) {if (u2 && cv_kind() == CV_IMG) u2->cv_full = 1; return;}
    if (k == K_CV_DEL) { /* видалити вибраний — спершу питання (було — одразу) */
        if (card_page_files() <= 0 || !u2) return;
        rows_n = 0;
        radd(K_CV_DELYES, card_page_pair() >= 0 ? H_DEL_PAIR : H_DEL_ONE, "%s", T(S_R_DEL_YES));
        radd(K_BACK, H_RESET_NO, "%s", T(S_R_RESET_NO));
        sheet_set(own_rows, rows_n);
        snprintf(u2->del_title, sizeof(u2->del_title), T(S_CV_DEL_T), card_page_sel_name());
        u2->sheet_title = u2->del_title;
        sheet_show(); status_line[0] = 0; return;
    }
    if (k == K_CV_DELYES) {card_page_delete_sel(); sc_reset(&set_sc, 0); bottom_layout(); restart_view(); return;}
    if (k == K_WIPE_YES) {card_page_wipe(); bottom_layout(); restart_view(); return;}
    if (k == K_WIPE_ASK) { /* «Очистити все» — питання з відповідями, як «Скинути налаштування» (було — «вибрати двічі») */
        int n = card_page_files();
        if (n <= 0) {say(T(S_CARD_NOFILES)); return;}
        rows_n = 0;
        radd(K_WIPE_YES, H_WIPE_YES, T(S_R_WIPE_YES), n);
        radd(K_BACK, H_RESET_NO, "%s", T(S_R_RESET_NO));
        sheet_set(own_rows, rows_n);
        if (u2) u2->sheet_title = T(S_CARD_WIPE_T);
        sheet_show(); status_line[0] = 0; return;
    }
    if (k == K_RESET_ASK) {
        rows_n = 0;
        radd(K_RESETCFG, H_RESET_YES, "%s", T(S_R_RESET_YES));
        radd(K_BACK, H_RESET_NO, "%s", T(S_R_RESET_NO));
        sheet_set(own_rows, rows_n);
        if (u2) u2->sheet_title = T(S_RESET_ASK);
        sheet_show(); status_line[0] = 0; return;
    }
    unsigned step = steps[cfg.step];
    switch (k) {
    case ',': case CP_KEY_LEFT: retune(cfg.freq - step); break;
    case '/': case CP_KEY_RIGHT: retune(cfg.freq + step); break;
    case ';': case CP_KEY_UP: cfg.step = (uint8_t)((cfg.step + 1) % NSTEPS); changed(); bottom_layout(); full_redraw = true; break;
    case '.': case CP_KEY_DOWN: cfg.step = (uint8_t)((cfg.step + NSTEPS - 1) % NSTEPS); changed(); bottom_layout(); full_redraw = true; break;
    case '1': case '2': case '3': case '4': case '5': case '6': case '7': case '8': case '9': retune(2412 + 5 * (unsigned)(k - '1')); break;
    case '0': retune(2472); break;
    case 's': cfg.span = (uint8_t)((cfg.span + 1) % 3); dirty_axis = true; changed(); apply_filter();
        for (int x = 0; x < NBINS; x++) {spec[x] = NAN; peak[x] = NAN;} break;
    case 'g': cfg.gain = cfg.gain < 0 ? (int8_t)(sdr_local_gain_max() / 2) : -1;
        sdr_local_set_gain(cfg.gain); changed(); say(cfg.gain < 0 ? T(S_NOTE_GAIN_AGC) : T(S_NOTE_GAIN_MAN)); break;
    case '-': case '=': {
        int g = cfg.gain < 0 ? (int)sdr_local_gain_max() / 2 : cfg.gain;
        g += k == '=' ? 2 : -2;
        if (g < 0) g = 0;
        if (g > (int)sdr_local_gain_max()) g = (int)sdr_local_gain_max();
        cfg.gain = (int8_t)g; sdr_local_set_gain(g); changed(); break;
    }
    case 'b': cfg.filter = (uint8_t)((cfg.filter + 1) % 3); apply_filter(); changed(); break;
    case 'r': auto_ref = true; say(T(S_NOTE_AUTOSCALE)); break;
    case '[': cfg.ref_db = (int8_t)(cfg.ref_db - 5); dirty_axis = true; changed(); break;
    case ']': if (cfg.ref_db < 20) cfg.ref_db = (int8_t)(cfg.ref_db + 5); dirty_axis = true; changed(); break;
    case 'a': cfg.avg = (uint8_t)((cfg.avg + 1) & 3); changed(); break;
    case 'p': cfg.peak_hold = !cfg.peak_hold; changed(); break;
    case 'm': cfg.marker = !cfg.marker; changed(); break;
    case 'd': cfg.dc_fix = !cfg.dc_fix; changed(); break;
    case ' ': if (cfg.page == PAGE_DECODE) decode_page_key(k); else if (cfg.page == PAGE_PANO) {pano_key(k); bottom_layout(); draw_bottom_bar();} else paused = !paused; break; /* «Пауза»/«Далі» на кнопці */
    case 'o': cfg.flip = !cfg.flip; cp_lcd_flip(cfg.flip); cp_touch_flip(cfg.flip); restart_view(); changed(); break;
    case 'B': cfg.bright = cfg.bright >= 100 ? 20 : cfg.bright + 20; cp_lcd_backlight(cfg.bright); changed(); break;
    case 'V': cfg.volume = cfg.volume >= 100 ? 10 : cfg.volume + 15; if (cfg.volume > 100) cfg.volume = 100; cp_audio_volume(cfg.volume); changed(); break;
    case 'h': case '?': case K_HELP: set_page(PAGE_HELP); return;
    case 'S': set_page(PAGE_SPEC); break;
    case 'C': set_page(PAGE_CHAN); break;
    case 'H': set_page(PAGE_HUNT); break;
    case 'E': set_page(PAGE_SET); break;
    case 'D': set_page(PAGE_DECODE); break;
    case 'X': set_page(PAGE_EXT); break;
    case 'Y': case K_CAL: first_cal = false; set_page(PAGE_CAL); break;
    case 'I': set_page(PAGE_INTERF); break;
    case 'O': set_page(PAGE_PANO); break;
    case 'w': /* мережі навколо: пошук штатним драйвером фоном (повторний натиск під час пошуку нічого не додає) */
        if (cfg.page != PAGE_NETS) {if (u2) u2->nets_pick = false; set_page(PAGE_NETS);}
        nets_scan_start();
        break;
    case 'y': cp_scan_set_band(!cp_scan_band_id); say(cp_scan_band_id ? T(S_L_BAND_FULL) : T(S_L_BAND_ISM)); break;
    case 'c': case 'x': if (cfg.page == PAGE_DECODE) decode_page_key(k); else if (cfg.page == PAGE_PANO) pano_key(k); break;
    case 'M': case 'F': if (cfg.page == PAGE_DECODE) {decode_page_key(k); content_dirty = true; full_redraw = true;} break; /* режим декодера, АПЧ */
    case 'G': if (cfg.page == PAGE_INTERF) interf_key(k); break;
    case 'R': reset_survey(); say(T(S_NOTE_SURVEY)); break;
    case 'L': lock_mhz = lock_mhz > 0 ? 0 : sv_bin_mhz(cfg.freq, cfg.span, (float)top_bin); level_peak = -200; bottom_layout(); draw_bottom_bar(); break; /* «Фіксув.»/«Відпуст.» */
    case 'l': listen(); break;
    case 'j': scan(); break;
    case 'n':
        sniff = !sniff;
        if (sniff && !cp_audio_start()) {sniff = false; say_speaker_failed();}
        if (!sniff) cp_audio_stop();
        sniff_cycles = -1;
        bottom_layout(); draw_bottom_bar(); /* «Тон ✓» — видно, що звук увімкнено */
        break;
    case 'W': cfg.lang = !cfg.lang; ui_lang = cfg.lang; bottom_layout(); restart_view(); changed(); break;
    case 'Z': draw_splash(); hold_until = esp_timer_get_time() + 3000000; restart_view(); break;
    case 'q': save_now(); esp_restart(); break;
    case K_UP: case K_DOWN:
        if (cfg.page == PAGE_SET || cfg.page == PAGE_HELP || cfg.page == PAGE_WIFI || cfg.page == PAGE_NETS || cfg.page == PAGE_INTERF || cfg.page == PAGE_DECODE) {
            sc_page(&set_sc, k == K_UP ? -1 : 1); content_dirty = true;
            if (cfg.page == PAGE_INTERF) interf_scroll(sc_pos(&set_sc));
            if (cfg.page == PAGE_DECODE) decode_page_scroll(sc_pos(&set_sc));
        }
        else if (cfg.page == PAGE_CARD) {card_page_key(k == K_UP ? 'U' : 'u'); content_dirty = true;}
        break;
    case K_CARD: set_page(PAGE_CARD); break;
    case 'i': { /* знімок IQ на картку: поточна частота й огляд (інші сторінки перестроюють приймач самі); 'F' — АПЧ декодера */
        char nm[16];
        sdr_local_tune(cfg.freq);
        if (sd_write_iq(spans[cfg.span].divider, cfg.page == PAGE_SPEC ? "spectrum" : "ui", nm, sizeof(nm))) snprintf(note_buf, NOTE_N, T(S_SD_SAVED), nm, (unsigned long)((sd_last_bytes() + 1023) / 1024));
        else snprintf(note_buf, NOTE_N, T(S_SD_FAIL), sd_error_text());
        say(note_buf);
        if (cfg.page == PAGE_CARD) card_page_refresh();
        break;
    }
    case 'J': { /* знімок екрана на картку (також довгий дотик шапки на будь-якій сторінці) */
        char nm[16];
        if (sd_write_screen(nm, sizeof(nm))) snprintf(note_buf, NOTE_N, T(S_SD_SAVED), nm, (unsigned long)((sd_last_bytes() + 1023) / 1024));
        else snprintf(note_buf, NOTE_N, T(S_SD_FAIL), sd_error_text());
        say(note_buf);
        if (cfg.page == PAGE_CARD) card_page_refresh();
        break;
    }
    case 'f': if (cfg.page == PAGE_INTERF) { /* звіт перешкод у INTF.CSV на картці */
        int r = interf_log_csv();
        if (r >= 0) snprintf(note_buf, NOTE_N, T(S_SD_LOGGED), "INTF.CSV", r); else snprintf(note_buf, NOTE_N, T(S_SD_FAIL), sd_error_text());
        say(note_buf);
    } break;
    case 't': if (cfg.page == PAGE_PANO) sd_series_begin(); break;
    case K_BATSAVE: cfg.bat_save = (uint8_t)((cfg.bat_save + 1) % 5); changed(); break;
    case K_NOP: break;
    case K_RESETCFG: reset_cfg(); break;
    case K_USB: info_show(TX_USB); return;
    }
    content_dirty = true;
}
/* Перемикач чи дія з «Ще…» сторінки: виконати й лишити аркуш відкритим — новий стан видно на перемикачі,
 * що сталось — у шапці (повідомлення самої дії або «✓ <назва>»). */
static void sheet_act(int r) {
    int k = sheet_rows[r].key, pg = cfg.page, kind = u2 && u2->sheet_kinds ? u2->sheet_kinds[r] : RK_NAV;
    char lab[NOTE_N - 4]; /* «✓ » + назва — у буфер повідомлення шапки */
    snprintf(lab, sizeof(lab), "%s", sheet_rows[r].label ? sheet_rows[r].label : ""); utf8_cut(lab);
    int64_t nu = note_until, cu = 0, cu2 = 0;
    if (pg == PAGE_CARD) card_page_note(&cu);
    keylog_add(k);
    key(k);
    if (!sheet_open || cfg.page != pg) return; /* дія сама перейшла деінде */
    const char *cn = pg == PAGE_CARD ? card_page_note(&cu2) : NULL;
    if (cn && cu2 != cu) {snprintf(note_buf, NOTE_N, "%s", cn); say(note_buf);} /* повідомлення картки (воно під аркушем) — у шапку */
    else if (kind == RK_ACT && note_until == nu) {snprintf(note_buf, NOTE_N, "%s%s", sym(&f16, 0x2713, "✓ ", "* "), lab); say(note_buf);}
    sheet_build(); if (u2) u2->sheet_more = 1;
    sc_set_max(&sheet_sc, list_total_h(nsheet, u2 ? u2->sheet_kinds : NULL) - CONTENT_H);
    draw_sheet(); draw_bottom_bar();
}
/* «Ще…» поточного екрана (сторінки чи «Слухати»); pos — прокрутка (повернення туди ж, де був). */
static void more_show(int pos) {
    if (cp_listen_active()) {if (!listen_sheet) return; sheet_set_k(listen_sheet, nlisten_sheet, u2 ? u2->lsheet_kinds : NULL, u2 ? u2->lsheet_aux : NULL);}
    else {sheet_build(); if (!nsheet) return;}
    sheet_show_at(pos);
    if (u2) u2->sheet_more = cp_listen_active() ? 2 : 1;
}
static void deliver_k(int k);
/* Клавіша з кнопки чи рядка: службові — тут, решта — слуханню (якщо грає) або сторінці. */
static void deliver(int k) {
    keylog_add(k);
    if (u2 && u2->cv_full) {u2->cv_full = 0; restart_view();}
    if (k == K_BACK) { /* вибір чи пояснення, відкриті з «Ще…», повертають у «Ще…» (туди, звідки прийшли), решта — на сторінку */
        int back = u2 && (info_open || sheet_open) ? u2->back_sheet : 0;
        if (info_open) info_hide(); else if (sheet_open) sheet_hide();
        if (u2) u2->back_sheet = 0;
        if (back && back == (cp_listen_active() ? 2 : 1)) more_show(u2->more_pos);
        return;
    }
    if (k == K_PGUP || k == K_PGDN) {if (info_open) {sc_page(&info_sc, k == K_PGUP ? -1 : 1); draw_info();} return;}
    if (info_open && k != K_INFO_ACT2) info_hide(); /* «Це моя» / «Не моя» лишає картку відкритою — видно, що кнопка перемкнулась */
    uint8_t from = 0;
    if (sheet_open) {if (u2) {from = u2->sheet_more; if (from) u2->more_pos = sc_pos(&sheet_sc);} sheet_hide();}
    if (u2 && !info_open) u2->back_sheet = 0;
    deliver_k(k);
    if (u2 && from && (info_open || sheet_open)) u2->back_sheet = from; /* з «Ще…» відкрили вибір чи пояснення */
}
static void deliver_k(int k) {
    if (k == K_INFO) {info_show(page_text()); return;}
    if (k == K_MORE) {more_show(0); return;}
    if (k == K_HOME) {
        if (cp_listen_active()) {home_after_leave = true; cp_key_push('l');}
        else set_page(PAGE_HOME);
        return;
    }
    if (k == K_NAVBACK && cp_listen_active()) {cp_key_push('l'); return;} /* «Назад» зі слухання — туди, звідки його ввімкнули */
    if (k == CP_KEY_LMODEPICK) { /* режим прийому — список з поясненнями, а не перебір по колу */
        static const hint_id_t h[4] = {H_LM_NFM, H_LM_AM, H_LM_WFM, H_LM_CW};
        ctl_picker(CTL_LMODE, S_PICK_LMODE, h); return;
    }
    if (k >= K_PICK_GEN && k < K_PICK_GEN + LIST_MAX && cp_listen_active()) {if (u2) ctl_set(u2->pick_ctl, k - K_PICK_GEN); return;}
    if (k == K_FREQ) {kp_open(cp_listen_active() ? 1 : 0); return;}
    if (cp_listen_active()) cp_key_push(k); else key(k);
}

/* ---------- жести ---------- */
/* Дотик шапки (значок «?» малий для пальця — зоною є вся шапка): пояснення цього екрана; на головному — «Довідка»;
 * коли пояснення відкрите («×») — закрити. Працює і під час слухання. */
static void header_tap(void) {
    int st = cp_ui_badge_state();
    if (!st) return;
    if (st == 2) {deliver(K_BACK); return;}
    if (cfg.page == PAGE_HOME && !cp_listen_active()) {if (sheet_open) sheet_hide(); set_page(PAGE_HELP); return;}
    deliver(K_INFO);
}
static void on_tap(int x, int y) {
    if (kp_active) {kp_tap(x, y); return;}
    if (y < STATUS_H) {header_tap(); return;}
    if (info_open) return;
    if (sheet_open) { /* закривають аркуш лише переходи й «Назад»; значення, перемикачі, дії й вибір — на місці, з видимим результатом */
        const uint8_t *kinds = u2 ? u2->sheet_kinds : NULL, *aux = u2 ? u2->sheet_aux : NULL;
        int ry, r = list_hit_k(nsheet, kinds, sc_pos(&sheet_sc), y, CONTENT_H, &ry);
        if (r < 0) return; /* дотик повз рядки нічого не закриває */
        int kind = kinds ? kinds[r] : RK_NAV, k = sheet_rows[r].key;
        if ((kind == RK_SEG || kind == RK_SLIDER) && aux) { /* значення міняється тут же — аркуш лишається відкритим, видно результат */
            if (ctl_touch(aux[r], kind, x, ry)) {draw_sheet(); if (!cp_listen_active()) draw_bottom_bar();}
            return;
        }
        if (kind == RK_TOGGLE && k == CP_KEY_CTL && aux) {keylog_add(k); ctl_set(aux[r], !ctl_get(aux[r])); draw_sheet(); return;} /* сканер «Слухати» */
        if ((kind == RK_TOGGLE || kind == RK_ACT) && !cp_listen_active()) {sheet_act(r); return;}
        if (kind == RK_INFO || !k || k == K_NOP) return;
        if (k >= K_PICK_GEN && k < K_PICK_GEN + LIST_MAX && u2) { /* список вибору: галочка переходить на вибране, список лишається */
            keylog_add(k);
            ctl_set(u2->pick_ctl, k - K_PICK_GEN);
            if (!cp_listen_active()) {bottom_layout(); content_dirty = true;}
            ctl_picker_rows(u2->pick_ctl, u2->pick_hints); draw_sheet(); draw_bottom_bar(); return;
        }
        if (cfg.page == PAGE_DECODE && !cp_listen_active() && ((k >= K_PICK_MODE && k < K_PICK_MODE + 5) || (k >= K_PICK_CHAN && k <= K_PICK_CHAN + 16))) {
            keylog_add(k); /* режим і канал декодера — так само */
            bool ch = k >= K_PICK_CHAN;
            if (ch) decode_page_set_chan(k - K_PICK_CHAN - 1); else decode_page_set_mode(k - K_PICK_MODE);
            bottom_layout(); content_dirty = true;
            dec_pick_rows(ch); draw_sheet(); draw_bottom_bar(); return;
        }
        deliver(k);
        return;
    }
    if (cp_listen_active()) return;
    switch (cfg.page) {
    case PAGE_HOME: {int t = hit_tile(x, y); if (t >= 0) {if (tiles[t].page < 0) listen(); else set_page(tiles[t].page);} break;}
    case PAGE_SPEC: if (y >= SPEC_Y && y < INFO_Y) {marker_px = marker_px == x ? -1 : x; cfg.marker = 1;} break;
    case PAGE_HUNT: if (y >= CONTENT_Y && y < INFO_Y) key('L'); break;
    case PAGE_INTERF: { /* дотик по джерелу — Шукач, зафіксований на ньому; «Назад» поверне сюди з тими самими рядками */
        float lo, hi; int kind, r = interf_row_at(y);
        if (r >= 0 && interf_get(r, &lo, &hi, &kind)) {
            float f = (lo + hi) / 2, w = hi - lo;
            if (u2) u2->hunt_name = T(wt_if_name(kind));
            set_page(PAGE_HUNT); lock_mhz = f; level_peak = -200; hunt_source = true; hunt_n = 0;
            if (w <= 3.0f) {cfg.span = 2; cfg.freq = (unsigned)lroundf(f) + 2; sdr_local_tune(cfg.freq);} /* вузьке джерело: огляд 16 МГц, LO осторонь */
            else {cfg.span = 0; cfg.freq = BAND_MHZ; sdr_local_tune(BAND_MHZ);}
            apply_filter();
            if (!sniff) {sniff = cp_audio_start(); sniff_cycles = -1;}
            bottom_layout(); restart_view(); /* «Назад» замість «Меню» — до Перешкод */
        }
        break;
    }
    case PAGE_WIFI: {wifi_rows(); int r = list_hit(rows_n, sc_pos(&set_sc), y); if (r >= 0) deliver(own_rows[r].key); break;}
    case PAGE_DECODE: { /* рядок — картка з підписаними полями */
        int r = decode_page_row_at(y);
        if (r >= 0 && u2 && decode_page_detail(r, u2->dyn_title, sizeof(u2->dyn_title), u2->dyn_text, sizeof(u2->dyn_text)) > 0) {
            char t[40]; snprintf(t, sizeof(t), "%s", u2->dyn_title); info_show_dyn(t, 0, NULL);
        }
        break;
    }
    case PAGE_NETS: { /* мережа — картка з порадами й «Стежити»; у режимі вибору своєї — одразу стежити */
        nets_rows();
        int r = list_hit_a(rows_n, sc_pos(&set_sc), y, LISTAREA_H);
        if (r < 0 || !u2 || nnets <= 0) break;
        const wifi_ap_record_t *a = &nets[u2->net_order[r]];
        if (u2->nets_pick == 2) {mynet_set(a->bssid, (const char *)a->ssid, a->primary); u2->nets_pick = 0; set_page(PAGE_WIFI); say(T(S_MYNET_SAVED)); break;}
        if (u2->nets_pick) { /* із «Сила сигналу моєї мережі»: вибрана й стає «моєю», якщо своєї ще немає */
            bool first = !u2->my_have;
            if (first) mynet_set(a->bssid, (const char *)a->ssid, a->primary);
            netsig_start(a->bssid, (const char *)a->ssid, a->primary);
            if (first) say(T(S_MYNET_SAVED));
            break;
        }
        int crowded = 0;
        for (int i = 0; i < nnets; i++) if (abs(nets[i].primary - a->primary) <= 4) crowded++;
        memcpy(u2->card_bssid, a->bssid, 6); snprintf(u2->card_ssid, sizeof(u2->card_ssid), "%s", (const char *)a->ssid); u2->card_chan = a->primary;
        wt_net_card(a, crowded, u2->dyn_text, sizeof(u2->dyn_text));
        info_show_dyn2(a->ssid[0] ? (const char *)a->ssid : T(S_U_HIDDEN), K_INFO_ACT, T(S_ACT_FOLLOW),
                       K_INFO_ACT2, is_mine(a->bssid) ? T(S_ACT_NOTMINE) : T(S_ACT_MINE));
        break;
    }
    case PAGE_PANO: if (y >= CONTENT_Y && y < INFO_Y) {unsigned f = pano_tap_mhz(x); set_page(PAGE_SPEC); retune(f);} break; /* лише по графіку */
    case PAGE_DEV: { /* дотик по картці «Поруч» чи рядку — стежити за цим пристроєм */
        int r = devsig_tap(y);
        if (r != -1 && devsig_follow(r == -2 ? -1 : r)) {bottom_layout(); restart_view();}
        break;
    }
    case PAGE_CARD: /* дотик по файлу — відкрити; по картинці — на весь екран */
        if (card_page_viewing()) {if (cv_kind() == CV_IMG && y >= CONTENT_Y && y < INFO_Y && u2) u2->cv_full = 1;}
        else {int i = card_page_tap(x, y); if (i >= 0 && card_page_open(i)) {sc_reset(&set_sc, 0); bottom_layout(); restart_view();}}
        content_dirty = true; break;
    case PAGE_SET: {
        settings_rows();
        int ry, r = list_hit_k(rows_n, u2 ? u2->row_kind : NULL, sc_pos(&set_sc), y, CONTENT_H, &ry);
        if (r < 0) break;
        int kind = u2 ? u2->row_kind[r] : RK_NAV;
        if (kind == RK_SEG || kind == RK_SLIDER) {if (ctl_touch(u2->row_set[r], kind, x, ry)) content_dirty = true;} /* дотик до варіанта чи місця на смужці */
        else deliver(own_rows[r].key);
        break;
    }
    case PAGE_HELP: {help_rows(); int r = list_hit(rows_n, sc_pos(&set_sc), y); if (r >= 0) info_show(ui_help_order[r]); break;}
    default: break;
    }
}
static void on_long(int x, int y) {
    if (y < STATUS_H) return; /* шапка: знімок екрана — утриманням 1,5 с (cp_ui_poll), коротший дотик — «?» */
    if (kp_active || sheet_open || info_open || cp_listen_active()) return;
    if (cfg.page == PAGE_HOME) { /* утримання плитки — опис розділу простими словами */
        int t = hit_tile(x, y);
        if (t >= 0) {int pt = pressed_tile; pressed_tile = -1; if (pt >= 0) draw_tile(pt); info_show(tiles[t].text);}
        return;
    }
    if (cfg.page == PAGE_SPEC && y >= SPEC_Y && y < INFO_Y) {retune((unsigned)lroundf(column_mhz(x))); say(T(S_NOTE_RETUNED));}
    else if (cfg.page == PAGE_CHAN) reset_survey();
}
/* Повзунок під пальцем (налаштування чи аркуш «Ще…»): ведення вздовж смужки — значення наживо. */
static bool ctl_drag(void) {
    const uint8_t *kinds = NULL, *aux = NULL;
    int n = 0, scroll = 0;
    if (kp_active || info_open) return false;
    if (sheet_open) {kinds = u2 ? u2->sheet_kinds : NULL; aux = u2 ? u2->sheet_aux : NULL; n = nsheet; scroll = sc_pos(&sheet_sc);}
    else if (cfg.page == PAGE_SET && !cp_listen_active()) {settings_rows(); kinds = u2 ? u2->row_kind : NULL; aux = u2 ? u2->row_set : NULL; n = rows_n; scroll = sc_pos(&set_sc);}
    if (!kinds || !aux) return false;
    int ry, r = list_hit_k(n, kinds, scroll, down_y, CONTENT_H, &ry);
    if (r < 0 || kinds[r] != RK_SLIDER) return false;
    if (ctl_touch(aux[r], RK_SLIDER, cur_x, ry)) {if (sheet_open) draw_sheet(); else draw_settings();}
    return true;
}
static void on_drag(int dx, int dy) {
    if (ctl_drag()) return;
    if (kp_active || sheet_open || info_open) return;
    if (cp_listen_active()) { /* свайп по слуханню — точна підстройка частоти наживо */
        if (abs(dx) > abs(dy)) cp_listen_pan(-(int)lroundf(dx * (float)LISTEN_PAN_KHZ / W));
        return;
    }
    if (cfg.page == PAGE_SPEC && abs(dx) > abs(dy)) /* діапазон плавно сковзає за пальцем */
        pan_to((float)pan_freq0 - dx * view_mhz() / W);
}
static scroller_t *cur_scroller(void) {
    if (kp_active) return NULL;
    if (info_open) return &info_sc;
    if (sheet_open) return &sheet_sc;
    if (!cp_listen_active() && (cfg.page == PAGE_SET || cfg.page == PAGE_HELP || cfg.page == PAGE_WIFI || cfg.page == PAGE_NETS || cfg.page == PAGE_INTERF ||
                                cfg.page == PAGE_DECODE || (cfg.page == PAGE_CARD && cv_kind() == CV_TEXT) || (cfg.page == PAGE_DEV && !devsig_tracking()))) return &set_sc;
    return NULL;
}
static void on_drag_end(int dx, int dy) {
    if (sheet_open || info_open || kp_active) return;
    if (cp_listen_active()) {if (abs(dx) > abs(dy)) cp_listen_pan(-(int)lroundf(dx * (float)LISTEN_PAN_KHZ / W)); return;}
    if (cfg.page == PAGE_SPEC && abs(dx) > abs(dy)) {pan_to((float)pan_freq0 - dx * view_mhz() / W); note = NULL;}
    if (cfg.page == PAGE_SPEC) pan_end();
}
static void handle_event(const cp_touch_ev_t *ev) {
    int x = ev->x, y = ev->y;
    last_touch = esp_timer_get_time();
    /* економія батареї: дотик до погаслого екрана лише будить його і до відпускання нічого не натискає (як у радіо) */
    if (ev->type == CP_TOUCH_DOWN && dimmed) {dimmed = false; wake_only = true; cp_lcd_backlight(cfg.bright);}
    if (wake_only) {if (ev->type == CP_TOUCH_UP) wake_only = false; return;}
    if (u2 && u2->cv_full) {if (ev->type == CP_TOUCH_UP) {u2->cv_full = 0; restart_view();} down = false; return;} /* весь екран — будь-який дотик назад */
    if (cfg.page == PAGE_CAL && !kp_active && !sheet_open && !info_open && !cp_listen_active()) { /* калібрування бере дотики собі (без поправки) */
        int ux, uy; cp_touch_last_raw(&ux, &uy);
        int k = cal_page_event(ev->type, x, y, ux, uy);
        if (k == 'M') nav_back(); else if (k) cal_page_key(k); /* «Назад» з калібрування — туди, звідки прийшли (налаштування) */
        return;
    }
    scroller_t *sc = cur_scroller();
    switch (ev->type) {
    case CP_TOUCH_DOWN:
        down = true; long_done = dragging = scrolling = tap_blocked = false;
        if (cfg.page == PAGE_DEV) devsig_touch(); /* перелік не пересортовується з-під пальця */
        down_x = cur_x = x; down_y = cur_y = y; down_at = esp_timer_get_time();
        pan_freq0 = cfg.freq; if (u2) u2->pan_bins = 0;
        if (cp_listen_active()) cp_listen_pan_begin();
        pressed_btn = hit_bottom(x, y);
        pressed_tile = cfg.page == PAGE_HOME && !kp_active && !sheet_open && !info_open && !cp_listen_active() ? hit_tile(x, y) : -1;
        drag_sc = pressed_btn < 0 && sc && y >= CONTENT_Y && y < BOTTOM_Y ? sc : NULL;
        if (drag_sc) tap_blocked = sc_press(drag_sc, y, ev->ms);
        if (pressed_btn >= 0) draw_button(pressed_btn);
        if (pressed_tile >= 0) draw_tile(pressed_tile);
        break;
    case CP_TOUCH_MOVE:
        cur_x = x; cur_y = y;
        if (!down) break;
        if (!dragging && pressed_btn < 0 && (abs(x - down_x) > DRAG_PX || abs(y - down_y) > DRAG_PX)) {
            dragging = true;
            scrolling = drag_sc && drag_sc == sc && abs(y - down_y) >= abs(x - down_x);
            if (scrolling) sc_begin(drag_sc, y, ev->ms);
            if (pressed_tile >= 0) {int t = pressed_tile; pressed_tile = -1; draw_tile(t);}
        }
        if (dragging && scrolling && drag_sc != sc) {scrolling = false; drag_sc = NULL; break;} /* список закрили посеред жесту */
        if (dragging) {if (scrolling) sc_move(drag_sc, y, ev->ms); else on_drag(x - down_x, y - down_y);}
        break;
    case CP_TOUCH_UP:
        if (!down) break;
        down = false;
        if (pressed_btn >= 0) {
            int b = pressed_btn; pressed_btn = -1; draw_button(b);
            if (hit_bottom(x, y) == b) deliver(bar(b)->key);
            break;
        }
        if (pressed_tile >= 0) {int t = pressed_tile; pressed_tile = -1; if (!long_done && hit_tile(x, y) == t) on_tap(x, y); else draw_tile(t); break;}
        if (dragging) {if (scrolling) {if (drag_sc && drag_sc == sc) sc_release(drag_sc, ev->ms);} else on_drag_end(x - down_x, y - down_y);}
        else if (!long_done && !tap_blocked) on_tap(down_x, down_y);
        drag_sc = NULL;
        break;
    }
}
/* Прокрутка списку чи опису: такт 20 мс, незалежно від кадру сторінки. Під час слухання цикл інтерфейсу стоїть —
 * такт дає cp_ui_poll (інакше аркуш «Ще…» слухання не гортався: нижні рядки були недосяжні). */
static void scroll_tick(int64_t now) {
    scroller_t *scr = cur_scroller();
    if (!scr || !sc_busy(scr) || now - last_scroll_draw < 20000) return;
    last_scroll_draw = now;
    if (sc_tick(scr, (uint32_t)(now / 1000))) {
        if (scr == &info_sc) draw_info(); else if (scr == &sheet_sc) draw_sheet(); else if (cfg.page == PAGE_HELP) draw_help();
        else if (cfg.page == PAGE_WIFI) draw_wifi(); else if (cfg.page == PAGE_NETS) draw_nets_list();
        else if (cfg.page == PAGE_INTERF) {interf_scroll(sc_pos(scr)); interf_paint();}
        else if (cfg.page == PAGE_DECODE) {decode_page_scroll(sc_pos(scr)); decode_page_paint();}
        else if (cfg.page == PAGE_CARD) {cv_scroll(sc_pos(scr)); cv_paint();}
        else if (cfg.page == PAGE_DEV) {devsig_scroll(sc_pos(scr)); devsig_paint();} else draw_settings();
    }
}
bool cp_ui_animating(void) { scroller_t *s = cur_scroller(); return s && sc_busy(s); }
/* Події сенсора → дії. Викликається з циклу інтерфейсу та з listen.c перед читанням клавіш. */
void cp_ui_poll(void) {
    /* Кілька рухів пальця підряд — обробити лише останній: малювати на кожен крок (100 подій/с) не встигаємо, черга (32)
     * переповнювалась, губились і «палець опущено/піднято» — свайп відставав на секунди (вимір 19.10: 3,9 с у «Слухати»). */
    cp_touch_ev_t ev, nx;
    bool have = cp_touch_next(&ev);
    while (have) {
        bool more = cp_touch_next(&nx);
        if (more && ev.type == CP_TOUCH_MOVE && nx.type == CP_TOUCH_MOVE) {ev = nx; continue;}
        handle_event(&ev);
        if (!more) break;
        ev = nx;
    }
    if (down && !long_done && !dragging && pressed_btn < 0) {
        int64_t held = esp_timer_get_time() - down_at;
        if (down_y < STATUS_H) {if (held >= HDR_SHOT_US && !kp_active) {long_done = true; key('J');}} /* утримання шапки — знімок екрана на картку */
        else if (held >= LONG_US) {long_done = true; on_long(down_x, down_y);}
    }
    if (cp_listen_active()) { /* слухання: цикл інтерфейсу стоїть — прокрутку й шапку аркуша (назва, «що зроблено») веде цей виклик */
        scroll_tick(esp_timer_get_time());
        if (cp_ui_overlay()) draw_status(false); else status_line[0] = 0; /* аркуш закрили — шапку малює слухання; наступний аркуш — з нуля */
    }
}

/* ---------- гачки перевірки з хоста (receiver.c) ---------- */
/* Причини трьох останніх запусків — у пам'яті RTC (переживає програмні, сторожові й USB-скидання; це не внутрішня BSS):
 * відкриття порту саме скидає плату (причина 11 — USB), тож без цього причина справжнього перезапуску губилась.
 * UP? → boots=AABBCC (CC — нинішній запуск; 3 програмний, 4 падіння, 5/6/7 сторожі, 9 живлення, 11 USB, 15 зависання ЦП). */
RTC_NOINIT_ATTR static uint32_t boot_magic, boot_hist;
static void boot_hist_note(void) {
    if (boot_magic != 0xB0071910u) {boot_magic = 0xB0071910u; boot_hist = 0;}
    boot_hist = (boot_hist << 8) | ((uint32_t)esp_reset_reason() & 0xFFu);
}
/* «ключ=» у рядку SET — лише як ціле слово: інакше «vol=» знаходився всередині «lvol=» (і крок — усередині «lstep=») */
static const char *set_key(const char *s, const char *key) {
    for (const char *p = strstr(s, key); p; p = strstr(p + 1, key)) if (p == s || p[-1] == ' ') return p;
    return NULL;
}
void board_ui_tap(int x, int y, int hold_ms) { cp_touch_inject(x, y, hold_ms); }
void board_ui_drag(int x0, int y0, int x1, int y1, int ms) { cp_touch_inject_drag(x0, y0, x1, y1, ms); }
void board_ui_key(int k) { key_src = 1; deliver(k); key_src = 0; }
void board_ui_debug(const char *what, char *out, int n) {
    if (!strcmp(what, "UP?")) { /* живість: аптайм, причина скидання, такти й етап інтерфейсу, мінімум вільної пам'яті, чи є дамп */
        size_t cd_addr = 0, cd_size = 0;
        bool cd = esp_core_dump_image_get(&cd_addr, &cd_size) == ESP_OK;
        uint32_t rc = 0, rmax = sdr_local_recal_stats(&rc);
        unsigned tc, td, tt; decode_page_times(&tc, &td, &tt);
        snprintf(out, n, "UP ms=%llu reset=%d beats=%lu stage=%s page=%u listen=%d minfree=%u coredump=%d maxstep=%ums@%s recal=%ux%ums meas=%ums cmdgap=%ums boots=%06lx rc=%u/%u/%ums\n",
                 (unsigned long long)(esp_timer_get_time() / 1000), (int)esp_reset_reason(), ui_beats, ui_stage, cfg.page, cp_listen_active(),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), cd ? 1 : 0, (unsigned)(step_max_us / 1000), step_max_stage,
                 (unsigned)rc, (unsigned)(rmax / 1000), (unsigned)(meas_max_us / 1000), (unsigned)(sdr_local_cmdgap() / 1000),
                 (unsigned long)(boot_hist & 0xFFFFFFu), tc, td, tt);
        meas_max_us = 0;
        step_max_us = 0; step_max_stage = "-";
    } else if (!strcmp(what, "BAT?")) {
        cp_bat_status(out, n);
    } else if (!strncmp(what, "BATSIM ", 7)) { /* BATSIM відсотки заряджання (−1 — справжні), як batsim у радіо */
        int p = -1, c = -1;
        sscanf(what + 7, "%d %d", &p, &c);
        cp_bat_sim(p, c);
        snprintf(out, n, "OK\n");
    } else if (!strncmp(what, "SET ", 4)) { /* SET gain=N vol=N bright=N — повернути налаштування користувача після перевірок */
        const char *p;
        if ((p = set_key(what, "gain="))) {cfg.gain = (int8_t)atoi(p + 5); sdr_local_set_gain(cfg.gain);}
        if ((p = set_key(what, "vol="))) {cfg.volume = (uint8_t)atoi(p + 4); cp_audio_volume(cfg.volume);}
        if ((p = set_key(what, "bright="))) {cfg.bright = (uint8_t)atoi(p + 7); cp_lcd_backlight(cfg.bright);}
        if ((p = set_key(what, "lang="))) {cfg.lang = (uint8_t)(atoi(p + 5) & 1); ui_lang = cfg.lang;}
        if ((p = set_key(what, "filter=")) && atoi(p + 7) < 3) {cfg.filter = (uint8_t)atoi(p + 7); apply_filter();}
        if ((p = set_key(what, "avg="))) cfg.avg = (uint8_t)(atoi(p + 4) & 3);
        if ((p = set_key(what, "flip="))) {cfg.flip = (uint8_t)(atoi(p + 5) & 1); cp_lcd_flip(cfg.flip); cp_touch_flip(cfg.flip);}
        if ((p = set_key(what, "peak="))) cfg.peak_hold = (uint8_t)(atoi(p + 5) & 1);
        if ((p = set_key(what, "marker="))) cfg.marker = (uint8_t)(atoi(p + 7) & 1);
        if ((p = set_key(what, "dc="))) cfg.dc_fix = (uint8_t)(atoi(p + 3) & 1);
        if ((p = set_key(what, "step=")) && atoi(p + 5) < NSTEPS) cfg.step = (uint8_t)atoi(p + 5);
        if ((p = set_key(what, "span=")) && atoi(p + 5) < 3) {cfg.span = (uint8_t)atoi(p + 5); apply_filter();}
        if ((p = set_key(what, "batsave=")) && atoi(p + 8) < 5) cfg.bat_save = (uint8_t)atoi(p + 8);
        if ((p = set_key(what, "freq="))) {unsigned f = (unsigned)atoi(p + 5); if (f >= PANO_LO_MHZ && f <= PANO_HI_MHZ) retune(f);}
        if ((p = set_key(what, "ext="))) ext_page_set_type(atoi(p + 4)); /* вибраний модуль (стрес-тест його перебирає) */
        if ((p = set_key(what, "ref=")) && atoi(p + 4) >= -120 && atoi(p + 4) <= 20) {cfg.ref_db = (int8_t)atoi(p + 4); dirty_axis = true;} /* шкала графіка */
        if ((p = set_key(what, "range=")) && atoi(p + 6) >= 20 && atoi(p + 6) <= 120) {cfg.range_db = (int8_t)atoi(p + 6); dirty_axis = true;}
        /* налаштування «Слухати» (окремий запис NVS) */
        if ((p = set_key(what, "lmode="))) cp_listen_cfg_set(CTL_LMODE, atoi(p + 6));
        if ((p = set_key(what, "lvol="))) cp_listen_cfg_set(CTL_LVOL, atoi(p + 5));
        if ((p = set_key(what, "lsql="))) cp_listen_cfg_set(CTL_LSQL, atoi(p + 5));
        if ((p = set_key(what, "lstep="))) cp_listen_cfg_set(CTL_LSTEP, atoi(p + 6));
        /* сторінка (пульт на комп'ютері відкриває «Декодер» чи «Розумний дім» — прилад рахує, пульт малює); калібрування — ніколи */
        if ((p = set_key(what, "page="))) {int pg = atoi(p + 5); if (pg >= 0 && pg < PAGES && pg != PAGE_CAL && pg != cfg.page && !cp_listen_active()) set_page(pg);}
        bottom_layout(); changed(); restart_view();
        snprintf(out, n, "OK gain=%d vol=%u bright=%u lang=%u filter=%u avg=%u flip=%u peak=%u marker=%u dc=%u step=%u span=%u batsave=%u freq=%u\n",
                 cfg.gain, cfg.volume, cfg.bright, cfg.lang, cfg.filter, cfg.avg, cfg.flip, cfg.peak_hold, cfg.marker, cfg.dc_fix, cfg.step, cfg.span, cfg.bat_save, (unsigned)cfg.freq);
    } else if (!strncmp(what, "CALSET ", 7)) { /* CALSET valid xl xr yt yb — повернути калібрування користувача після перевірок */
        int v = 0, a = 0, bb = 0, c = 0, d = 0;
        if (sscanf(what + 7, "%d %d %d %d %d", &v, &a, &bb, &c, &d) == 5) {
            cp_touch_cal_t cal = {(uint8_t)(v ? 1 : 0), (int16_t)a, (int16_t)bb, (int16_t)c, (int16_t)d};
            cp_touch_set_cal(&cal, true);
            snprintf(out, n, "OK cal=%d:%d..%d/%d..%d\n", v, a, bb, c, d);
        } else snprintf(out, n, "ERR CALSET valid xl xr yt yb\n");
    } else if (!strncmp(what, "DEC ", 4)) { /* «Декодер» з пульта на комп'ютері: mode= chan= (−1 — усі по черзі) pause= afc= lo= hi= clear */
        const char *p;
        if (cfg.page != PAGE_DECODE && !cp_listen_active()) set_page(PAGE_DECODE); /* рушії — лише на своїй сторінці */
        if (cfg.page == PAGE_DECODE) {
            if ((p = set_key(what, "mode="))) decode_page_set_mode(atoi(p + 5));
            if ((p = set_key(what, "chan="))) decode_page_set_chan(atoi(p + 5));
            if ((p = set_key(what, "lo="))) decode_page_set_sweep_lo(atoi(p + 3));
            if ((p = set_key(what, "hi="))) decode_page_set_sweep_hi(atoi(p + 3));
            if ((p = set_key(what, "pause=")) && (atoi(p + 6) != 0) != decode_page_paused()) decode_page_key(' ');
            if ((p = set_key(what, "afc=")) && (atoi(p + 4) != 0) != decode_page_afc_on()) decode_page_key('F');
            if (set_key(what, "clear")) decode_page_key('x');
            bottom_layout(); restart_view();
        }
        snprintf(out, n, "OK page=%u mode=%d sel=%d paused=%d afc=%d lo=%d hi=%d\n", cfg.page, decode_page_mode(), decode_page_chan_sel(),
                 decode_page_paused() ? 1 : 0, decode_page_afc_on() ? 1 : 0, decode_page_sweep_lo(), decode_page_sweep_hi());
    } else if (!strncmp(what, "DEVC ", 5)) { /* «Розумний дім» з пульта: follow=aa:bb:… (або -1 — запропонований) unfollow mark clear tone=0/1 */
        const char *p;
        if (cfg.page != PAGE_DEV && !cp_listen_active()) set_page(PAGE_DEV);
        int k = snprintf(out, n, "OK");
        if (cfg.page == PAGE_DEV) {
            if ((p = set_key(what, "follow="))) {
                unsigned m[6]; int i = -1;
                if (sscanf(p + 7, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6) {uint8_t mac[6]; for (int j = 0; j < 6; j++) mac[j] = (uint8_t)m[j]; i = devsig_find(mac); if (i < 0) i = -9;}
                bool okf = i != -9 && devsig_follow(i);
                k += snprintf(out + k, n - k, " follow=%d", okf ? 1 : 0);
            }
            if (set_key(what, "unfollow") && devsig_tracking()) devsig_unfollow();
            if (set_key(what, "clear")) devsig_clear();
            if ((p = set_key(what, "tone="))) k += snprintf(out + k, n - k, " tone=%d", devsig_tone(atoi(p + 5) != 0) ? (devsig_tone_on() ? 1 : 0) : -1);
            if (set_key(what, "mark") && k < n - 8) {char nb[96]; int no = devsig_mark(nb, sizeof(nb)); k += snprintf(out + k, n - k, " mark=%d\t%s", no, nb);}
            bottom_layout(); restart_view();
        }
        snprintf(out + k, n - k, " page=%u trk=%d\n", cfg.page, devsig_tracking() ? 1 : 0);
    } else if (!strncmp(what, "MYNET", 5)) { /* «Моя мережа» спільна з пультом: MYNET? · MYNET aa:bb:… канал назва_hex · MYNET - (забути) */
        if (what[5] == ' ' && what[6] == '-') {if (u2) {u2->my_have = false; wifi_prefs_save();}}
        else if (what[5] == ' ') {
            unsigned m[6], ch = 0; char hx[70] = "";
            if (sscanf(what + 6, "%x:%x:%x:%x:%x:%x %u %68s", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5], &ch, hx) >= 7 && ch >= 1 && ch <= 14) {
                uint8_t b[6]; char ss[33] = "";
                for (int j = 0; j < 6; j++) b[j] = (uint8_t)m[j];
                for (int j = 0; j < 32 && hx[2 * j] && hx[2 * j + 1] && hx[0] != '-'; j++) {unsigned v; if (sscanf(hx + 2 * j, "%2x", &v) != 1) break; ss[j] = (char)v; ss[j + 1] = 0;}
                mynet_set(b, ss, (int)ch);
            }
        }
        if (u2 && u2->my_have) {
            char hx[68]; int k = 0;
            for (int j = 0; j < 32 && u2->my_ssid[j]; j++) k += snprintf(hx + k, sizeof(hx) - k, "%02x", (unsigned char)u2->my_ssid[j]);
            if (!k) {hx[0] = '-'; hx[1] = 0;}
            snprintf(out, n, "MYNET %02x:%02x:%02x:%02x:%02x:%02x %u %s\n", u2->my_bssid[0], u2->my_bssid[1], u2->my_bssid[2], u2->my_bssid[3], u2->my_bssid[4], u2->my_bssid[5], u2->my_chan, hx);
        } else snprintf(out, n, "MYNET none\n");
        content_dirty = true;
    } else if (!strcmp(what, "CDCLR")) {
        snprintf(out, n, "OK %d\n", (int)esp_core_dump_image_erase());
    } else if (!strcmp(what, "OCC?")) { /* зайнятість Панорами для пульта на комп'ютері */
        pano_occ_report(out, n);
    } else if (!strcmp(what, "DEV?")) { /* «Розумний дім»: пристрої поруч, канал, хто запропонований, стеження */
        devsig_debug(out, n);
    } else if (!strncmp(what, "NETS?", 5)) { /* NETS? [з якого] — мережі останнього пошуку «назва/канал/рівень» (за силою) — звірка з ноутбуком */
        int p = snprintf(out, n, "NETS %d:", nnets);
        for (int i = atoi(what + 5); nets && i >= 0 && i < nnets && p < n - 40; i++)
            p += snprintf(out + p, n - p, " %.18s/%d/%d", nets[i].ssid[0] ? (const char *)nets[i].ssid : "-", nets[i].primary, nets[i].rssi);
        snprintf(out + p, n - p, "\n");
    } else if (!strcmp(what, "DECDEMO")) { /* зразкові рядки Декодера (поточний режим) — перевірка екрана, коли поруч немає пристроїв */
        snprintf(out, n, "OK %d\n", decode_page_demo());
    } else if (!strcmp(what, "KEYS?")) {
        int p = snprintf(out, n, "KEYS %u:", keylog_n);
        for (unsigned i = keylog_n > 16 ? keylog_n - 16 : 0; keylog && i < keylog_n && p < n - 24; i++)
            p += snprintf(out + p, n - p, " %lu/%d/%u", (unsigned long)keylog[i % 16].ms, keylog[i % 16].key, keylog[i % 16].src);
        snprintf(out + p, n - p, "\n");
    } else if (!strcmp(what, "CFG?")) {
        snprintf(out, n, "CFG freq=%u span=%u step=%u gain=%d page=%u lang=%u avg=%u ref=%d range=%d bright=%u vol=%u filter=%u flip=%u peak=%u marker=%u dc=%u batsave=%u sheet=%d kp=%d info=%d dec=%d quiet=%d mynet=%d nsupd=%u nsms=%u ext=%d lmode=%d lvol=%d lsql=%d lstep=%d\n",
                 (unsigned)cfg.freq, cfg.span, cfg.step, cfg.gain, cfg.page, cfg.lang, cfg.avg, cfg.ref_db, cfg.range_db, cfg.bright, cfg.volume,
                 cfg.filter, cfg.flip, cfg.peak_hold, cfg.marker, cfg.dc_fix, cfg.bat_save, sheet_open, kp_active, info_open, decode_page_mode(),
                 u2 && u2->quiet, u2 && u2->my_have ? u2->my_chan : 0, u2 ? u2->ns_upd : 0, u2 ? u2->ns_scan_ms : 0, ext_page_type(),
                 cp_listen_cfg_get(CTL_LMODE), cp_listen_cfg_get(CTL_LVOL), cp_listen_cfg_get(CTL_LSQL), cp_listen_cfg_get(CTL_LSTEP));
    } else if (!strcmp(what, "CFGRESET")) {
        nvs_handle_t h;
        if (nvs_open("es3c28p", NVS_READWRITE, &h) == ESP_OK) {nvs_erase_all(h); nvs_commit(h); nvs_close(h);}
        snprintf(out, n, "OK\n");
        save_at = 0;
    } else if (!strcmp(what, "AUDIO?")) {
        cp_audio_status(out, n);
    } else if (!strcmp(what, "EXT?")) { /* сирі байти SPI з роз'ємів модуля — пошук несправності підключення */
        ext_diag(out, n);
    } else if (!strcmp(what, "HEAP?")) {
        snprintf(out, n, "HEAP internal %u (largest %u) dma %u (largest %u) psram %u c1stack_free %u\n",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), ring_capture_core1_stack_free());
    } else snprintf(out, n, "ERR debug\n");
}
/* Багаторядкові відповіді для пульта на комп'ютері: DECL? (перелік «Декодера»), DECD? N (картка рядка), DEVL? («Розумний дім»).
 * false — не наша команда. */
bool board_ui_lines(const char *what, bool (*emit)(const char *)) {
    if (!strcmp(what, "DECL?")) {decode_page_dump(emit); return true;}
    if (!strcmp(what, "DEVL?")) {devsig_dump(emit); return true;}
    if (!strncmp(what, "DECD? ", 6)) {
        char *title = heap_caps_malloc(64 + 2048 + 300, MALLOC_CAP_SPIRAM); /* у PSRAM: внутрішня пам'ять упритул до кільця приймача */
        if (!title) {emit("ERR nomem\nEND\n"); return true;}
        char *txt = title + 64, *ln = txt + 2048;      /* картка — до 2 КБ, як на екрані (dyn_text); з 1 КБ обрізалась картка пульта */
        int len = decode_page_detail(atoi(what + 6), title, 64, txt, 2048);
        snprintf(ln, 300, "DECD %d\t%s\n", len, len > 0 ? title : "");
        bool ok = emit(ln);
        char *end = txt + (len > 0 ? len : 0);
        for (char *a = txt; ok && a < end;) { /* текст — рядками «T …» (порожній рядок теж); задовгий — кількома, по цілій літері */
            char *e = memchr(a, '\n', (size_t)(end - a));
            if (!e) e = end;
            int l = (int)(e - a);
            if (l > 290) {l = 290; while (l > 0 && ((unsigned char)a[l] & 0xC0) == 0x80) l--;} /* абзац — цілим рядком (переносить пульт) */
            snprintf(ln, 300, "T %.*s\n", l, a);
            ok = emit(ln);
            a += l;
            if (a == e && e < end) a++; /* перехід рядка */
        }
        if (ok) emit("END\n");
        free(title);
        return true;
    }
    return false;
}
void board_ui_touch_raw(char *out, int n) { cp_touch_raw(out, n); }
const uint16_t *board_ui_screen(int *w, int *h) { *w = W; *h = H; return cp_lcd_shadow(); }

/* Заставка при ввімкненні: логотип «ЕФІР» (splash_logo.h, 112×156), назва й підказка про BOOT. */
static void draw_splash(void) {
    uint16_t *b = cp_lcd_strip();
    const int ex = (W - SPLASH_LOGO_W) / 2, ey = 30;
    for (int y0 = 0; y0 < H; y0 += CP_STRIP_H) {
        int h = H - y0 < CP_STRIP_H ? H - y0 : CP_STRIP_H;
        cp_fill(b, W, h, C_BG);
        for (int yy = 0; yy < h; yy++) {
            int sy = y0 + yy - ey;
            if (sy < 0 || sy >= SPLASH_LOGO_H) continue;
            memcpy(b + yy * W + ex, splash_logo + sy * SPLASH_LOGO_W, SPLASH_LOGO_W * 2);
        }
        const char *l1 = "ЕФІР", *l2 = "SDR-приймач 1,8–2,7 ГГц · ESP32-S3";
        cp_text(b, W, h, (W - cp_text_w(l1, &f16b)) / 2, 6 - y0, l1, C_YEL, &f16b);
        cp_text(b, W, h, (W - cp_text_w(l2, &f16)) / 2, 196 - y0, l2, C_TEXT, &f16);
        cp_text(b, W, h, (W - cp_text_w(T(S_HOLD_BOOT), &f12)) / 2, 222 - y0, T(S_HOLD_BOOT), C_DIM, &f12);
        cp_lcd_blit(0, y0, W, h, b);
    }
}

/* ---------- точки входу ---------- */
void board_ui_init(void) {
    boot_hist_note();
    /* Виводи екрана, підсвітки, I2C, INT/RST сенсора, SD, звуку, світлодіода й батареї — поза набором GPIO хоста. */
    esp_gpio_reserve(BIT64(1) | BIT64(4) | BIT64(5) | BIT64(6) | BIT64(7) | BIT64(8) | BIT64(9) | BIT64(10) |
                     BIT64(11) | BIT64(12) | BIT64(13) | BIT64(15) | BIT64(16) | BIT64(17) | BIT64(18) |
                     BIT64(38) | BIT64(39) | BIT64(40) | BIT64(41) | BIT64(42) | BIT64(45) | BIT64(46) |
                     BIT64(47) | BIT64(48));
    spec = malloc(NBINS * sizeof(float)); peak = malloc(NBINS * sizeof(float)); scratch = malloc(NBINS * sizeof(float));
    wf = heap_caps_malloc(WF_H * NBINS, MALLOC_CAP_SPIRAM);
    if (!wf) wf = (uint8_t *)ring_capture_bank(0); /* без PSRAM: позичити банк 0 кільця, як Cardputer */
    memset(wf, 0, WF_H * NBINS);
    own_rows = heap_caps_malloc(LIST_MAX * sizeof(cp_button_t), MALLOC_CAP_SPIRAM);
    u2 = heap_caps_calloc(1, sizeof(ui2_t), MALLOC_CAP_SPIRAM);
    tl = heap_caps_malloc(TL_MAX * sizeof(tline_t), MALLOC_CAP_SPIRAM);
    keylog = heap_caps_calloc(16, sizeof(keylog_t), MALLOC_CAP_SPIRAM);
    note_buf = heap_caps_calloc(1, NOTE_N, MALLOC_CAP_SPIRAM);
    bat_note = heap_caps_calloc(1, 64, MALLOC_CAP_SPIRAM);
    lut = heap_caps_malloc(256 * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    status_line = heap_caps_calloc(2, LINE_N, MALLOC_CAP_SPIRAM); bottom_line = status_line ? status_line + LINE_N : NULL;
    row_text = heap_caps_malloc(LIST_MAX * ROW_N, MALLOC_CAP_SPIRAM);
    ok = sv_init() && spec && peak && scratch && wf && own_rows && row_text && lut && status_line && tl && note_buf && bat_note && u2;
    if (!ok) return;
    nvs_handle_t h;
    size_t len = sizeof(cfg);
    if (nvs_open("es3c28p", NVS_READONLY, &h) == ESP_OK) {
        typeof(cfg) saved;
        memset(&saved, 0, sizeof(saved));
        len = sizeof(saved);
        /* і нинішній розмір, і старий (до bat_save) — щоб оновлення не скидало налаштування користувача */
        if (nvs_get_blob(h, "cfg", &saved, &len) == ESP_OK && (len == sizeof(cfg) || len == CFG_V1_SIZE) && saved.span < 3 && saved.lang < 2 &&
            saved.step < NSTEPS && saved.freq >= 100 && saved.freq <= 6000 && saved.range_db >= 20 && saved.filter < 3 && saved.bat_save < 5)
            cfg = saved;
        nvs_close(h);
    }
    cfg.page = PAGE_HOME;
    ext_page_load();
    decode_page_load(); /* режим декодера — окремим ключем NVS "dec" (cfg не розширюємо: відкат прошивки не зітре налаштувань) */
    wifi_prefs_load();  /* «моя мережа» й тихе сканування — так само, "mynet" і "quiet" */
    ui_lang = cfg.lang & 1;
    for (int x = 0; x < NBINS; x++) {spec[x] = NAN; peak[x] = NAN;}
    reset_survey();
    sv_waterfall_lut(lut);
    cp_lcd_init();
    cp_lcd_flip(cfg.flip);
    cp_lcd_backlight(cfg.bright);
    sd_init(); /* картка: монтуємо до заставки, щоб затримка сховалась за нею */
    draw_splash();
    cp_touch_init();
    cp_touch_flip(cfg.flip);
    cp_led_init();
    sdr_local_tune(cfg.freq);
    if (cfg.gain >= 0) sdr_local_set_gain(cfg.gain);
    apply_filter();
    /* Кнопка BOOT (GPIO0) під час заставки — калібрування сенсора, навіть якщо сенсор не слухається. */
    const gpio_config_t bootk = {.pin_bit_mask = 1ULL << 0, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    gpio_config(&bootk);
    for (int i = 0; i < 150; i++) {if (!gpio_get_level(0)) boot_cal = true; vTaskDelay(pdMS_TO_TICKS(10));}
    first_cal = !cp_touch_cal_valid();
    last_touch = esp_timer_get_time();
    if (first_cal || boot_cal) set_page(PAGE_CAL); else set_page(PAGE_HOME);
    draw_status(false);
    note = T(S_NOTE_WELCOME); note_until = esp_timer_get_time() + 4 * NOTE_US;
}

static void battery_step(int64_t now) {
    cp_bat_loop();
    if (cp_bat_warn_due()) { /* батарея сідає: раз на хвилину напис, червоний світлодіод, короткий сигнал, екран засвічується */
        if (bat_note) snprintf(bat_note, 64, T(S_BAT_LOW), cp_bat_pct());
        bat_note_until = now + 8000000;
        if (dimmed) {dimmed = false; cp_lcd_backlight(cfg.bright);}
        last_touch = now;
        cp_led_set(80, 0, 0);
        if (!cp_listen_active() && !sniff) {
            beep_started_audio = cp_audio_start();
            if (beep_started_audio) {cp_audio_tone(880, 9000); beep_until = now + 250000;}
        }
    }
    if (beep_until && now >= beep_until) {beep_until = 0; cp_audio_tone(0, 0); if (beep_started_audio && !sniff && !cp_listen_active()) cp_audio_stop(); beep_started_audio = false;}
    /* економія: без дотиків N секунд і без живлення — підсвітку майже вимкнути */
    static const unsigned sec[5] = {0, 10, 15, 30, 60};
    if (cfg.bat_save && cfg.bat_save < 5 && !dimmed && !cp_bat_on_power() && cfg.page != PAGE_CAL &&
        now - last_touch > (int64_t)sec[cfg.bat_save] * 1000000) {dimmed = true; cp_lcd_backlight(4);}
    if (dimmed && (cp_bat_on_power() || !cfg.bat_save)) {dimmed = false; cp_lcd_backlight(cfg.bright);}
}

bool board_ui_step(bool host_active) {
    ui_beats++; ui_stage = "step";
    if (!ok) return false;
    int64_t now = esp_timer_get_time();
    battery_step(now);
    if (hold_until) {if (now < hold_until) {vTaskDelay(1); return false;} hold_until = 0; restart_view();}
    if (cp_listen_active()) {
        cp_lcd_diff(false); ui_stage = "listen"; cp_listen_step(host_active); ui_stage = "idle";
        /* поступитися процесором: інакше IDLE не скидає сторожа задач і плата перезапускається (дамп 17.10) */
        vTaskDelay(1);
        return true;
    }
    if (save_at && now >= save_at) {save_at = 0; save_now();}
    ui_stage = "poll";
    int64_t tp = esp_timer_get_time();
    cp_ui_poll();
    uint32_t dp = (uint32_t)(esp_timer_get_time() - tp); /* дії з дотиків теж у заміри: сканування мереж, перевірка модуля */
    if (dp > step_max_us) {step_max_us = dp; step_max_stage = "poll";}
    host_now = host_active;
    if (host_active) {
        if (!host_shown) {
            host_shown = true; status_line[0] = 0; draw_status(true);
            full_redraw = true; draw_bottom(T(S_NOTE_HOST_BOTTOM), C_YEL); full_redraw = false;
            if (sniff) {sniff = false; cp_audio_stop();}
        }
        vTaskDelay(1);
        return false;
    }
    if (host_shown) {
        host_shown = false; if (sdr_local_host_tuned_take()) cfg.freq = sdr_local_freq(); /* лише якщо комп'ютер задавав частоту */
        restart_view();
        memset(wf, 0, WF_H * NBINS);
    }
    scroll_tick(now);
    if (u2 && u2->cv_full) { /* картинка з картки на весь екран: ні шапки, ні кнопок; дотик — назад (handle_event) */
        if (u2->cv_full == 1) {cv_draw_full(); u2->cv_full = 2;}
        vTaskDelay(pdMS_TO_TICKS(10));
        return false;
    }
    /* анімація значків головного екрана */
    if (sdr_local_wifi_scanning()) { /* фонове сканування мереж: інтерфейс живий, приймач не чіпаємо */
        bool one = u2 && u2->scan_one; /* пошук однієї мережі (сила сигналу) — в окремий буфер: список мереж лишається повним */
        int n = one ? sdr_local_wifi_scan_poll(u2->ns_rec, 4) : sdr_local_wifi_scan_poll(nets, NETS_MAX);
        if (n >= 0 && one) {
            u2->scan_one = false; u2->ns_upd++; u2->ns_scan_ms = (unsigned)((now - scan_t0) / 1000);
            if (cfg.page == PAGE_NETSIG) netsig_update(u2->ns_rec, n, now);
            else if (cfg.page == PAGE_NETS && (nnets < 0 || now - nets_at > 30000000)) nets_scan_start(); /* «Назад» із сили сигналу посеред пошуку */
            n = -3; /* далі — як без сканування */
        }
        if (n == -1) {
            if (cfg.page == PAGE_NETSIG && !sheet_open && !info_open && !kp_active && now - anim_at >= 200000) {anim_at = now; draw_netsig();} /* «оновлюю…» */
            else if ((cfg.page == PAGE_CHAN || cfg.page == PAGE_NETS) && !sheet_open && !info_open && !kp_active && now - anim_at >= 40000) {
                anim_at = now;
                uint16_t *b = cp_lcd_strip(); /* смуга ходу: заповнюється за ~2 с, біжить відблиск */
                int w = (int)((now - scan_t0) * (W - 40) / 2200000); if (w > W - 40) w = W - 40;
                cp_fill(b, W, STRIP, C_BG);
                cp_text(b, W, STRIP, 20, 2, T(S_BUSY_WIFI), C_YEL, &f12);
                for (int x = 0; x < W - 40; x++) b[16 * W + 20 + x] = b[17 * W + 20 + x] = x < w ? (abs(x - (int)((now / 4000) % (W - 40))) < 12 ? C_TEXT : C_GREEN) : cp_rgb(30, 34, 50);
                cp_lcd_blit(0, CONTENT_Y + 70, W, STRIP, b);
            }
            draw_status(false); vTaskDelay(1); return false;
        }
        if (n >= 0) {
            nnets = n; nets_at = now;
            if (cfg.page == PAGE_NETSIG) netsig_update(nets, nnets, now); /* безперервне стеження: без повного перемальовування, скидання дотиків і запису на картку */
            else {bottom_layout(); restart_view(); cp_touch_flush();}
            if (sd_mounted() && (cfg.page == PAGE_NETS || cfg.page == PAGE_CHAN)) { /* журнал сканувань на картці: NETS.CSV */
                int r = sd_log_networks(nets, n);
                if (r >= 0) {snprintf(note_buf, NOTE_N, T(S_SD_LOGGED), "NETS.CSV", r); say(note_buf);}
            }
        }
    }
    /* швидкий рендер: на живій графіці (спектр, водоспад, шукач, сила сигналу) шлемо весь кадр; на решті —
     * лише змінені смуги (незмінне меню/списки шину не займають) */
    cp_lcd_diff(cfg.page != PAGE_SPEC && cfg.page != PAGE_PANO && cfg.page != PAGE_HUNT && cfg.page != PAGE_NETSIG);
    if (now < next_frame) {draw_status(false); vTaskDelay(1); return false;}
    int64_t step_t0 = now;
    next_frame = now + FRAME_US;
    draw_status(false);
    if (full_redraw) draw_bottom_bar();
    if (sheet_open || kp_active || info_open) {
        if (full_redraw) {if (kp_active) draw_keypad(); else if (info_open) draw_info(); else draw_sheet(); draw_bottom_bar();}
        full_redraw = false; vTaskDelay(1); return false;
    }
    bool did = false;
    switch (cfg.page) {
    case PAGE_HOME: if (content_dirty) {content_dirty = false; draw_tiles(); did = true;} break;
    case PAGE_SET: if (content_dirty) {content_dirty = false; draw_settings(); did = true;} break;
    case PAGE_HELP: if (content_dirty) {content_dirty = false; draw_help(); did = true;} break;
    case PAGE_CAL: ui_stage = "cal"; did = cal_page_step(); if (cal_page_timed_out()) {say(T(S_CAL4_TIMEOUT)); nav_back();} break;
    case PAGE_DECODE: ui_stage = "decode"; sc_set_max(&set_sc, decode_page_list_h() - decode_page_list_area());
        if (content_dirty) {content_dirty = false; decode_page_redraw(); draw_bottom(T(S_DEC_HINT), C_DIM);}
        did = sc_busy(&set_sc) ? false : decode_page_step(); break; /* поки список котиться — без прогонів по 250 мс: накат плавний і за ~1 с стає, дотик знову натискає */
    case PAGE_EXT: ui_stage = "ext"; if (content_dirty) {content_dirty = false; ext_page_redraw(); draw_bottom(T(S_EXT_HINT1), C_DIM);} did = ext_page_step(); break;
    case PAGE_PANO: ui_stage = "pano";
        if (content_dirty) {content_dirty = false; pano_redraw(); draw_bottom(T(pano_occ_view() ? S_PANO_OCC_HINT : S_PANO_HINT), C_DIM);}
        if (sd_series_active()) { /* серія знімків IQ на картку: один знімок за такт, поступ у рядку підказки */
            int total, done = sd_series_progress(&total);
            char t[48]; snprintf(t, sizeof(t), T(S_SD_SERIES), done, total); draw_bottom(t, C_YEL);
            int left = sd_series_step(NULL, 0);
            if (left == 0) {snprintf(note_buf, NOTE_N, T(S_SD_SERIES_DONE), total); say(note_buf); sdr_local_set_bandwidth(255); draw_bottom(T(pano_occ_view() ? S_PANO_OCC_HINT : S_PANO_HINT), C_DIM);}
            else if (left < 0) {snprintf(note_buf, NOTE_N, T(S_SD_FAIL), sd_error_text()); say(note_buf); sdr_local_set_bandwidth(255); draw_bottom(T(pano_occ_view() ? S_PANO_OCC_HINT : S_PANO_HINT), C_DIM);}
            did = true;
        } else did = pano_step();
        break;
    case PAGE_DEV: ui_stage = "dev"; /* «Розумний дім»: прослуховування Wi-Fi, перелік і стеження */
        if (!devsig_tracking()) sc_set_max(&set_sc, devsig_list_h() - devsig_list_area());
        if (content_dirty) {content_dirty = false; devsig_redraw();}
        did = devsig_step(); draw_bottom(devsig_hint(), C_DIM);
        break;
    case PAGE_CARD: ui_stage = "card";
        if (cv_kind() == CV_TEXT) sc_set_max(&set_sc, cv_text_h() - CV_H);
        if (content_dirty) {content_dirty = false; card_page_redraw();}
        did = card_page_step(); draw_bottom(card_page_bottom(), C_DIM); break;
    case PAGE_INTERF: ui_stage = "interf"; sc_set_max(&set_sc, interf_list_h() - interf_list_area());
        if (content_dirty) {content_dirty = false; interf_redraw(); draw_bottom(T(S_IF_HINT), C_DIM);} did = interf_step(); break;
    case PAGE_WIFI: if (content_dirty) {content_dirty = false; draw_wifi(); did = true;} break;
    case PAGE_NETS: if (content_dirty) {content_dirty = false; draw_nets_list(); did = true;} break;
    case PAGE_NETSIG: ui_stage = "netsig"; /* наступний пошук (лише канал мережі) — не раніше ніж за 0,25 с після попереднього */
        if (u2 && u2->ns_have && !sdr_local_wifi_scanning() && now - u2->ns_scan_us > 250000) {u2->ns_scan_us = now; netsig_scan_start();}
        if (content_dirty) {content_dirty = false; draw_netsig(); did = true;}
        break;
    default: { /* СПЕКТР, КАНАЛИ, ШУКАЧ — знімок і малювання */
        content_dirty = false;
        /* спектр тягнуть пальцем — лише малювати зсунуте (без перестройки й знімка), поки палець рухається */
        bool panning = cfg.page == PAGE_SPEC && u2 && u2->pan_active && esp_timer_get_time() - u2->pan_move_us < 150000;
        if (!panning && (!paused || cfg.page != PAGE_SPEC)) {
            ui_stage = "measure";
            if (!measure()) {full_redraw = false; vTaskDelay(1); return false;}
            if (auto_ref && isfinite(spec[0])) {auto_ref = false; autoscale(); dirty_axis = true;}
            if (cfg.page == PAGE_SPEC) {push_waterfall(); if (sniff) sniff_update();}
            else if (cfg.page == PAGE_HUNT && sniff) {
                float snr = level_db - floor_db; int cyc = snr < 6 ? 0 : 2 + (int)((snr - 6) / 3); if (cyc > 23) cyc = 23;
                if (cyc != sniff_cycles) {sniff_cycles = cyc; cp_audio_tone((unsigned)cyc * CP_AUDIO_RATE / 240, 6000);}
            }
        }
        ui_stage = "draw";
        if (cfg.page == PAGE_CHAN) draw_chan();
        else if (cfg.page == PAGE_HUNT) draw_hunt();
        else {
            if (dirty_axis) {dirty_axis = false; draw_axis();}
            draw_spectrum();
            draw_waterfall();
            char t[128];
            int mb = marker_bin();
            if (isfinite(spec[mb])) snprintf(t, sizeof(t), T(S_BOTTOM_FMT), marker_px >= 0 ? T(S_MARKER) : T(S_PEAK), column_mhz(marker_px >= 0 ? marker_px : mb * W / NBINS), spec[mb], floor_db);
            else snprintf(t, sizeof(t), "…");
            int bi = rf_band_at((int)cfg.freq);
            if (bi >= 0) { size_t n = strlen(t); snprintf(t + n, sizeof(t) - n, "  %s", T(rf_bands[bi].name)); }
            draw_bottom(t, C_DIM);
        }
        did = true;
    }
    }
    full_redraw = false;
    uint32_t dur = (uint32_t)(esp_timer_get_time() - step_t0);
    if (dur > step_max_us) {step_max_us = dur; step_max_stage = ui_stage;}
    ui_stage = "idle";
    vTaskDelay(1);
    return did;
}
