/* Сторінка «Картка»: обсяг і вільне місце, перелік файлів теки /sd/EFIR (новіші першими), вибір рядка дотиком,
 * дії «Видалити» (вибраний файл) і «Очистити» (усе, з повторним натиском для підтвердження), «Оновити» (після заміни
 * картки), гортання «Вгору»/«Вниз». Записи («Запис» — знімок IQ, «Екран» — знімок екрана) робить ui.c і повідомляє
 * сторінці card_page_refresh(). Малювання — лише поле графіка; нижній рядок бере ui.c з card_page_bottom(). */
#pragma once
#include <stdbool.h>
#include <stdint.h>
void card_page_enter(void);          /* монтує картку, якщо її не було, і читає перелік */
void card_page_refresh(void);        /* перечитати перелік після запису ззовні */
void card_page_redraw(void);         /* перемалювати вміст (після аркуша/опису) */
bool card_page_step(void);           /* малює, якщо щось змінилось; true — малювала */
bool card_page_key(int k);           /* 'U' вгору, 'u' вниз, 'v' видалити, 'z' очистити (двічі), 'Q' оновити; true — оброблено */
int card_page_tap(int x, int y);     /* дотик по рядку — вибрати; → номер файла (щоб відкрити) або −1 */
const char *card_page_bottom(void);  /* текст нижнього рядка: повідомлення або підказка */
int card_page_files(void);           /* файлів на картці (−1 — картки немає) */
void card_page_wipe(void);           /* видалити все одразу (ui.c уже спитав) */
const char *card_page_note(int64_t *until); /* повідомлення сторінки (NULL — немає); until змінився — нове повідомлення */
/* Перегляд файла на пристрої (card_view.c): відкритий файл — вибраний рядок. */
bool card_page_open(int i);          /* відкрити i-й файл переліку */
void card_page_close(void);          /* назад до переліку */
bool card_page_viewing(void);
bool card_page_view_rel(int d);      /* сусідній файл (−1 — новіший, +1 — старіший); false — далі немає */
int card_page_pair(void);            /* пара знімка IQ (IQnnnnnn.CS8 ↔ .TXT) для вибраного файла або −1 */
const char *card_page_sel_name(void);
int card_page_sel(void);
bool card_page_delete_sel(void);     /* видалити вибраний (знімок IQ — разом з описом); у перегляді — показати наступний */
