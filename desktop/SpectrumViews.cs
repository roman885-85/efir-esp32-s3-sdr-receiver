// Екран «Спектр»: модель накопичення (поточний, середнє, утримання максимуму, водоспад, завантаженість ефіру)
// і три власні елементи малювання — спектр, водоспад, завантаженість із оцінкою каналів Wi-Fi.
// Керування мишею — як у SDR++/SDR#: клацання — маркер, подвійне клацання — перейти на частоту, перетягування — зсунути
// огляд, коліщатко — ширина огляду (80/40/16 МГц), права кнопка — прибрати маркер.
// Завантаженість — як «utilization / duty cycle» у Chanalyzer: яку частку кадрів сигнал на 8 дБ вище шуму кадру.
// Швидкодія (вимога «без гальмувань»): спектр оновлюється ~50 разів/с; водоспад — кільцевий буфер, у картинку пишемо
// лише нові рядки; стовпчики завантаженості — по одній фігурі на колір; підписи — з кешу; час малювання кожного
// елемента міряємо (RenderStats) і друкуємо в автоперевірці.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;
using Avalonia.Media.Immutable;
using Avalonia.Media.Imaging;
using Avalonia.Platform;
using Avalonia.Threading;

namespace Efir;

// Скільки триває малювання кожного елемента: середнє й найдовше (мс), кадрів — для перевірки «без гальмувань».
public static class RenderStats
{
    static readonly Dictionary<string, List<double>> D = new();
    static readonly Dictionary<string, int> Seen = new();
    public static void Add(string name, double ms)
    {
        lock (D)
        {
            Seen.TryGetValue(name, out var k); Seen[name] = k + 1;
            if (k < 10) return; // перші кадри — прогрів (JIT), не рахуємо
            if (!D.TryGetValue(name, out var l)) D[name] = l = new List<double>();
            l.Add(ms);
        }
    }
    public static string Report(bool reset = true)
    {
        lock (D)
        {
            var parts = new List<string>();
            foreach (var kv in D)
            {
                var l = kv.Value; if (l.Count == 0) continue;
                var a = l.ToArray(); Array.Sort(a);
                double avg = 0; foreach (var x in a) avg += x; avg /= a.Length;
                parts.Add($"{kv.Key}: {a.Length} кадрів, сер. {avg:0.0} мс, 95 % ≤ {a[(int)(a.Length * 0.95)]:0.0} мс, найдовше {a[^1]:0.0} мс");
            }
            if (reset) D.Clear();
            return string.Join("; ", parts);
        }
    }
}

public sealed class SpectrumModel
{
    public double Lo = 2441, Msps = 80;
    public int Nfft = 1024, From, To;
    public float[]? Cur, Avg, Max;
    public int[]? Util;
    public long Frames;                    // кадрів плати, урахованих у завантаженості
    public float Floor = -60;
    public float Top = -10, Range = 70;     // шкала дБFS: верх і висота
    public bool AutoScale = true, ShowMax = true, ShowAvg = true;
    public double? Marker;                  // МГц
    public int Gain = -1;
    public bool[] Spur = Array.Empty<bool>();       // бін — на власній заваді плати (рахуємо раз на огляд)
    public float[] UtilPct = Array.Empty<float>();  // завантаженість бінів, % (рахуємо 4 рази/с)
    public const int WfH = 600;             // рядків водоспаду (25 рядків/с → 24 с історії)
    public int[] Wf = Array.Empty<int>();
    public int WfW, WfHead;                 // кільце: найновіший рядок — WfHead
    public bool WfFull = true;              // переписати всю картинку (зсув огляду, новий огляд)
    public int WfNew;                       // нових рядків від минулого малювання
    double[] _wfAcc = Array.Empty<double>();
    int _wfAccN;
    readonly Stopwatch _clock = Stopwatch.StartNew();
    double _lastRow, _lastUtil;
    public event Action? Changed, UtilChanged;

    public double MhzOfBin(double i) => Dsp.BinMhz(Lo, Msps, Nfft, i);
    public double BinOfMhz(double mhz) => (mhz - Lo) * Nfft / Msps + Nfft / 2.0;
    public double ViewLo => MhzOfBin(From);
    public double ViewHi => MhzOfBin(To);
    public bool HasData => Cur != null;

    public void ResetAccum()
    {
        Avg = null; Max = null; Frames = 0;
        if (Util != null) Array.Clear(Util);
        Changed?.Invoke(); UtilChanged?.Invoke();
    }

    public void Add(SpecFrame f)
    {
        bool sameView = f.Nfft == Nfft && f.Msps == Msps && Cur != null;
        double shiftBins = sameView ? (f.Lo - Lo) * Nfft / Msps : 0;
        if (!sameView || shiftBins != 0)
        {
            int from = (int)(f.Nfft * (1 - Dsp.Usable) / 2);
            if (sameView && Math.Abs(shiftBins) < (To - From)) ShiftWaterfall((int)Math.Round(shiftBins));
            else { WfW = f.Nfft - 2 * from; Wf = new int[WfW * WfH]; Array.Fill(Wf, unchecked((int)0xFF000020)); WfHead = 0; }
            WfFull = true;
            Lo = f.Lo; Msps = f.Msps; Nfft = f.Nfft; From = from; To = f.Nfft - from;
            Avg = null; Max = null; Util = new int[f.Nfft]; Frames = 0;
            _wfAcc = new double[f.Nfft]; _wfAccN = 0;
            Spur = new bool[f.Nfft]; UtilPct = new float[f.Nfft];
            for (int i = 0; i < f.Nfft; i++) Spur[i] = Dsp.OwnSpur(MhzOfBin(i));
        }
        Cur = f.Db;
        Gain = f.Gain;
        Floor = Dsp.Percentile(f.Db, From, To, 0.2);
        if (Avg == null) Avg = (float[])f.Db.Clone();
        else for (int i = 0; i < Nfft; i++) Avg[i] = Avg[i] * 0.92f + f.Db[i] * 0.08f;
        var fmax = f.MaxDb ?? f.Db;
        if (Max == null) Max = (float[])fmax.Clone();
        else for (int i = 0; i < Nfft; i++) if (fmax[i] > Max[i]) Max[i] = fmax[i];
        if (f.Occ != null) for (int i = From; i < To; i++) Util![i] += f.Occ[i];
        Frames += f.Frames;
        if (AutoScale)
        {
            float peak = float.MinValue;
            for (int i = From; i < To; i++) if (Avg[i] > peak) peak = Avg[i];
            float top = MathF.Max(peak + 8, Floor + 35), range = MathF.Max(40, top - (Floor - 12));
            Top = Frames <= f.Frames ? top : Top + (top - Top) * 0.05f;
            Range = Frames <= f.Frames ? range : Range + (range - Range) * 0.05f;
        }
        // водоспад: рядок — середнє кадрів за 40 мс (25 рядків/с)
        for (int i = From; i < To; i++) _wfAcc[i] += Math.Pow(10, f.Db[i] / 10);
        _wfAccN++;
        double t = _clock.Elapsed.TotalSeconds;
        if (t - _lastRow >= 0.04) { _lastRow = t; PushWaterfall(); }
        Changed?.Invoke();
        if (t - _lastUtil >= 0.25)
        {
            _lastUtil = t;
            for (int i = From; i < To; i++) UtilPct[i] = Frames > 0 ? 100f * Util![i] / Frames : 0;
            UtilChanged?.Invoke();
        }
    }

    void ShiftWaterfall(int bins) // огляд зсунувся: старі рядки їдуть за частотою, як карта під пальцем
    {
        var row = new int[WfW];
        for (int y = 0; y < WfH; y++)
        {
            Array.Fill(row, unchecked((int)0xFF000020));
            for (int x = 0; x < WfW; x++)
            {
                int sx = x + bins;
                if (sx >= 0 && sx < WfW) row[x] = Wf[y * WfW + sx];
            }
            Array.Copy(row, 0, Wf, y * WfW, WfW);
        }
    }

    void PushWaterfall()
    {
        if (_wfAccN == 0) return;
        WfHead = (WfHead - 1 + WfH) % WfH; // новий рядок — згори (як у NetAlly/Chanalyzer)
        float lo = Top - Range;
        int o = WfHead * WfW;
        for (int x = 0; x < WfW; x++)
        {
            float db = (float)(10 * Math.Log10(_wfAcc[From + x] / _wfAccN + 1e-12));
            float v = (db - lo) / Range;
            Wf[o + x] = unchecked((int)Dsp.Palette[(int)(Math.Clamp(v, 0f, 1f) * 255)]);
        }
        Array.Clear(_wfAcc); _wfAccN = 0;
        WfNew = Math.Min(WfH, WfNew + 1);
    }

    public double UtilAt(int bin) => Frames > 0 && Util != null && bin >= 0 && bin < Util.Length ? 100.0 * Util[bin] / Frames : double.NaN;

    // Завантаженість каналу Wi-Fi: середня по ±10 МГц від центру — по видимій частині, якщо видно хоча б половину каналу.
    public double ChannelUtil(int ch)
    {
        double c = Dsp.WifiMhz(ch), lo = Math.Max(c - 10, ViewLo), hi = Math.Min(c + 10, ViewHi);
        if (hi - lo < 10 || Frames == 0) return double.NaN;
        int a = (int)Math.Ceiling(BinOfMhz(lo)), b = (int)Math.Floor(BinOfMhz(hi));
        double s = 0; int n = 0;
        for (int i = Math.Max(a, From); i <= Math.Min(b, To - 1); i++) if (!Spur[i]) { s += UtilPct[i]; n++; }
        return n > 0 ? s / n : double.NaN;
    }

    // Пік огляду — оминаючи власні завади плати (як маркер «пік» на приладі).
    public int PeakBin()
    {
        if (Cur == null) return -1;
        int best = -1;
        for (int i = From; i < To; i++)
            if (!Spur[i] && (best < 0 || Cur[i] > Cur[best])) best = i;
        return best;
    }
}

// Спільне для спектра, водоспаду й завантаженості: перетворення X↔МГц, керування мишею, кеш підписів.
public abstract class FreqPlot : Control
{
    protected SpectrumModel? M;
    public event Action<double>? TuneRequested; // нова середина огляду, МГц (з дробом — для вузького огляду «Слухати»)
    public event Action<int>? ZoomRequested;   // +1 — вужче, −1 — ширше
    double? _dragX;
    double _dragOffset;
    protected double DragOffsetPx => _dragOffset;
    bool _invalidPending;

    public void Attach(SpectrumModel m, bool utilOnly = false)
    {
        M = m;
        // перемальовуємо не частіше за кадр екрана: кілька подій між кадрами — одне малювання
        void Req() { if (_invalidPending) return; _invalidPending = true; Dispatcher.UIThread.Post(() => { _invalidPending = false; InvalidateVisual(); }, DispatcherPriority.Render); }
        if (utilOnly) m.UtilChanged += Req; else m.Changed += Req;
        Cursor = new Cursor(StandardCursorType.Cross);
    }

    protected double X(double mhz) => M == null ? 0 : (mhz - M.ViewLo) / (M.ViewHi - M.ViewLo) * Bounds.Width + _dragOffset;
    protected double Mhz(double x) => M == null ? 0 : M.ViewLo + (x - _dragOffset) / Bounds.Width * (M.ViewHi - M.ViewLo);

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);
        if (M == null || !M.HasData) return;
        var pt = e.GetCurrentPoint(this);
        if (pt.Properties.IsRightButtonPressed) { M.Marker = null; InvalidateAll(); return; }
        if (e.ClickCount == 2) { TuneRequested?.Invoke(Mhz(pt.Position.X)); return; }
        _dragX = pt.Position.X; _dragOffset = 0;
        e.Pointer.Capture(this);
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        if (_dragX is { } x0 && M != null)
        {
            double dx = e.GetPosition(this).X - x0;
            if (Math.Abs(dx) > 4) { _dragOffset = dx; InvalidateAll(); }
        }
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        base.OnPointerReleased(e);
        if (_dragX is not { } x0 || M == null) return;
        double x = e.GetPosition(this).X;
        _dragX = null;
        e.Pointer.Capture(null);
        if (Math.Abs(x - x0) > 4) // перетягнули: огляд зсувається за пальцем, як карта
        {
            double mhzPerPx = (M.ViewHi - M.ViewLo) / Bounds.Width;
            double shift = -(x - x0) * mhzPerPx;
            _dragOffset = 0;
            TuneRequested?.Invoke(M.Lo + shift);
            InvalidateAll();
        }
        else { _dragOffset = 0; M.Marker = Mhz(x); InvalidateAll(); } // клацання — маркер
    }

    protected override void OnPointerWheelChanged(PointerWheelEventArgs e)
    {
        base.OnPointerWheelChanged(e);
        if (e.Delta.Y != 0) ZoomRequested?.Invoke(e.Delta.Y > 0 ? 1 : -1);
        e.Handled = true;
    }

    public static event Action? AnyChanged; // маркер чи зсув — перемалювати всі три елементи
    protected void InvalidateAll() { AnyChanged?.Invoke(); InvalidateVisual(); }

    protected static readonly Typeface Face = new(FontFamily.Default);
    static readonly Dictionary<(string, double, IBrush), FormattedText> TextCache = new();
    protected static FormattedText Txt(string s, double size, IBrush b)
    {
        var key = (s, size, b);
        if (TextCache.TryGetValue(key, out var t)) return t;
        if (TextCache.Count > 800) TextCache.Clear();
        t = new FormattedText(s, CultureInfo.CurrentCulture, FlowDirection.LeftToRight, Face, size, b);
        TextCache[key] = t;
        return t;
    }
    protected static ImmutableSolidColorBrush B(uint rgb, byte a = 255) => new ImmutableSolidColorBrush(Color.FromArgb(a, (byte)(rgb >> 16), (byte)(rgb >> 8), (byte)rgb));

    // Підписи частоти: крок 1/2/5/10/20 МГц так, щоб між підписами було ≥ 90 px.
    protected static double NiceStep(double mhzPerPx)
    {
        foreach (var s in new[] { 0.0005, 0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 20, 50 }) if (s / mhzPerPx >= 90) return s;
        return 100;
    }

    // Середній час малювання цього елемента: на повільному комп'ютері (чи у віртуальній машині без відеокарти) спектр
    // сам переходить на полегшене малювання — без заливки, сліди через піксель; щойно встигає — знову повне.
    protected double AvgDrawMs;
    protected bool Lite;
    int _frames;
    public sealed override void Render(DrawingContext ctx)
    {
        long t0 = Stopwatch.GetTimestamp();
        Draw(ctx);
        double ms = Stopwatch.GetElapsedTime(t0).TotalMilliseconds;
        if (++_frames > 20) // перші кадри — прогрів (JIT), за ними не судимо
        {
            AvgDrawMs = AvgDrawMs <= 0 ? ms : AvgDrawMs * 0.9 + ms * 0.1;
            if (!Lite && AvgDrawMs > 14) Lite = true; else if (Lite && AvgDrawMs < 7) Lite = false;
        }
        RenderStats.Add(GetType().Name + (Lite ? " (полегшено)" : ""), ms);
    }
    protected abstract void Draw(DrawingContext ctx);
}

public sealed class SpectrumView : FreqPlot
{
    static readonly IBrush Bg = B(0x070A14), AxisB = B(0x8E9AB8), CurFill = B(0x22C8E8, 60),
        MarkB = B(0xFF5AD2), PeakB = B(0xFFD36B), SpurB = B(0x6B7390), WifiB = B(0x50D2EB, 40), LabelBg = B(0x070A14, 200);
    static readonly IPen GridPen = new ImmutablePen(B(0x1C2438), 1), CurPen = new ImmutablePen(B(0x37E1FF), 1.4), AvgPen = new ImmutablePen(B(0xE6EEFF, 150), 1),
        MaxPen = new ImmutablePen(B(0xFFC83C, 170), 1), MarkPen = new ImmutablePen(B(0xFF5AD2), 1, new ImmutableDashStyle(new double[] { 3, 3 }, 0)),
        ChanPen = new ImmutablePen(B(0x50D2EB, 120), 1);
    static readonly Dictionary<uint, IBrush> BandBrushes = new();
    static readonly IBrush PassB = B(0x37E1FF, 28);
    static readonly IPen TuneLinePen = new ImmutablePen(B(0xFF5050), 1.5);
    public (double lo, double hi, double centre)? Passband; // МГц
    const double BandH = 16, AxisH = 18, DbW = 40;

    static IBrush BandBrush(uint rgb, byte a) { uint k = rgb | ((uint)a << 24); if (!BandBrushes.TryGetValue(k, out var b)) BandBrushes[k] = b = B(rgb, a); return b; }

    protected override void Draw(DrawingContext ctx)
    {
        double W = Bounds.Width, H = Bounds.Height;
        ctx.FillRectangle(Bg, new Rect(0, 0, W, H));
        if (M == null || !M.HasData || W < 50 || H < 60)
        {
            var t = Txt("Підключіть плату й натисніть «Пуск» — спектр рахує сам пульт", 13, AxisB);
            ctx.DrawText(t, new Point((W - t.Width) / 2, (H - t.Height) / 2));
            return;
        }
        double top = BandH + 2, bottom = H - AxisH, ph = bottom - top;
        double Y(float db) => top + (M.Top - db) / M.Range * ph;
        for (int d = (int)Math.Ceiling((M.Top - M.Range) / 10) * 10; d <= M.Top; d += 10)
        {
            double y = Y(d);
            ctx.DrawLine(GridPen, new Point(DbW, y), new Point(W, y));
            var t = Txt(d.ToString(CultureInfo.InvariantCulture), 10, AxisB);
            ctx.DrawText(t, new Point(DbW - t.Width - 4, y - t.Height / 2));
        }
        double mpp = (M.ViewHi - M.ViewLo) / W, step = NiceStep(mpp);
        for (double f = Math.Ceiling(Mhz(0) / step) * step; f <= Mhz(W); f += step)
        {
            double x = X(f);
            ctx.DrawLine(GridPen, new Point(x, top), new Point(x, bottom));
            var t = Txt(f.ToString(step < 0.01 ? "0.0000" : step < 0.1 ? "0.000" : step < 1 ? "0.0" : "0", CultureInfo.InvariantCulture), 11, AxisB);
            ctx.DrawText(t, new Point(Math.Clamp(x - t.Width / 2, 0, W - t.Width), bottom + 2));
        }
        using (ctx.PushClip(new Rect(0, 0, W, H)))
        {
            foreach (var b in Dsp.Bands)
            {
                double xa = X(b.lo), xb = X(b.hi);
                if (xb < 0 || xa > W) continue;
                ctx.FillRectangle(BandBrush(b.rgb, 70), new Rect(Math.Max(0, xa), 0, Math.Min(W, xb) - Math.Max(0, xa), BandH));
                var t = Txt(b.name, 11, BandBrush(b.rgb, 255));
                double tx = Math.Clamp((Math.Max(0, xa) + Math.Min(W, xb) - t.Width) / 2, 0, W - t.Width);
                if (Math.Min(W, xb) - Math.Max(0, xa) > t.Width + 4) ctx.DrawText(t, new Point(tx, 1));
            }
            for (int ch = 1; ch <= 13 && M.ViewHi - M.ViewLo > 10; ch++) // дужки каналів — лише на широких оглядах
            {
                double c = Dsp.WifiMhz(ch), xa = X(c - 10), xb = X(c + 10);
                if (xb < 0 || xa > W || xb - xa < 30) continue;
                var g = new StreamGeometry();
                using (var gc = g.Open())
                {
                    gc.BeginFigure(new Point(xa, bottom), false);
                    gc.QuadraticBezierTo(new Point((xa + xb) / 2, bottom - ph * 0.35), new Point(xb, bottom));
                    gc.EndFigure(false);
                }
                ctx.DrawGeometry(null, ChanPen, g);
                var t = Txt(ch.ToString(CultureInfo.InvariantCulture), 10, WifiB);
                ctx.DrawText(t, new Point((xa + xb - t.Width) / 2, bottom - ph * 0.19 - t.Height));
            }
            if (M.ShowMax && M.Max != null) ctx.DrawGeometry(null, MaxPen, Trace(M.Max, Y, false, bottom));
            if (M.ShowAvg && M.Avg != null) ctx.DrawGeometry(null, AvgPen, Trace(M.Avg, Y, false, bottom));
            if (!Lite) ctx.DrawGeometry(CurFill, null, Trace(M.Cur!, Y, true, bottom));
            ctx.DrawGeometry(null, CurPen, Trace(M.Cur!, Y, false, bottom));
            for (int k = (int)Math.Floor(M.ViewLo / 40); k <= (int)Math.Ceiling(M.ViewHi / 40); k++) SpurMark(ctx, k * 40.0, bottom);
            for (int k = (int)Math.Floor(M.ViewLo / 48); k <= (int)Math.Ceiling(M.ViewHi / 48); k++) SpurMark(ctx, k * 48.0, bottom);
            if (Passband is { } pb) // смуга прийому демодулятора (вкладка «Слухати»)
            {
                double xa = X(pb.lo), xb = X(pb.hi);
                ctx.FillRectangle(PassB, new Rect(xa, top, Math.Max(1, xb - xa), bottom - top));
                ctx.DrawLine(TuneLinePen, new Point(X(pb.centre), top), new Point(X(pb.centre), bottom));
            }
            int pk = M.PeakBin();
            if (pk >= 0)
            {
                var t = new FormattedText($"пік {M.MhzOfBin(pk).ToString("0.00", CultureInfo.InvariantCulture)} МГц  {M.Cur![pk]:0} дБFS",
                                          CultureInfo.CurrentCulture, FlowDirection.LeftToRight, Face, 12, PeakB);
                ctx.DrawText(t, new Point(W - t.Width - 6, top + 2));
            }
            if (M.Marker is { } mk)
            {
                double x = X(mk);
                ctx.DrawLine(MarkPen, new Point(x, top), new Point(x, bottom));
                int bin = (int)Math.Round(M.BinOfMhz(mk));
                if (bin >= M.From && bin < M.To)
                {
                    string s = $"{mk.ToString("0.00", CultureInfo.InvariantCulture)} МГц  {M.Cur![bin]:0} дБFS  зайнято {M.UtilAt(bin):0} %";
                    if (Dsp.OwnSpur(mk)) s += "  (власна завада плати)";
                    var t = new FormattedText(s, CultureInfo.CurrentCulture, FlowDirection.LeftToRight, Face, 12, MarkB);
                    double tx = x + 6 + t.Width > W ? x - 6 - t.Width : x + 6;
                    ctx.FillRectangle(LabelBg, new Rect(tx - 3, top + 20, t.Width + 6, t.Height + 2));
                    ctx.DrawText(t, new Point(tx, top + 21));
                }
            }
        }
    }

    void SpurMark(DrawingContext ctx, double mhz, double bottom)
    {
        double x = X(mhz);
        if (x < 0 || x > Bounds.Width) return;
        var g = new StreamGeometry();
        using (var gc = g.Open()) { gc.BeginFigure(new Point(x, bottom - 7), true); gc.LineTo(new Point(x - 4, bottom)); gc.LineTo(new Point(x + 4, bottom)); gc.EndFigure(true); }
        ctx.DrawGeometry(SpurB, null, g);
    }

    StreamGeometry Trace(float[] db, Func<float, double> Y, bool filled, double bottom)
    {
        var g = new StreamGeometry();
        double W = Bounds.Width;
        using var gc = g.Open();
        int n = M!.To - M.From;
        double pxPerBin = W / n;
        bool started = false;
        double lastX = 0;
        int step = Math.Max(Lite ? 2 : 1, (int)Math.Floor((Lite ? 2 : 1) / pxPerBin)); // по стовпцю пікселів — максимум бінів
        for (int i = M.From; i < M.To; i += step)
        {
            float v = db[i];
            for (int j = 1; j < step && i + j < M.To; j++) v = MathF.Max(v, db[i + j]);
            double x = (i - M.From + step / 2.0) * pxPerBin + DragOffsetPx;
            double y = Math.Clamp(Y(v), 0, bottom);
            if (!started) { gc.BeginFigure(filled ? new Point(x, bottom) : new Point(x, y), filled); if (filled) gc.LineTo(new Point(x, y)); started = true; }
            else gc.LineTo(new Point(x, y));
            lastX = x;
        }
        if (filled && started) gc.LineTo(new Point(lastX, bottom));
        if (started) gc.EndFigure(filled);
        return g;
    }
}

public sealed class WaterfallView : FreqPlot
{
    WriteableBitmap? _bmp;
    static readonly IPen MarkPen = new ImmutablePen(new ImmutableSolidColorBrush(Color.FromArgb(200, 255, 90, 210)), 1, new ImmutableDashStyle(new double[] { 3, 3 }, 0));
    static readonly IBrush Bg = new ImmutableSolidColorBrush(Color.FromRgb(0, 0, 32));

    public WaterfallView() { RenderOptions.SetBitmapInterpolationMode(this, BitmapInterpolationMode.MediumQuality); }

    protected override void Draw(DrawingContext ctx)
    {
        double W = Bounds.Width, H = Bounds.Height;
        ctx.FillRectangle(Bg, new Rect(0, 0, W, H));
        if (M == null || !M.HasData || M.WfW == 0) return;
        int h = SpectrumModel.WfH;
        if (_bmp == null || _bmp.PixelSize.Width != M.WfW) { _bmp = new WriteableBitmap(new PixelSize(M.WfW, h), new Vector(96, 96), PixelFormat.Bgra8888, AlphaFormat.Opaque); M.WfFull = true; }
        using (var fb = _bmp.Lock())
        {
            if (M.WfFull) { for (int y = 0; y < h; y++) Marshal.Copy(M.Wf, y * M.WfW, fb.Address + y * fb.RowBytes, M.WfW); }
            else for (int k = 0; k < M.WfNew; k++) // лише нові рядки, на їхніх місцях у кільці
                {
                    int y = (M.WfHead + k) % h;
                    Marshal.Copy(M.Wf, y * M.WfW, fb.Address + y * fb.RowBytes, M.WfW);
                }
        }
        M.WfFull = false; M.WfNew = 0;
        // кільце: від найновішого рядка (WfHead) донизу, потім початок буфера
        int top = h - M.WfHead;
        double hTop = H * top / h;
        ctx.DrawImage(_bmp, new Rect(0, M.WfHead, M.WfW, top), new Rect(DragOffsetPx, 0, W, hTop));
        if (M.WfHead > 0) ctx.DrawImage(_bmp, new Rect(0, 0, M.WfW, M.WfHead), new Rect(DragOffsetPx, hTop, W, H - hTop));
        if (M.Marker is { } mk)
        {
            double x = X(mk);
            ctx.DrawLine(MarkPen, new Point(x, 0), new Point(x, H));
        }
    }
}

// Завантаженість ефіру (частка кадрів, коли сигнал на 8 дБ вище шуму) + оцінка каналів Wi-Fi і порада 1/6/11.
public sealed class UtilView : FreqPlot
{
    static readonly IBrush Bg = B(0x070A14), AxisB = B(0x8E9AB8), White = B(0xFFFFFF);
    static readonly IPen Grid = new ImmutablePen(B(0x2A3350), 1, new ImmutableDashStyle(new double[] { 2, 3 }, 0)), Frame = new ImmutablePen(B(0xFFFFFF), 2);
    static readonly IBrush[] Buckets = { B(0x1E784B), B(0x3CC364), B(0xEBBE28), B(0xF0463C) };
    public static readonly uint[] BucketArgb = { 0xFF1E784B, 0xFF3CC364, 0xFFEBBE28, 0xFFF0463C };
    int[] _pix = Array.Empty<int>();
    WriteableBitmap? _bmp;
    public static int BucketOf(double p) => p < 10 ? 0 : p < 30 ? 1 : p < 60 ? 2 : 3;
    public static IBrush ColorFor(double p) => Buckets[BucketOf(p)];
    const double ChipH = 22;

    protected override void Draw(DrawingContext ctx)
    {
        double W = Bounds.Width, H = Bounds.Height;
        ctx.FillRectangle(Bg, new Rect(0, 0, W, H));
        if (M == null || !M.HasData || M.Frames == 0) return;
        bool wifi = M.ViewLo < 2484 && M.ViewHi > 2400; // огляд зачіпає смугу Wi-Fi
        double bottom = H - (wifi ? ChipH + 2 : 2), ph = bottom - 4;
        int n = M.To - M.From;
        double pxPerBin = W / n;
        // стовпчики — у готову картинку (одна операція малювання замість тисячі прямокутників)
        int bw = Math.Max(1, (int)W), bh = Math.Max(1, (int)ph);
        if (_pix.Length != bw * bh) { _pix = new int[bw * bh]; _bmp = new WriteableBitmap(new PixelSize(bw, bh), new Vector(96, 96), PixelFormat.Bgra8888, AlphaFormat.Opaque); }
        Array.Fill(_pix, unchecked((int)0xFF070A14));
        for (int px = 0; px < bw; px++)
        {
            int a = M.From + (int)((px - DragOffsetPx) / pxPerBin), e = M.From + (int)((px + 1 - DragOffsetPx) / pxPerBin);
            float u = 0;
            for (int i = a; i <= Math.Max(a, e - 1); i++) if (i >= M.From && i < M.To && !M.Spur[i] && M.UtilPct[i] > u) u = M.UtilPct[i];
            if (u <= 0) continue;
            int hh = Math.Min(bh, (int)Math.Round(bh * u / 100));
            int col = unchecked((int)BucketArgb[BucketOf(u)]);
            for (int y = bh - hh; y < bh; y++) _pix[y * bw + px] = col;
        }
        using (var fb = _bmp!.Lock()) for (int y = 0; y < bh; y++) Marshal.Copy(_pix, y * bw, fb.Address + y * fb.RowBytes, bw);
        ctx.DrawImage(_bmp, new Rect(0, 0, bw, bh), new Rect(0, bottom - bh, bw, bh));
        foreach (var q in new[] { 0.25, 0.5, 0.75 }) ctx.DrawLine(Grid, new Point(0, bottom - ph * q), new Point(W, bottom - ph * q));
        var lab = new FormattedText($"завантаженість ефіру, % часу · кадрів плати: {M.Frames}", CultureInfo.CurrentCulture, FlowDirection.LeftToRight, Face, 11, AxisB);
        ctx.DrawText(lab, new Point(4, 2));
        if (!wifi) return;
        int best = -1; double bestU = double.MaxValue; bool all = true;
        foreach (var ch in new[] { 1, 6, 11 }) { double u = M.ChannelUtil(ch); if (double.IsNaN(u)) all = false; else if (u < bestU) { bestU = u; best = ch; } }
        if (!all) best = -1; // порада — лише коли видно всі три канали, що не перекриваються
        for (int ch = 1; ch <= 13; ch++)
        {
            double u = M.ChannelUtil(ch), x = X(Dsp.WifiMhz(ch));
            if (double.IsNaN(u) || x < 0 || x > W) continue;
            var t = Txt($"{ch}: {u:0}%", 11, White);
            var r = new Rect(x - t.Width / 2 - 4, H - ChipH, t.Width + 8, ChipH - 3);
            ctx.FillRectangle(ColorFor(u), r);
            if (ch == best) ctx.DrawRectangle(null, Frame, r);
            ctx.DrawText(t, new Point(r.X + 4, r.Y + (r.Height - t.Height) / 2));
        }
        var tip = best > 0
            ? Txt($"порада: канал {best} — найменше зайнятий із 1, 6, 11 (міняють у налаштуваннях роутера)", 11, White)
            : Txt("для поради щодо каналу роутера — огляд 80 МГц біля 2442 МГц (видно канали 1, 6 і 11)", 11, AxisB);
        ctx.DrawText(tip, new Point(W - tip.Width - 4, 2));
    }
}

// Шкала частоти з точністю до кГц (вкладка «Слухати»): 2441.350 — коліщатко над цифрою міняє її розряд.
public sealed class FreqDisplayKhz : Control
{
    long _khz = 2441000;
    public long Khz { get => _khz; set { _khz = Math.Clamp(value, Dsp.MinMhz * 1000L, Dsp.MaxMhz * 1000L); InvalidateVisual(); } }
    public event Action<long>? Changed;
    static readonly Typeface Mono = new(new FontFamily("Menlo, Consolas, Courier New, monospace"), FontStyle.Normal, FontWeight.Bold);
    static readonly IBrush Digit = new ImmutableSolidColorBrush(Color.FromRgb(230, 240, 255)), Dim = new ImmutableSolidColorBrush(Color.FromRgb(120, 132, 160)),
        Hi = new ImmutableSolidColorBrush(Color.FromArgb(50, 55, 225, 255));
    int _hover = -1;
    const double DW = 19, Size = 26, Dot = 10;
    public FreqDisplayKhz()
    {
        Width = 7 * DW + Dot + 50; Height = 38;
        Cursor = new Cursor(StandardCursorType.Hand);
        ToolTip.SetTip(this, "Коліщатко над цифрою — змінити її; клацання вгорі/внизу цифри — +1/−1");
        PointerMoved += (_, e) => { int h = DigitAt(e.GetPosition(this).X); if (h != _hover) { _hover = h; InvalidateVisual(); } };
        PointerExited += (_, _) => { _hover = -1; InvalidateVisual(); };
        PointerWheelChanged += (_, e) => { int d = DigitAt(e.GetPosition(this).X); if (d >= 0) Step(d, e.Delta.Y > 0 ? 1 : -1); e.Handled = true; };
        PointerPressed += (_, e) => { var p = e.GetPosition(this); int d = DigitAt(p.X); if (d >= 0) Step(d, p.Y < Bounds.Height / 2 ? 1 : -1); };
    }
    double XOf(int i) => i * DW + (i >= 4 ? Dot : 0);
    int DigitAt(double x) { for (int i = 0; i < 7; i++) if (x >= XOf(i) && x < XOf(i) + DW) return i; return -1; }
    void Step(int digit, int dir)
    {
        long pow = (long)Math.Pow(10, 6 - digit);
        long v = Math.Clamp(_khz + dir * pow, Dsp.MinMhz * 1000L, Dsp.MaxMhz * 1000L);
        if (v != _khz) { _khz = v; InvalidateVisual(); Changed?.Invoke(v); }
    }
    public override void Render(DrawingContext ctx)
    {
        string s = _khz.ToString("0000000", CultureInfo.InvariantCulture);
        for (int i = 0; i < 7; i++)
        {
            if (i == _hover) ctx.FillRectangle(Hi, new Rect(XOf(i), 2, DW - 1, Bounds.Height - 4));
            var t = new FormattedText(s[i].ToString(), CultureInfo.InvariantCulture, FlowDirection.LeftToRight, Mono, Size, i < 4 ? Digit : Dim);
            ctx.DrawText(t, new Point(XOf(i) + (DW - t.Width) / 2, (Bounds.Height - t.Height) / 2));
        }
        var dot = new FormattedText(".", CultureInfo.InvariantCulture, FlowDirection.LeftToRight, Mono, Size, Digit);
        ctx.DrawText(dot, new Point(4 * DW + (Dot - dot.Width) / 2, (Bounds.Height - dot.Height) / 2));
        var u = new FormattedText("МГц", CultureInfo.CurrentCulture, FlowDirection.LeftToRight, new Typeface(FontFamily.Default), 14, Dim);
        ctx.DrawText(u, new Point(7 * DW + Dot + 6, (Bounds.Height - u.Height) / 2 + 3));
    }
}
