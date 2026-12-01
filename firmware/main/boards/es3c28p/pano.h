/* Сторінка «Панорама»: увесь фізично доступний діапазон приймача (замір 17.10.2026: ~1840–2720 МГц) на одному екрані —
 * вікна по 80 МГц, знімок за вікно, утримання максимуму; дотик — перейти на спектр навколо цієї частоти. */
#pragma once
#include <stdbool.h>
#define PANO_LO_MHZ 1840
#define PANO_HI_MHZ 2720
void pano_enter(void);
void pano_redraw(void);
bool pano_step(void);          /* одне вікно за крок + малювання */
void pano_key(int k);          /* 'x' — скинути утримання максимуму, ' ' — пауза */
bool pano_paused(void);        /* на кнопці — «Пауза» чи «Далі» */
unsigned pano_tap_mhz(int x);  /* частота під стовпцем x (0..239) */
bool pano_occ_view(void);      /* показано зайнятість (а не рівень) */
void pano_occ_toggle(void);    /* перемкнути вигляд «рівень / зайнятість» */
int pano_occ_report(char *out, int n); /* OCC? — зайнятість стовпців для пульта на комп'ютері */
