// Рівень сигналу в часі: графік (LevelGraph) і смуга «зараз / найкраще» (LevelBar) — для «Моєї мережі», «Шукача»
// й стеження «Розумного дому». Межі якості — як на приладі: −67 дБм і вище — добре, до −78 — слабко, нижче — погано.
using System;
using System.Collections.Generic;
using System.Globalization;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Media;
using Avalonia.Media.Immutable;

namespace Efir;

public sealed class LevelGraph : Control
{
    readonly List<(double t, float v)> _pts = new();   // t — секунди від початку; v — NaN: не чули
    public double WindowSec = 120;
    public float Min = -100, Max = -30;                 // шкала; AutoRange — підлаштувати під дані
    public bool AutoRange;
    public float Good = -67, Fair = -78;                // межі якості (NaN — без них)
    public bool HigherIsBetter = true;
    public string Unit = "дБм";
    public readonly List<(double t, string label)> Marks = new();
    readonly System.Diagnostics.Stopwatch _clock = System.Diagnostics.Stopwatch.StartNew();
    public double Now => _clock.Elapsed.TotalSeconds;

    static readonly IBrush Bg = new ImmutableSolidColorBrush(Color.FromRgb(7, 10, 20)), Axis = new ImmutableSolidColorBrush(Color.FromRgb(142, 154, 184)),
        GoodB = new ImmutableSolidColorBrush(Color.FromRgb(60, 255, 120)), FairB = new ImmutableSolidColorBrush(Color.FromRgb(255, 210, 0)),
        BadB = new ImmutableSolidColorBrush(Color.FromRgb(255, 70, 60)), MarkB = new ImmutableSolidColorBrush(Color.FromRgb(255, 120, 220)),
        GoodZone = new ImmutableSolidColorBrush(Color.FromArgb(22, 60, 255, 120)), FairZone = new ImmutableSolidColorBrush(Color.FromArgb(18, 255, 210, 0));
    static readonly IPen GridPen = new ImmutablePen(new ImmutableSolidColorBrush(Color.FromRgb(28, 36, 56)), 1),
        GoodPen = new ImmutablePen(new ImmutableSolidColorBrush(Color.FromArgb(160, 40, 160, 80)), 1, new ImmutableDashStyle(new double[] { 4, 3 }, 0)),
        FairPen = new ImmutablePen(new ImmutableSolidColorBrush(Color.FromArgb(160, 190, 70, 60)), 1, new ImmutableDashStyle(new double[] { 4, 3 }, 0)),
        MarkPen = new ImmutablePen(new ImmutableSolidColorBrush(Color.FromArgb(200, 255, 120, 220)), 1, new ImmutableDashStyle(new double[] { 2, 3 }, 0));
    static readonly IPen GoodL = new ImmutablePen((IImmutableBrush)GoodB, 2), FairL = new ImmutablePen((IImmutableBrush)FairB, 2), BadL = new ImmutablePen((IImmutableBrush)BadB, 2);
    static readonly Typeface Face = new(FontFamily.Default);

    public void Clear() { _pts.Clear(); Marks.Clear(); InvalidateVisual(); }
    public void Add(float v) { _pts.Add((Now, v)); Trim(); InvalidateVisual(); }
    public void Mark(string label) { Marks.Add((Now, label)); InvalidateVisual(); }
    // Готовий ряд (стеження приладу: точка на 0,5 с) — замінює все.
    public void SetSeries(IReadOnlyList<float> vals, double stepSec)
    {
        _pts.Clear();
        double t = Now - (vals.Count - 1) * stepSec;
        for (int i = 0; i < vals.Count; i++) _pts.Add((t + i * stepSec, vals[i]));
        InvalidateVisual();
    }
    void Trim() { double lim = Now - WindowSec; int k = 0; while (k < _pts.Count && _pts[k].t < lim) k++; if (k > 0) _pts.RemoveRange(0, k); Marks.RemoveAll(m => m.t < lim); }

    int Q(float v) => float.IsNaN(Good) ? 0 : HigherIsBetter ? (v >= Good ? 0 : v >= Fair ? 1 : 2) : (v <= Good ? 0 : v <= Fair ? 1 : 2);
    IBrush ColorOf(float v) => Q(v) switch { 0 => GoodB, 1 => FairB, _ => BadB };
    IPen PenOf(float v) => Q(v) switch { 0 => GoodL, 1 => FairL, _ => BadL };

    static FormattedText T(string s, double size, IBrush b) => new(s, CultureInfo.CurrentCulture, FlowDirection.LeftToRight, Face, size, b);

    public override void Render(DrawingContext ctx)
    {
        var r = new Rect(Bounds.Size);
        ctx.FillRectangle(Bg, r);
        double left = 44, right = r.Width - 8, top = 8, bottom = r.Height - 20;
        if (right - left < 40 || bottom - top < 30) return;
        float lo = Min, hi = Max;
        if (AutoRange && _pts.Count > 0)
        {
            lo = float.MaxValue; hi = float.MinValue;
            foreach (var p in _pts) if (!float.IsNaN(p.v)) { lo = MathF.Min(lo, p.v); hi = MathF.Max(hi, p.v); }
            if (lo > hi) { lo = Min; hi = Max; }
            if (hi - lo < 20) { float m = (hi + lo) / 2; lo = m - 10; hi = m + 10; }
            lo -= 3; hi += 3;
        }
        double Y(float v) => bottom - (Math.Clamp(v, lo, hi) - lo) / (hi - lo) * (bottom - top);
        double now = Now, X0 = now - WindowSec;
        double X(double t) => left + (t - X0) / WindowSec * (right - left);
        if (!float.IsNaN(Good) && !AutoRange) // зони якості
        {
            if (HigherIsBetter)
            {
                ctx.FillRectangle(GoodZone, new Rect(left, Y(hi), right - left, Math.Max(0, Y(Good) - Y(hi))));
                ctx.FillRectangle(FairZone, new Rect(left, Y(Good), right - left, Math.Max(0, Y(Fair) - Y(Good))));
            }
        }
        float step = (hi - lo) > 60 ? 10 : 5;
        for (float v = MathF.Ceiling(lo / step) * step; v <= hi; v += step)
        {
            double y = Y(v);
            ctx.DrawLine(GridPen, new Point(left, y), new Point(right, y));
            ctx.DrawText(T(v.ToString("0", CultureInfo.InvariantCulture), 11, Axis), new Point(4, y - 7));
        }
        if (!float.IsNaN(Good))
        {
            ctx.DrawLine(GoodPen, new Point(left, Y(Good)), new Point(right, Y(Good)));
            ctx.DrawLine(FairPen, new Point(left, Y(Fair)), new Point(right, Y(Fair)));
        }
        for (int s = 0; s <= (int)WindowSec; s += WindowSec > 90 ? 30 : 10)
        {
            double x = X(now - s);
            ctx.DrawText(T(s == 0 ? "зараз" : $"−{s} с", 10, Axis), new Point(x - (s == 0 ? 28 : 14), bottom + 4));
        }
        foreach (var m in Marks)
        {
            double x = X(m.t);
            ctx.DrawLine(MarkPen, new Point(x, top), new Point(x, bottom));
            var lt = T(m.label, 11, MarkB);
            ctx.DrawText(lt, new Point(x + 3 + lt.Width > right ? x - 3 - lt.Width : x + 3, top)); // біля правого краю — ліворуч від риски
        }
        Point? prev = null;
        foreach (var p in _pts)
        {
            if (float.IsNaN(p.v)) { prev = null; continue; }
            var pt = new Point(X(p.t), Y(p.v));
            if (prev is { } a) ctx.DrawLine(PenOf(p.v), a, pt);
            else ctx.DrawEllipse(ColorOf(p.v), null, pt, 2, 2);
            prev = pt;
        }
    }
}

// Смуга −95…−35 дБм (або інша шкала): зараз — заповнення кольором якості, біла риска — найкраще.
public sealed class LevelBar : Control
{
    public float Min = -95, Max = -35, Good = -67, Fair = -78;
    float _v = float.NaN, _best = float.NaN;
    public bool HigherIsBetter = true;
    public void Set(float v, float best) { _v = v; _best = best; InvalidateVisual(); }
    static readonly IBrush Bg = new ImmutableSolidColorBrush(Color.FromRgb(20, 26, 42)), Edge = new ImmutableSolidColorBrush(Color.FromRgb(70, 80, 100)),
        G = new ImmutableSolidColorBrush(Color.FromRgb(40, 200, 100)), Y = new ImmutableSolidColorBrush(Color.FromRgb(240, 200, 0)),
        R = new ImmutableSolidColorBrush(Color.FromRgb(240, 60, 40)), W = Brushes.White;
    public override void Render(DrawingContext ctx)
    {
        var r = new Rect(Bounds.Size);
        ctx.FillRectangle(Bg, r);
        ctx.DrawRectangle(null, new Pen(Edge, 1), r.Deflate(0.5));
        double X(float v) => (Math.Clamp(v, Min, Max) - Min) / (Max - Min) * r.Width;
        if (!float.IsNaN(_v))
        {
            // зафарбовано відрізками: червоний / жовтий / зелений, як смуга на приладі
            double x1 = X(_v), xf = X(Fair), xg = X(Good);
            ctx.FillRectangle(R, new Rect(1, 1, Math.Max(0, Math.Min(x1, xf) - 1), r.Height - 2));
            if (x1 > xf) ctx.FillRectangle(Y, new Rect(xf, 1, Math.Min(x1, xg) - xf, r.Height - 2));
            if (x1 > xg) ctx.FillRectangle(G, new Rect(xg, 1, x1 - xg, r.Height - 2));
        }
        if (!float.IsNaN(_best)) { double xb = X(_best); ctx.FillRectangle(W, new Rect(xb - 1, 0, 2, r.Height)); }
    }
}
