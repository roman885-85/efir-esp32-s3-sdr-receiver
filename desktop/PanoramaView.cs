// Екран «Панорама»: увесь діапазон приймача 1840–2720 МГц. Угорі — рівень (поточний і утримання максимуму),
// унизу — зайнятість (% часу понад шум, кольором — наскільки постійно), між ними — лінійка діапазонів зв'язку.
// Подвійне клацання — перейти на Спектр на цій частоті; під мишею — частота, рівень, зайнятість.
using System;
using System.Globalization;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Platform;

namespace Efir;

public sealed class PanoramaView : Control
{
    PanoData? _d;
    public PanoData? Data { get => _d; set { _d = value; InvalidateVisual(); } }
    public event Action<int>? OpenSpectrum;     // двічі клацнули — Спектр на цій частоті
    public event Action<string>? Hover;
    double? _hoverX;
    int[] _pix = Array.Empty<int>();
    WriteableBitmap? _bmp;
    static readonly bool[] _excl = MakeExcl();
    static bool[] MakeExcl() { var e = new bool[PanoData.Cols]; for (int c = 0; c < PanoData.Cols; c++) e[c] = PanoData.Excluded(PanoData.ColMhzAt(c)); return e; }

    static readonly Typeface Face = new(FontFamily.Default);
    static FormattedText Txt(string s, double size, IBrush b) => new(s, CultureInfo.CurrentCulture, FlowDirection.LeftToRight, Face, size, b);
    static IBrush B(uint rgb, byte a = 255) => new SolidColorBrush(Color.FromArgb(a, (byte)(rgb >> 16), (byte)(rgb >> 8), (byte)rgb));
    static readonly IBrush Bg = B(0x070A14), AxisB = B(0x8E9AB8), LevelFill = B(0x1F8A55, 150), Hatch = B(0x2A3046);
    static readonly IPen GridPen = new Pen(B(0x1C2438), 1), LevelPen = new Pen(B(0x46E68C), 1.2), MaxPen = new Pen(B(0xFFC83C, 180), 1),
        CursorPen = new Pen(B(0xFF5AD2), 1, new DashStyle(new double[] { 3, 3 }, 0)), DashPen = new Pen(B(0x2A3350), 1, new DashStyle(new double[] { 2, 3 }, 0));

    public PanoramaView()
    {
        Cursor = new Cursor(StandardCursorType.Cross);
        PointerMoved += (_, e) => { _hoverX = e.GetPosition(this).X; Hover?.Invoke(Describe(_hoverX.Value)); InvalidateVisual(); };
        PointerExited += (_, _) => { _hoverX = null; Hover?.Invoke(""); InvalidateVisual(); };
        PointerPressed += (_, e) => { if (e.ClickCount == 2) OpenSpectrum?.Invoke((int)Math.Round(MhzAt(e.GetPosition(this).X))); };
    }

    double MhzAt(double x) => Dsp.MinMhz + x / Math.Max(1, Bounds.Width) * (Dsp.MaxMhz - Dsp.MinMhz);
    double XAt(double mhz) => (mhz - Dsp.MinMhz) / (Dsp.MaxMhz - Dsp.MinMhz) * Bounds.Width;

    string Describe(double x)
    {
        if (_d == null) return "";
        double mhz = MhzAt(x);
        int c = (int)((mhz - Dsp.MinMhz) / PanoData.ColMhz);
        if (c < 0 || c >= PanoData.Cols) return "";
        string band = Dsp.BandAt(mhz);
        string s = $"{mhz.ToString("0.0", CultureInfo.InvariantCulture)} МГц" + (band.Length > 0 ? " · " + band : "");
        if (PanoData.Excluded(mhz)) return s + ": власна завада плати (кварц 40 МГц чи USB 48 МГц) — прибрано";
        if (!float.IsNaN(_d.Cur[c])) s += $": рівень {_d.Cur[c]:0} дБFS, максимум {_d.Max[c]:0}";
        if (_d.OccN[c] > 0) s += $", зайнято {100.0 * _d.Occ[c] / _d.OccN[c]:0} % часу";
        return s + " · двічі клацніть — Спектр тут";
    }

    public override void Render(DrawingContext ctx)
    {
        long t0 = System.Diagnostics.Stopwatch.GetTimestamp();
        Draw(ctx);
        RenderStats.Add("PanoramaView", System.Diagnostics.Stopwatch.GetElapsedTime(t0).TotalMilliseconds);
    }

    void Draw(DrawingContext ctx)
    {
        double W = Bounds.Width, H = Bounds.Height;
        ctx.FillRectangle(Bg, new Rect(0, 0, W, H));
        if (W < 100 || H < 120) return;
        const double axisH = 18, bandH = 30;
        double occH = Math.Max(60, (H - axisH - bandH) * 0.38), lvlTop = 18, lvlBottom = H - axisH - bandH - occH - 6;
        double occTop = lvlBottom + bandH, occBottom = occTop + occH;
        if (_d == null)
        {
            var t0 = Txt("Перейдіть на вкладку «Панорама» з підключеною платою — пульт сам обійде весь діапазон", 13, AxisB);
            ctx.DrawText(t0, new Point((W - t0.Width) / 2, (H - t0.Height) / 2));
            return;
        }
        // шкала рівня — автоматично за шумом і піками
        float lo = float.MaxValue, hi = float.MinValue;
        for (int c = 0; c < PanoData.Cols; c++)
        {
            if (!float.IsNaN(_d.Cur[c])) lo = MathF.Min(lo, _d.Cur[c]);
            if (!float.IsNaN(_d.Max[c])) hi = MathF.Max(hi, _d.Max[c]);
        }
        if (lo > hi) { lo = -70; hi = -20; }
        lo -= 3; hi += 5;
        double LY(float db) => lvlBottom - (db - lo) / (hi - lo) * (lvlBottom - lvlTop);
        for (int k = 1; k < PanoData.Windows; k++) { double x = XAt(Dsp.MinMhz + 80 * k); ctx.DrawLine(GridPen, new Point(x, lvlTop), new Point(x, occBottom)); }
        // поточне вікно свіпу
        double wx = XAt(Dsp.MinMhz + 80 * _d.Window);
        ctx.FillRectangle(B(0x37E1FF, 22), new Rect(wx, lvlTop, XAt(Dsp.MinMhz + 80) , lvlBottom - lvlTop));
        double colW = W / PanoData.Cols;
        int stepCols = Math.Max(1, (int)Math.Floor(PanoData.Cols / W));
        // рівень: заливка поточного + лінія максимуму
        var gCur = new StreamGeometry(); var gMax = new StreamGeometry();
        using (var gc = gCur.Open())
        using (var gm = gMax.Open())
        {
            bool sc = false, sm = false;
            for (int c = 0; c < PanoData.Cols; c += stepCols)
            {
                float v = float.NaN, m = float.NaN;
                for (int j = 0; j < stepCols && c + j < PanoData.Cols; j++)
                {
                    float a = _d.Cur[c + j], b = _d.Max[c + j];
                    if (!float.IsNaN(a) && (float.IsNaN(v) || a > v)) v = a;
                    if (!float.IsNaN(b) && (float.IsNaN(m) || b > m)) m = b;
                }
                double x = (c + stepCols / 2.0) * colW;
                if (float.IsNaN(v)) { if (sc) { gc.LineTo(new Point(x, lvlBottom)); gc.EndFigure(true); sc = false; } }
                else
                {
                    double y = Math.Clamp(LY(v), lvlTop, lvlBottom);
                    if (!sc) { gc.BeginFigure(new Point(x, lvlBottom), true); sc = true; }
                    gc.LineTo(new Point(x, y));
                }
                if (float.IsNaN(m)) { if (sm) { gm.EndFigure(false); sm = false; } }
                else
                {
                    double y = Math.Clamp(LY(m), lvlTop, lvlBottom);
                    if (!sm) { gm.BeginFigure(new Point(x, y), false); sm = true; } else gm.LineTo(new Point(x, y));
                }
            }
            if (sc) { gc.LineTo(new Point(W, lvlBottom)); gc.EndFigure(true); }
            if (sm) gm.EndFigure(false);
        }
        ctx.DrawGeometry(LevelFill, LevelPen, gCur);
        ctx.DrawGeometry(null, MaxPen, gMax);
        var lt = Txt($"рівень, дБFS (зелене — зараз, жовте — максимум) · проходів: {_d.Passes}", 11, AxisB);
        ctx.FillRectangle(B(0x070A14, 210), new Rect(2, 0, lt.Width + 6, lt.Height + 2));
        ctx.DrawText(lt, new Point(4, 1));
        // лінійка діапазонів між панелями
        double rulerY = lvlBottom + 6;
        double lastEnd = -1000;
        foreach (var b in Dsp.Bands)
        {
            if (b.hi <= Dsp.MinMhz || b.lo >= Dsp.MaxMhz) continue;
            double xa = XAt(Math.Max(b.lo, Dsp.MinMhz)), xb = XAt(Math.Min(b.hi, Dsp.MaxMhz));
            ctx.FillRectangle(B(b.rgb), new Rect(xa, rulerY, Math.Max(1, xb - xa), 5));
            var t = Txt(b.name, 11, B(b.rgb));
            double tx = Math.Clamp((xa + xb - t.Width) / 2, 0, W - t.Width);
            if (xb - xa > 14 && tx > lastEnd + 4) { ctx.DrawText(t, new Point(tx, rulerY + 7)); lastEnd = tx + t.Width; }
        }
        // зайнятість
        // стовпчики — у готову картинку (одна операція малювання); прибрані власні завади — сіра риска внизу
        int bw = Math.Max(1, (int)W), bh = Math.Max(1, (int)occH);
        if (_pix.Length != bw * bh) { _pix = new int[bw * bh]; _bmp = new WriteableBitmap(new PixelSize(bw, bh), new Vector(96, 96), PixelFormat.Bgra8888, AlphaFormat.Opaque); }
        Array.Fill(_pix, unchecked((int)0xFF070A14));
        for (int px = 0; px < bw; px++)
        {
            int a = (int)(px / colW), bcol = Math.Min(PanoData.Cols, (int)((px + 1) / colW) + 1);
            double p = -1; bool excl = true;
            for (int c = a; c < bcol; c++)
            {
                if (!_excl[c]) excl = false;
                if (_d.OccN[c] > 0) p = Math.Max(p, 100.0 * _d.Occ[c] / _d.OccN[c]);
            }
            int h = excl ? 3 : Math.Min(bh, (int)Math.Round(bh * p / 100));
            if (!excl && p <= 0) continue;
            int col = excl ? unchecked((int)0xFF2A3046) : unchecked((int)UtilView.BucketArgb[UtilView.BucketOf(p)]);
            for (int y = bh - h; y < bh; y++) _pix[y * bw + px] = col;
        }
        using (var fb = _bmp!.Lock()) for (int y = 0; y < bh; y++) System.Runtime.InteropServices.Marshal.Copy(_pix, y * bw, fb.Address + y * fb.RowBytes, bw);
        ctx.DrawImage(_bmp, new Rect(0, 0, bw, bh), new Rect(0, occBottom - bh, bw, bh));
        foreach (var q in new[] { 0.25, 0.5, 0.75 }) ctx.DrawLine(DashPen, new Point(0, occBottom - occH * q), new Point(W, occBottom - occH * q));
        var ot = Txt("зайнятість, % часу понад шум: червоне — постійно, жовте — часто, зелене — зрідка", 11, AxisB);
        ctx.FillRectangle(B(0x070A14, 210), new Rect(2, occTop, ot.Width + 6, ot.Height + 2));
        ctx.DrawText(ot, new Point(4, occTop + 1));
        // вісь частот
        for (int f = Dsp.MinMhz; f <= Dsp.MaxMhz; f += 80)
        {
            var t = Txt(f.ToString(CultureInfo.InvariantCulture), 11, AxisB);
            double x = XAt(f);
            ctx.DrawText(t, new Point(Math.Clamp(x - t.Width / 2, 0, W - t.Width), H - axisH + 2));
        }
        if (_hoverX is { } hx) ctx.DrawLine(CursorPen, new Point(hx, lvlTop), new Point(hx, occBottom));
    }
}

// Велика шкала частоти, як у SDR++/SDR#: коліщатко над цифрою міняє її розряд, клацання по верхній/нижній половині —
// +1/−1 у розряді; Enter у полі під шкалою — ввести частоту цифрами.
public sealed class FreqDisplay : Control
{
    int _mhz = 2441;
    public int Mhz { get => _mhz; set { _mhz = Math.Clamp(value, Dsp.MinMhz, Dsp.MaxMhz); InvalidateVisual(); } }
    public event Action<int>? Changed;
    static readonly Typeface Mono = new(new FontFamily("Menlo, Consolas, Courier New, monospace"), FontStyle.Normal, FontWeight.Bold);
    static readonly IBrush Digit = new SolidColorBrush(Color.FromRgb(230, 240, 255)), Dim = new SolidColorBrush(Color.FromRgb(120, 132, 160)),
        Hi = new SolidColorBrush(Color.FromArgb(50, 55, 225, 255));
    int _hover = -1;
    const double Size = 26;

    public FreqDisplay()
    {
        Width = 4 * 19 + 60; Height = 38;
        Cursor = new Cursor(StandardCursorType.Hand);
        ToolTip.SetTip(this, "Коліщатко над цифрою — змінити її; клацання вгорі/внизу цифри — +1/−1");
        PointerMoved += (_, e) => { int h = DigitAt(e.GetPosition(this).X); if (h != _hover) { _hover = h; InvalidateVisual(); } };
        PointerExited += (_, _) => { _hover = -1; InvalidateVisual(); };
        PointerWheelChanged += (_, e) => { int d = DigitAt(e.GetPosition(this).X); if (d >= 0) Step(d, e.Delta.Y > 0 ? 1 : -1); e.Handled = true; };
        PointerPressed += (_, e) => { var p = e.GetPosition(this); int d = DigitAt(p.X); if (d >= 0) Step(d, p.Y < Bounds.Height / 2 ? 1 : -1); };
    }

    double DigitW => 19;
    int DigitAt(double x) { int i = (int)(x / DigitW); return i >= 0 && i < 4 ? i : -1; }

    void Step(int digit, int dir)
    {
        int pow = (int)Math.Pow(10, 3 - digit);
        int v = Math.Clamp(_mhz + dir * pow, Dsp.MinMhz, Dsp.MaxMhz);
        if (v != _mhz) { _mhz = v; InvalidateVisual(); Changed?.Invoke(v); }
    }

    public override void Render(DrawingContext ctx)
    {
        string s = _mhz.ToString("0000", CultureInfo.InvariantCulture);
        for (int i = 0; i < 4; i++)
        {
            if (i == _hover) ctx.FillRectangle(Hi, new Rect(i * DigitW, 2, DigitW - 1, Bounds.Height - 4));
            var t = new FormattedText(s[i].ToString(), CultureInfo.InvariantCulture, FlowDirection.LeftToRight, Mono, Size, Digit);
            ctx.DrawText(t, new Point(i * DigitW + (DigitW - t.Width) / 2, (Bounds.Height - t.Height) / 2));
        }
        var u = new FormattedText("МГц", CultureInfo.CurrentCulture, FlowDirection.LeftToRight, new Typeface(FontFamily.Default), 14, Dim);
        ctx.DrawText(u, new Point(4 * DigitW + 6, (Bounds.Height - u.Height) / 2 + 3));
    }
}
