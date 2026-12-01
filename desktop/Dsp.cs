// Dsp — обробка сигналу на комп'ютері: спектр зі знімка IQ, власні завади плати, таблиці діапазонів і каналів.
// Як на платі (sdr_view.c): кожен сегмент — мінус середнє (витік гетеродина), вікно Ганна, БПФ, усереднення потужності
// сегментів (Велч), спряження (у S3 сигнал вище гетеродина приходить на від'ємній частоті). Рівні — дБ від повної шкали
// (дБFS): комплексний тон амплітудою 128 → 0 дБFS.
using System;
using System.Numerics;

namespace Efir;

public static class Dsp
{
    // Межі приймача цієї плати (замір 17.10.2026) — як PANO_LO_MHZ/PANO_HI_MHZ у прошивці.
    public const int MinMhz = 1840, MaxMhz = 2720;

    // Огляди: дільник CAP16 → частота вибірки, МГц.
    public static readonly (int divider, double msps, string name)[] Spans =
    {
        (0, 80, "80 МГц"), (1, 40, "40 МГц"), (6, 16, "16 МГц"),
    };

    // Гетеродин на сітці 20 МГц (гармоніки кварцу 40 МГц) дає горб у центрі — як retune() у прошивці: +1 МГц.
    public static int LoFor(int mhz) => mhz % 20 == 0 ? mhz + 1 : mhz;

    // Частина смуги без спаду фільтра — як на платі (240 із 256 бінів).
    public const double Usable = 0.9375;

    // ---------- БПФ ----------
    static readonly System.Collections.Concurrent.ConcurrentDictionary<int, (float[] win, float[] cos, float[] sin, int[] rev)> Plans = new();

    static (float[] win, float[] cos, float[] sin, int[] rev) Plan(int n)
    {
        return Plans.GetOrAdd(n, k =>
        {
            var win = new float[k];
            for (int i = 0; i < k; i++) win[i] = (float)(0.5 - 0.5 * Math.Cos(2 * Math.PI * i / k));
            var c = new float[k / 2];
            var s = new float[k / 2];
            for (int i = 0; i < k / 2; i++) { c[i] = (float)Math.Cos(-2 * Math.PI * i / k); s[i] = (float)Math.Sin(-2 * Math.PI * i / k); }
            int bits = BitOperations.Log2((uint)k);
            var rev = new int[k];
            for (int i = 0; i < k; i++)
            {
                int r = 0;
                for (int b = 0; b < bits; b++) if ((i & (1 << b)) != 0) r |= 1 << (bits - 1 - b);
                rev[i] = r;
            }
            return (win, c, s, rev);
        });
    }

    static void Fft(float[] re, float[] im, (float[] win, float[] cos, float[] sin, int[] rev) p)
    {
        int n = re.Length;
        for (int i = 0; i < n; i++)
        {
            int j = p.rev[i];
            if (j > i) { (re[i], re[j]) = (re[j], re[i]); (im[i], im[j]) = (im[j], im[i]); }
        }
        for (int len = 2; len <= n; len <<= 1)
        {
            int half = len >> 1, step = n / len;
            for (int i = 0; i < n; i += len)
                for (int k = 0; k < half; k++)
                {
                    float wr = p.cos[k * step], wi = p.sin[k * step];
                    int a = i + k, b = a + half;
                    float tr = re[b] * wr - im[b] * wi, ti = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - tr; im[b] = im[a] - ti;
                    re[a] += tr; im[a] += ti;
                }
        }
    }

    // Спектр знімка: nfft бінів у порядку частоти (від'ємні — ліворуч), дБFS. iq — I,Q,I,Q… int8.
    public static float[] Spectrum(sbyte[] iq, int nfft)
    {
        var p = Plan(nfft);
        int n = iq.Length / 2, segs = Math.Max(1, n / nfft);
        var acc = new double[nfft];
        var re = new float[nfft];
        var im = new float[nfft];
        double wsum = 0;
        foreach (var w in p.win) wsum += w;
        for (int s = 0; s < segs; s++)
        {
            int o = s * nfft * 2;
            double mi = 0, mq = 0;
            for (int k = 0; k < nfft; k++) { mi += iq[o + 2 * k]; mq += iq[o + 2 * k + 1]; }
            mi /= nfft; mq /= nfft;
            for (int k = 0; k < nfft; k++)
            {
                re[k] = (float)((iq[o + 2 * k] - mi) * p.win[k]);
                im[k] = (float)((mq - iq[o + 2 * k + 1]) * p.win[k]); // спряження, як на платі
            }
            Fft(re, im, p);
            for (int k = 0; k < nfft; k++) acc[k] += (double)re[k] * re[k] + (double)im[k] * im[k];
        }
        var db = new float[nfft];
        double norm = 20 * Math.Log10(wsum * 128);
        for (int i = 0; i < nfft; i++)
        {
            int k = (i + nfft / 2) % nfft; // зсув: нуль частоти — посередині
            db[i] = (float)(10 * Math.Log10(acc[k] / segs + 1e-12) - norm);
        }
        return db;
    }

    // Спектр уже готових комплексних відліків (float, спряжених): Ганн, зсув нуля в середину, дБ від повної шкали 1.0.
    public static float[] SpectrumF(float[] re, float[] im)
    {
        int n = re.Length;
        var p = Plan(n);
        double wsum = 0;
        for (int k = 0; k < n; k++) { re[k] *= p.win[k]; im[k] *= p.win[k]; wsum += p.win[k]; }
        Fft(re, im, p);
        var db = new float[n];
        double norm = 20 * Math.Log10(wsum);
        for (int i = 0; i < n; i++)
        {
            int k = (i + n / 2) % n;
            db[i] = (float)(10 * Math.Log10((double)re[k] * re[k] + (double)im[k] * im[k] + 1e-20) - norm);
        }
        return db;
    }

    // Частота біна i (0…nfft-1, після зсуву) при гетеродині lo і вибірці msps.
    public static double BinMhz(double lo, double msps, int nfft, double i) => lo + (i - nfft / 2.0) * msps / nfft;

    // ---------- власні завади плати ----------
    // Кратні 40 МГц (кварц) і кратні 48 МГц (тактова USB): непарні — заміряно 01.12 зайнятістю на Панорамі приладу
    // (стовпці 2,75 МГц), парні (2016, 2688) — уже в пульті, на стовпцях 0,25 МГц (100 % часу, рівно на 48×42, 48×56).
    public static bool OwnSpur(double mhz, double tol = 1.0)
    {
        double u = mhz / 48.0, v = mhz / 40.0;
        return Math.Abs(u - Math.Round(u)) * 48.0 < tol || Math.Abs(v - Math.Round(v)) * 40.0 < tol;
    }

    // ---------- діапазони зв'язку (bands.h у прошивці) ----------
    public static readonly (int lo, int hi, string name, uint rgb)[] Bands =
    {
        (1805, 1880, "GSM1800", 0x6E96FF), (1880, 1920, "DECT", 0x5AD2AA), (1920, 1980, "Моб.вих.", 0x5A78BE),
        (1980, 2110, "Супутник", 0x8C91A0), (2110, 2170, "3G/4G", 0x5ADC8C), (2170, 2300, "Космос", 0x8C91A0),
        (2300, 2400, "LTE40", 0xFFD246), (2400, 2483, "Wi-Fi", 0x50D2EB), (2483, 2500, "Супутник", 0x8C91A0),
        (2500, 2690, "LTE7/38", 0xFF9646), (2700, 2900, "Радари", 0xFF78C8),
    };
    public static string BandAt(double mhz)
    {
        foreach (var b in Bands) if (mhz >= b.lo && mhz < b.hi) return b.name;
        return "";
    }

    // ---------- канали ----------
    public static double WifiMhz(int ch) => ch == 14 ? 2484 : 2407 + 5 * ch;

    // Канали одним натисканням — та сама таблиця, що presets[] у прошивці.
    public static readonly (string group, string hint, (int ch, int mhz)[] items)[] Presets =
    {
        ("Wi-Fi", "канал роутера; 1, 6 і 11 не перекриваються", new[] { (1, 2412), (6, 2437), (11, 2462), (13, 2472) }),
        ("Bluetooth", "рекламний канал Bluetooth — тут видно всі пристрої поруч", new[] { (37, 2402), (38, 2426), (39, 2480) }),
        ("Zigbee", "канал Zigbee / Thread — розумний дім", new[] { (11, 2405), (15, 2425), (20, 2450), (25, 2475), (26, 2480) }),
        ("nRF24", "типовий канал пультів nRF24 — дрони, іграшки, камери", new[] { (2, 2402), (26, 2426), (50, 2450), (76, 2476) }),
    };

    // 20-й перцентиль (шум: більшість частот — тиша), без NaN.
    public static float Percentile(float[] v, int from, int to, double q)
    {
        int n = 0;
        var t = new float[Math.Max(0, to - from)];
        for (int i = from; i < to; i++) if (!float.IsNaN(v[i])) t[n++] = v[i];
        if (n == 0) return float.NaN;
        Array.Sort(t, 0, n);
        return t[Math.Clamp((int)(n * q), 0, n - 1)];
    }

    // Палітра водоспаду «Classic», як у SDR++: темно-синій → синій → білий → жовтий → червоний.
    public static readonly uint[] Palette = MakePalette();
    static uint[] MakePalette()
    {
        uint[] stops = { 0x000020, 0x000030, 0x000050, 0x000091, 0x1E90FF, 0xFFFFFF, 0xFFFF00, 0xFE6D16, 0xFF0000, 0xC60000, 0x9F0000, 0x750000, 0x4A0000 };
        var lut = new uint[256];
        for (int i = 0; i < 256; i++)
        {
            double x = i / 255.0 * (stops.Length - 1);
            int a = (int)Math.Floor(x), b = Math.Min(a + 1, stops.Length - 1);
            double f = x - a;
            uint ca = stops[a], cb = stops[b];
            int r = (int)(((ca >> 16) & 255) * (1 - f) + ((cb >> 16) & 255) * f);
            int g = (int)(((ca >> 8) & 255) * (1 - f) + ((cb >> 8) & 255) * f);
            int bl = (int)((ca & 255) * (1 - f) + (cb & 255) * f);
            lut[i] = 0xFF000000u | ((uint)r << 16) | ((uint)g << 8) | (uint)bl; // BGRA у пам'яті = ARGB у uint
        }
        return lut;
    }
}
