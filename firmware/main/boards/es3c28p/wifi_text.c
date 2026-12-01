/* Тексти розділу Wi-Fi (див. wifi_text.h). Пороги якості — звичні для Wi-Fi: −55 і вище відмінно, до −67 добре
 * (відео, дзвінки), до −78 слабко (повільно), нижче — дуже слабко. Канал c 2,4 ГГц має центр 2407 + 5·c МГц. */
#include <math.h>
#include <stdio.h>
#include "wifi_text.h"
#include "lang.h"

int wt_bars(int rssi) { return rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -78 ? 2 : rssi >= -88 ? 1 : 0; }
const char *wt_quality(int rssi) { return T(rssi >= -55 ? S_Q_EXC : rssi >= -67 ? S_Q_GOOD : rssi >= -78 ? S_Q_FAIR : S_Q_POOR); }

const char *wt_sec(int authmode) {
    switch (authmode) {
    case WIFI_AUTH_OPEN: return T(S_SEC_OPEN);
    case WIFI_AUTH_WEP: return T(S_SEC_WEP);
    case WIFI_AUTH_WPA_PSK: return T(S_SEC_WPA);
    case WIFI_AUTH_WPA2_PSK: case WIFI_AUTH_WPA_WPA2_PSK: return T(S_SEC_WPA2);
    case WIFI_AUTH_WPA3_PSK: case WIFI_AUTH_WPA2_WPA3_PSK: return T(S_SEC_WPA3);
    case WIFI_AUTH_WPA2_ENTERPRISE: return T(S_SEC_ENT);
    default: return T(S_SEC_OTHER);
    }
}
/* Стандарт за прапорцями маяка. Wi-Fi 5 (802.11ac) на 2,4 ГГц не буває; «4+» — бо ESP32-S3 сам 802.11ax не знає,
 * і чи ставить драйвер прапорець ax для чужих точок — не перевірено на справжньому роутері Wi-Fi 6. */
const char *wt_std(const wifi_ap_record_t *a) { return T(a->phy_11ax ? S_STD_AX : a->phy_11n ? S_STD_N : S_STD_OLD); }
static const char *wt_std_long(const wifi_ap_record_t *a) { return T(a->phy_11ax ? S_STDL_AX : a->phy_11n ? S_STDL_N : S_STDL_OLD); }

void wt_net_row2(const wifi_ap_record_t *a, char *out, int n) {
    snprintf(out, n, T(S_NET_ROW2), a->primary, wt_quality(a->rssi), a->rssi, wt_sec(a->authmode)); /* стандарт — у картці (рядок і так довгий) */
}

#define AP(...) do { if (p < n - 1) {int k = snprintf(out + p, n - p, __VA_ARGS__); if (k > 0) p += k; if (p > n - 1) p = n - 1;} } while (0)
int wt_net_card(const wifi_ap_record_t *a, int crowded, char *out, int n) {
    int p = 0, adv = 0;
    char mac[20];
    snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", a->bssid[0], a->bssid[1], a->bssid[2], a->bssid[3], a->bssid[4], a->bssid[5]);
    AP("%s\n\n", a->ssid[0] ? (const char *)a->ssid : T(S_U_HIDDEN)); /* перший абзац — жовтим заголовком */
    AP(T(S_ND_CHAN), a->primary, 2407 + 5 * a->primary); AP("\n");
    AP(T(S_ND_SIGNAL), wt_quality(a->rssi), a->rssi); AP("\n");
    AP(T(S_ND_SEC), wt_sec(a->authmode)); AP("\n");
    AP(T(S_ND_STD), wt_std_long(a)); AP("\n");
    AP(T(S_ND_WIDTH), a->second == WIFI_SECOND_CHAN_NONE ? 20 : 40); AP("\n");
    AP(T(S_ND_MAC), mac); AP("\n");
    if (a->wps) AP("%s\n", T(S_ND_WPS));
    AP("\n%s\n", T(S_ND_ADVICE));
    if (a->authmode == WIFI_AUTH_OPEN) {AP("%s\n", T(S_ADV_OPEN)); adv++;}
    else if (a->authmode == WIFI_AUTH_WEP || a->authmode == WIFI_AUTH_WPA_PSK) {AP(T(S_ADV_OLDSEC), wt_sec(a->authmode)); AP("\n"); adv++;}
    if (a->wps) {AP("%s\n", T(S_ADV_WPS)); adv++;}
    if (!a->ssid[0]) {AP("%s\n", T(S_ADV_HIDDEN)); adv++;} /* прихована назва — не захист */
    if (a->primary >= 1 && a->primary <= 13 && a->primary != 1 && a->primary != 6 && a->primary != 11) {AP(T(S_ADV_CHAN), a->primary); AP("\n"); adv++;}
    if (a->second != WIFI_SECOND_CHAN_NONE && crowded >= 4) {AP("%s\n", T(S_ADV_WIDE40)); adv++;}
    if (a->rssi < -78) {AP("%s\n", T(S_ADV_WEAK)); adv++;}
    if (!adv) AP("%s", T(S_ND_OK));
    return p;
}

void wt_channels(float lo, float hi, bool wifi_like, char *out, int n) {
    if (wifi_like) {
        int c = (int)lroundf(((lo + hi) / 2 - 2407) / 5);
        c = c < 1 ? 1 : c > 13 ? 13 : c;
        snprintf(out, n, T(S_CH_ONE), c);
        return;
    }
    float w = hi - lo, need = w / 2 < 10 ? w / 2 : 10;
    if (need < 0.1f) need = 0.1f;
    int c0 = 0, c1 = 0;
    for (int c = 1; c <= 13; c++) {
        float fc = 2407 + 5 * c, a = lo > fc - 10 ? lo : fc - 10, b = hi < fc + 10 ? hi : fc + 10;
        if (b - a >= need) {if (!c0) c0 = c; c1 = c;}
    }
    if (!c0) snprintf(out, n, "—");
    else if (c0 == c1) snprintf(out, n, T(S_CH_ONE), c0);
    else snprintf(out, n, T(S_CH_RANGE), c0, c1);
}
const char *wt_strength(float above) { return T(above < 12 ? S_STR_WEAK : above < 25 ? S_STR_MID : S_STR_STRONG); }

int wt_if_name(int kind) {
    switch (kind) {
    case S_IF_K_CARRIER: return S_IFN_CARRIER;
    case S_IF_K_NARROW: return S_IFN_NARROW;
    case S_IF_K_VIDEO: return S_IFN_VIDEO;
    case S_IF_K_BURSTS: return S_IFN_BURSTS;
    case S_IF_K_WIFI20: return S_IFN_WIFI20;
    case S_IF_K_WIFI40: return S_IFN_WIFI40;
    case S_IF_K_FPV: return S_IFN_FPV;
    case S_IF_K_WIDE: return S_IFN_WIDE;
    default: return S_IFN_NARROW;
    }
}
bool wt_if_constant(int kind) { return kind == S_IF_K_CARRIER || kind == S_IF_K_VIDEO || kind == S_IF_K_WIDE || kind == S_IF_K_FPV; }
