/* Батарея (див. battery.h) — порт логіки проєкту POTUZHNE RADIO. Дільник 200k/200k на GPIO9: cp_battery_mv() (io.c) уже множить на 2. */
#include <stdio.h>
#include <string.h>
#include "battery.h"
#include "es3c28p.h"
#include "esp_timer.h"

#define SAMPLE_US 250000
#define NSAMP 16
static unsigned bat_mv, prev_mv, acc, mins[6];
static int nacc, nmins, pct = -1, sim_pct = -1, sim_chg = -1;
static int64_t tick_us, min_t_us, low_since, low_next;
static bool charging, power, full;
static unsigned low_beat;

/* Розрядна крива літій-іонної банки під малим навантаженням (з радіо). */
static int liion_pct(unsigned mv) {
    static const unsigned V[] = {3300, 3500, 3600, 3700, 3750, 3800, 3900, 4000, 4100, 4200};
    static const unsigned P[] = {0, 4, 10, 24, 35, 46, 62, 76, 88, 100};
    if (mv <= V[0]) return 0;
    for (unsigned i = 1; i < sizeof(V) / sizeof(V[0]); i++)
        if (mv <= V[i]) return (int)(P[i - 1] + (P[i] - P[i - 1]) * (mv - V[i - 1]) / (V[i] - V[i - 1]));
    return 100;
}

void cp_bat_loop(void) {
    int64_t now = esp_timer_get_time();
    if (now - tick_us < SAMPLE_US) return;
    tick_us = now;
    unsigned one = cp_battery_mv();
    if (!one) return;
    acc += one;
    if (++nacc < NSAMP) return; /* 16 вимірів = 4 секунди */
    unsigned mv = acc / nacc;
    acc = 0; nacc = 0;
    bat_mv = bat_mv ? (bat_mv * 3 + mv) / 4 : mv;
    /* Заряджання: кабель підключили — напруга за секунди стрибає вгору на 50..150 мВ, відключили — вниз. */
    if (prev_mv) {
        int d = (int)mv - (int)prev_mv;
        if (d >= 35) charging = true;
        else if (d <= -35) charging = false;
    } else if (mv >= 4180) charging = true; /* на старті: таке буває лише від зарядника */
    prev_mv = mv;
    if (!min_t_us || now - min_t_us >= 60000000LL) { /* повільний хід за 6 хвилин підтверджує напрям */
        min_t_us = now;
        if (nmins == 6) {memmove(mins, mins + 1, 5 * sizeof(unsigned)); nmins = 5;}
        mins[nmins++] = mv;
        if (nmins == 6) {
            int tr = (int)mins[5] - (int)mins[0];
            if (tr >= 20) charging = true;
            else if (tr <= -20) charging = false;
        }
    }
    bool host = cp_usb_connected(); /* комп'ютер видно по службових кадрах USB; зарядний блок — лише за стрибком */
    power = host || charging;
    if (!power) full = false;
    else if (bat_mv >= 4180) full = true;
    else if (bat_mv < 4120) full = false;
    pct = liion_pct(bat_mv);
}
int cp_bat_pct(void) { return sim_pct >= 0 ? sim_pct : pct; }
unsigned cp_bat_mv(void) { return bat_mv; }
bool cp_bat_on_power(void) { return sim_chg >= 0 ? sim_chg > 0 : power; }
bool cp_bat_charging(void) { return sim_chg >= 0 ? sim_chg > 0 : (power && !full); }
bool cp_bat_charged(void) { return sim_chg >= 0 ? false : (power && full); }
bool cp_bat_low(void) {
    if (sim_pct >= 0) return sim_pct < 10 && !cp_bat_on_power();
    return bat_mv >= 2800 && pct >= 0 && pct < 10 && !power;
}
bool cp_bat_warn_due(void) {
    int64_t now = esp_timer_get_time();
    if (!cp_bat_low()) {low_since = low_next = 0; return false;}
    if (!low_since) {low_since = now; low_next = now + 5000000;} /* перше попередження — через 5 с, щоб не смикатись від одного виміру */
    if (now < low_next) return false;
    low_next = now + 60000000;
    low_beat++;
    return true;
}
void cp_bat_sim(int p, int c) { sim_pct = p; sim_chg = c; low_since = low_next = 0; }
void cp_bat_status(char *out, int n) {
    snprintf(out, n, "BAT mv=%u pct=%d charging=%d charged=%d power=%d low=%d warns=%u sim=%d/%d\n", bat_mv, cp_bat_pct(),
             cp_bat_charging(), cp_bat_charged(), cp_bat_on_power(), cp_bat_low(), low_beat, sim_pct, sim_chg);
}
