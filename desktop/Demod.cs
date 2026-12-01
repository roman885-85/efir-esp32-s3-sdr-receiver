// Demod — демодуляція потоку IQ на комп'ютері: NFM, AM, WFM, USB, LSB, CW → звук 48 кГц.
// Канальний фільтр — комплексний КІХ (для SSB/CW — зсунутий у потрібну смугу), далі детектор, звуковий фільтр,
// автопідсилення (AM/SSB/CW), шумодав за рівнем у каналі, передискретизація до 48 кГц.
// Перевірка без плати: Efir --dsptest (синтетичні сигнали з відомим тоном → тон на виході).
using System;

namespace Efir;

public enum DemodMode { NFM, AM, WFM, USB, LSB, CW }

public sealed class Demodulator
{
    public DemodMode Mode { get; private set; } = DemodMode.NFM;
    public double InRate { get; private set; } = 31250;
    public double ShiftHz;          // точне налаштування в потоці: + — вище
    public float SquelchDb;         // 0 — шумодав вимкнено; інакше — на скільки дБ сигнал у каналі вище шуму
    public float LevelDb { get; private set; } = -120;   // рівень у каналі, дБFS
    public float NoiseDb { get; private set; } = -120;
    public bool Open { get; private set; } = true;
    public float AudioPeak { get; private set; }

    float[] _hr = Array.Empty<float>(), _hi = Array.Empty<float>();
    float[] _xr = new float[256], _xi = new float[256];
    int _xp;
    double _ph;
    float _pi, _pq, _lp, _de, _dcI, _dcA, _env = 1e-3f, _pow, _noise = 1e-6f;
    double _rs;
    float _prevA;
    const int CwTone = 700;

    public static double RateFor(DemodMode m) => m == DemodMode.WFM ? 125000 : 31250;
    public static int DecFor(DemodMode m) => m == DemodMode.WFM ? 128 : 512; // 16 MS/s ÷ dec

    public void Configure(DemodMode m)
    {
        Mode = m; InRate = RateFor(m);
        double fs = InRate;
        // канальний фільтр: смуга й центр
        (double half, double centre) = m switch
        {
            DemodMode.NFM => (6000.0, 0.0),
            DemodMode.AM => (4500.0, 0.0),
            DemodMode.WFM => (60000.0, 0.0),
            DemodMode.USB => (1350.0, 1650.0),
            DemodMode.LSB => (1350.0, -1650.0),
            _ => (250.0, (double)CwTone),
        };
        int taps = m == DemodMode.WFM ? 31 : 127;
        _hr = new float[taps]; _hi = new float[taps];
        double sum = 0;
        var lp = new double[taps];
        for (int k = 0; k < taps; k++)
        {
            double x = k - (taps - 1) / 2.0, fc = half / fs;
            double s = x == 0 ? 2 * fc : Math.Sin(2 * Math.PI * fc * x) / (Math.PI * x);
            lp[k] = s * (0.42 - 0.5 * Math.Cos(2 * Math.PI * k / (taps - 1)) + 0.08 * Math.Cos(4 * Math.PI * k / (taps - 1))); // Блекман
            sum += lp[k];
        }
        for (int k = 0; k < taps; k++)
        {
            double x = k - (taps - 1) / 2.0, w = 2 * Math.PI * centre / fs * x;
            _hr[k] = (float)(lp[k] / sum * Math.Cos(w));
            _hi[k] = (float)(lp[k] / sum * Math.Sin(w));
        }
        Array.Clear(_xr); Array.Clear(_xi); _xp = 0;
        _pi = _pq = _lp = _de = _dcI = _dcA = 0; _env = 1e-3f; _rs = 0; _prevA = 0;
    }

    // i, q — відліки потоку (у будь-якій шкалі), уже спряжені (сигнал вище гетеродина — на додатній частоті).
    // pcm — звук 48 кГц; повертає, скільки відліків записано.
    public int Process(ReadOnlySpan<float> i, ReadOnlySpan<float> q, Span<short> pcm, float scale)
    {
        int outN = 0, taps = _hr.Length;
        double fs = InRate, step = fs / AudioOut.Rate;
        double dph = -2 * Math.PI * (ShiftHz + (Mode == DemodMode.CW ? -CwTone : 0)) / fs; // CW: несуча → тон 700 Гц
        float aLp = (float)(1 - Math.Exp(-2 * Math.PI * (Mode == DemodMode.AM ? 4000 : Mode == DemodMode.WFM ? 15000 : 3000) / fs));
        float aDe = (float)(1 - Math.Exp(-1 / (50e-6 * fs)));     // WFM: передспотворення 50 мкс (Європа)
        float aPow = (float)(1 - Math.Exp(-1 / (0.02 * fs)));     // рівень у каналі, 20 мс
        float noiseUp = (float)(1 - Math.Exp(-1 / (3.0 * fs)));   // шум повільно росте (3 с), падає одразу
        for (int n = 0; n < i.Length; n++)
        {
            double c = Math.Cos(_ph), s = Math.Sin(_ph);
            _ph += dph; if (_ph > Math.PI) _ph -= 2 * Math.PI; else if (_ph < -Math.PI) _ph += 2 * Math.PI;
            float xr = (float)(i[n] * c - q[n] * s) * scale, xi = (float)(i[n] * s + q[n] * c) * scale;
            _xp = (_xp + 1) & 255; _xr[_xp] = xr; _xi[_xp] = xi;
            float yr = 0, yi = 0;
            for (int k = 0; k < taps; k++)
            {
                int j = (_xp - k) & 255;
                float hr = _hr[k], hi = _hi[k], vr = _xr[j], vi = _xi[j];
                yr += vr * hr - vi * hi; yi += vr * hi + vi * hr;
            }
            float p = yr * yr + yi * yi;
            _pow += (p - _pow) * aPow;
            if (_pow < _noise) _noise = _pow; else _noise += (_pow - _noise) * noiseUp;
            float a;
            switch (Mode)
            {
                case DemodMode.NFM:
                case DemodMode.WFM:
                {
                    float re = yr * _pi + yi * _pq, im = yi * _pi - yr * _pq;
                    _pi = yr; _pq = yi;
                    a = MathF.Atan2(im, re) * (Mode == DemodMode.WFM ? 0.3f : 0.6f);
                    _lp += (a - _lp) * aLp;
                    a = _lp;
                    if (Mode == DemodMode.WFM) { _de += (a - _de) * aDe; a = _de * 2.5f; }
                    break;
                }
                case DemodMode.AM:
                {
                    float m = MathF.Sqrt(p);
                    _dcA += (m - _dcA) * 0.0005f;                 // несуча — постійна складова
                    _lp += (m - _dcA - _lp) * aLp;
                    a = _lp;
                    break;
                }
                default: a = yr; break;                           // USB / LSB / CW — дійсна частина після зсунутого фільтра
            }
            if (Mode is DemodMode.AM or DemodMode.USB or DemodMode.LSB or DemodMode.CW) // автопідсилення
            {
                float m = MathF.Abs(a);
                _env = m > _env ? m : _env * 0.99995f;
                a = a / MathF.Max(_env, 1e-4f) * 0.5f;
            }
            _dcI += (a - _dcI) * 0.001f; a -= _dcI;              // без постійної складової
            // передискретизація до 48 кГц (лінійна)
            while (_rs <= 1.0 && outN < pcm.Length)
            {
                float v = (float)(_prevA + (a - _prevA) * _rs);
                pcm[outN++] = Open ? (short)Math.Clamp(v * 32767f, -32767f, 32767f) : (short)0;
                if (MathF.Abs(v) > AudioPeak) AudioPeak = MathF.Abs(v);
                _rs += step;
            }
            _rs -= 1.0;
            _prevA = a;
        }
        LevelDb = 10 * MathF.Log10(_pow + 1e-12f);
        NoiseDb = 10 * MathF.Log10(_noise + 1e-12f);
        Open = SquelchDb <= 0 || LevelDb - NoiseDb >= SquelchDb;
        return outN;
    }

    // Перевірка на синтетичних сигналах: на вході — відомий тон, на виході має бути він самий.
    public static string SelfTest()
    {
        var rep = new System.Text.StringBuilder();
        int ok = 0, tot = 0;
        void Check(string name, DemodMode m, Func<double, (double i, double q)> sig, double wantHz, double shift = 0)
        {
            var d = new Demodulator(); d.Configure(m); d.ShiftHz = shift;
            double fs = d.InRate; int n = (int)fs; // 1 с
            var I = new float[n]; var Q = new float[n];
            var rnd = new Random(1);
            for (int k = 0; k < n; k++) { var (a, b) = sig(k / fs); I[k] = (float)(a + (rnd.NextDouble() - 0.5) * 0.02); Q[k] = (float)(b + (rnd.NextDouble() - 0.5) * 0.02); }
            var pcm = new short[AudioOut.Rate + 1000];
            int got = d.Process(I, Q, pcm, 1f);
            // тон: перетини нуля в другій половині (після усталення), частота = перетини / 2 / час
            int z = 0, from = got / 2; double rms = 0;
            for (int k = from + 1; k < got; k++) { if ((pcm[k - 1] < 0) != (pcm[k] < 0)) z++; rms += (double)pcm[k] * pcm[k]; }
            rms = Math.Sqrt(rms / Math.Max(1, got - from)) / 32767;
            double hz = z / 2.0 / ((got - from) / (double)AudioOut.Rate);
            bool pass = Math.Abs(hz - wantHz) <= Math.Max(15, wantHz * 0.03) && rms > 0.02;
            tot++; if (pass) ok++;
            rep.AppendLine($"{name}: тон {hz:0} Гц (очікувано {wantHz:0}), рівень {rms:0.00}, звуку {got} відл./с — {(pass ? "✓" : "✗")}");
        }
        // NFM: девіація 3 кГц, тон 1 кГц
        Check("NFM", DemodMode.NFM, t => { double ph = 3000 / 1000.0 * Math.Sin(2 * Math.PI * 1000 * t); return (0.5 * Math.Cos(ph), 0.5 * Math.Sin(ph)); }, 1000);
        // WFM: девіація 50 кГц, тон 1 кГц
        Check("WFM", DemodMode.WFM, t => { double ph = 50000 / 1000.0 * Math.Sin(2 * Math.PI * 1000 * t); return (0.5 * Math.Cos(ph), 0.5 * Math.Sin(ph)); }, 1000);
        // AM: 50 % модуляція тоном 800 Гц
        Check("AM", DemodMode.AM, t => { double a = 0.4 * (1 + 0.5 * Math.Sin(2 * Math.PI * 800 * t)); return (a, 0); }, 800);
        // USB: тон +1 кГц від несучої → 1 кГц; LSB: тон −1,2 кГц → 1,2 кГц
        Check("USB", DemodMode.USB, t => (0.3 * Math.Cos(2 * Math.PI * 1000 * t), 0.3 * Math.Sin(2 * Math.PI * 1000 * t)), 1000);
        Check("LSB", DemodMode.LSB, t => (0.3 * Math.Cos(-2 * Math.PI * 1200 * t), 0.3 * Math.Sin(-2 * Math.PI * 1200 * t)), 1200);
        // CW: несуча рівно на частоті → тон 700 Гц
        Check("CW", DemodMode.CW, t => (0.3, 0.0), 700);
        // точне налаштування: несуча на +2 кГц, ShiftHz = 2000 → NFM без тону; USB зі зсувом 1000 → тон 1 кГц
        Check("USB зі зсувом", DemodMode.USB, t => (0.3 * Math.Cos(2 * Math.PI * 3000 * t), 0.3 * Math.Sin(2 * Math.PI * 3000 * t)), 1000, 2000);
        rep.AppendLine($"пройдено {ok} / {tot}");
        return rep.ToString();
    }
}
