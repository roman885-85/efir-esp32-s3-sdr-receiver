/* Сторінка «Декодер»: що передають цифрові пристрої поруч — Bluetooth (швидко чи економно), розумний дім (802.15.4/Zigbee),
 * LoRa 2,4 ГГц. Рядки простими словами, дотик — картка рядка; режим зберігається між вмиканнями. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

void decode_page_load(void);          /* під час старту: режим, вибраний минулого разу (NVS "dec") */
void decode_page_enter(void);         /* під час входу на сторінку: буфери, перший канал */
void decode_page_leave(void);
void decode_page_redraw(void);        /* перемалювати (після аркуша/клавіатури) */
void decode_page_paint(void);         /* лише перемалювати (прокрутка) */
bool decode_page_step(void);          /* один знімок + декодування + малювання; false — нічого не зроблено */
void decode_page_key(int k);          /* 'M' режим і 'c' канал по колу (хост), 'x' — очистити список, ' ' — пауза, 'F' — АПЧ */
unsigned decode_page_chan_mhz(void);  /* частота каналу, що зараз слухається */
const char *decode_page_mode_name(void);  /* повна назва режиму («Bluetooth — швидко») */
const char *decode_page_mode_short(void); /* коротка — для шапки */
int decode_page_mode(void);           /* 0 знімками, 1 безперервно, 2 Zigbee, 3 LoRa */
void decode_page_set_mode(int m);     /* вибір зі списку (зберігається) */
bool decode_page_paused(void);
int decode_page_chan_count(void);     /* скільки окремих каналів/вікон у режимі */
void decode_page_chan_label(int i, char *buf, int n);
int decode_page_chan_sel(void);       /* −1 — усі по черзі, інакше індекс */
void decode_page_set_chan(int i);     /* −1 — усі по черзі */
void decode_page_set_sweep_lo(int mhz); /* пульти: ручні межі свіпу, МГц (придатний діапазон приладу) */
void decode_page_set_sweep_hi(int mhz);
int decode_page_sweep_lo(void);
int decode_page_sweep_hi(void);
void decode_page_scroll(int px);      /* прокрутка списку (веде ui.c) */
int decode_page_list_h(void);
int decode_page_list_area(void);
int decode_page_row_at(int y);        /* рядок під дотиком (y на екрані) або −1 */
int decode_page_detail(int row, char *title, int tn, char *out, int n); /* картка рядка → довжина тексту (0 — немає) */
int decode_page_diag(char *out, int n); /* технічні подробиці */
int decode_page_dump(bool (*emit)(const char *)); /* DECL?: перелік для пульта на комп'ютері (рядки — як на екрані) */
int decode_page_demo(void);
void decode_page_times(unsigned *cap, unsigned *dec, unsigned *tune); /* UP?: найдовші знімок / розбір / перелаштування «пультів», мс */           /* службово (DECDEMO): зразкові рядки поточного режиму — перевірка екрана без пристроїв поруч */
bool decode_page_afc_on(void);
int decode_page_offset_khz(void);
