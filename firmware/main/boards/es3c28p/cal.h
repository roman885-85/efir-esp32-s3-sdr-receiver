/* Калібрування сенсора по 4 кутах (логіка з радіо): позначки з відступом 24 px, сирі координати, перевірки, тайм-аут 60 с.
 * Сторінка на весь екран під шапкою, свої кнопки «Меню / Знову / Скинути» посередині. */
#pragma once
#include <stdbool.h>
void cal_page_enter(bool first_boot); /* first_boot — підказка «перше ввімкнення» */
void cal_page_leave(void);
bool cal_page_step(void);              /* малює за потреби; true — щось намалював */
bool cal_page_key(int k);              /* 'R' — типова карта, 'G' — знову */
int cal_page_event(int type, int x, int y, int ux, int uy); /* дотик; повертає клавішу своєї кнопки або 0 */
bool cal_page_timed_out(void);         /* 60 с без чотирьох позначок — вийти з типовою картою */
