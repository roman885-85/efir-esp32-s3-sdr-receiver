/* Тексти розділу Wi-Fi простими словами: канали з МГц, якість сигналу, захист, стандарт, картка мережі з порадами,
 * назви джерел перешкод. Лише форматування (дані — в ui.c і interf.c), стану немає — нічого в BSS. */
#pragma once
#include <stdbool.h>
#include "esp_wifi.h"

int wt_bars(int rssi);                       /* смужки сигналу 0..4 */
const char *wt_quality(int rssi);            /* відмінний / добрий / слабкий / дуже слабкий */
const char *wt_sec(int authmode);            /* коротко: відкрита / WEP / WPA / WPA2 / WPA3 / корпоративна / інша */
const char *wt_std(const wifi_ap_record_t *a);      /* Wi-Fi 4+ / Wi-Fi 6 / старий b/g */
void wt_net_row2(const wifi_ap_record_t *a, char *out, int n); /* «канал 6 · добрий −58 дБм · WPA2» */
/* Картка мережі: поля з підписами й поради; crowded — скільки мереж поруч за каналом (для поради про 40 МГц). */
int wt_net_card(const wifi_ap_record_t *a, int crowded, char *out, int n);
/* Канали Wi-Fi, на які потрапляє ділянка lo..hi МГц: «канал 6» або «канали 4–9»; wifi_like — найближчий канал. */
void wt_channels(float lo, float hi, bool wifi_like, char *out, int n);
const char *wt_strength(float above_floor_db); /* сила джерела: слабка / помірна / сильна */
int wt_if_name(int kind);                    /* S_IF_K_* → S_IFN_* (назва джерела простими словами) */
bool wt_if_constant(int kind);               /* джерело працює майже без перерв — «заважає постійно» */
