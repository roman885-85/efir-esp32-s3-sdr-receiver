// «Перешкоди»: що ще працює в смузі Wi-Fi 2,4 ГГц, крім мереж, — той самий класифікатор, що на приладі (interf.c), але на
// потоці спектра пульта. Біни зводимо до 0,3125 МГц (як на приладі: 4 біни пульта по 78 кГц), тож пороги в бінах ті самі:
//   ≤3 біни (≤1 МГц), >70 % часу → постійний вузький передавач (відеосендер / телеметрія / тон);
//   ≤9 бінів (≤3 МГц), ≤70 %     → короткі передачі (Bluetooth, пульти) — лише лічильник «місць»;
//   ≤9 бінів, >70 %               → вузький сигнал;
//   ≤36 бінів (≤12 МГц), >60 %    → аналогове відео або глушилка; інакше — короткі передачі;
//   ≤84 біни (≤28 МГц)            → сусідня мережа Wi-Fi, а якщо >80 % часу — цифрове відео (дрон) або дуже завантажений Wi-Fi;
//   ≤135 бінів (≤45 МГц)          → широка мережа Wi-Fi (40 МГц) або шум; ширше й >50 % — широкий шум (мікрохвильова піч?).
// «Активне N % часу» — частка кадрів, де бін на 8 дБ вище шуму кадру (рахує потік SPEC, кадр ≈ 0,2 мс ефіру), ковзне
// середнє ~2,5 с; шум — 10-й перцентиль середнього; «сила» — пік над шумом. Звіт — раз на 2 с, рядки за частотою.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;
using Avalonia.Media.Immutable;

namespace Efir;

public enum InterfKind { Carrier, Narrow, Video, Bursts, Wifi20, Wifi40, Fpv, Wide }

public sealed record InterfSource(double Lo, double Hi, double Duty, double Above, InterfKind Kind)
{
    public double Centre => (Lo + Hi) / 2;
    public double Width => Hi - Lo;
    public bool WifiLike => Kind is InterfKind.Wifi20 or InterfKind.Wifi40 or InterfKind.Fpv;
    public bool Constant => Kind is InterfKind.Carrier or InterfKind.Video or InterfKind.Wide or InterfKind.Fpv;

    public string Name => Kind switch
    {
        InterfKind.Carrier => "Постійний вузький передавач",
        InterfKind.Narrow => "Вузький сигнал",
        InterfKind.Video => "Аналогове відео або глушилка",
        InterfKind.Bursts => "Короткі передачі",
        InterfKind.Wifi20 => "Сусідня мережа Wi-Fi",
        InterfKind.Wifi40 => "Широка мережа Wi-Fi або шум",
        InterfKind.Fpv => "Цифрове відео (дрон?) або Wi-Fi",
        _ => "Широкий шум (мікрохвильовка?)",
    };
    public string What => Kind switch
    {
        InterfKind.Carrier => "Вузький сигнал, увімкнений майже весь час: відеопередавач, телеметрія, генератор чи несправний прилад. Заважає постійно — шукайте й вимикайте або переводьте мережу подалі.",
        InterfKind.Narrow => "Вузький сигнал (до 3 МГц) значну частину часу: пульт, датчик, бездротова клавіатура чи миша з постійним обміном.",
        InterfKind.Video => "Сигнал шириною кілька мегагерц майже весь час: аналогова відеокамера/відеоняня, відеопередавач або глушилка. Заважає постійно.",
        InterfKind.Bursts => "Короткі нерегулярні пачки: Bluetooth, бездротові навушники, пульти, датчики. Зазвичай заважають мало.",
        InterfKind.Wifi20 => "Мережа Wi-Fi шириною 20 МГц (роутер, точка доступу, телефон у режимі точки доступу). Звичайний сусід — оберіть для своєї мережі інший із каналів 1, 6, 11.",
        InterfKind.Wifi40 => "Мережа Wi-Fi шириною 40 МГц (займає майже половину смуги) або широкий шум. Якщо це ваш роутер — у людному місці краще 20 МГц.",
        InterfKind.Fpv => "Широкий сигнал, увімкнений майже весь час: цифрове відео (дрон, камера) або дуже завантажена мережа Wi-Fi (наприклад, хтось дивиться відео).",
        _ => "Шум ширший за 45 МГц значну частину часу: працює мікрохвильова піч, несправний прилад або потужна завада. Перевірте, чи зникає, коли піч вимкнено.",
    };

    // Канали Wi-Fi, яких торкається джерело (як wt_channels на приладі): Wi-Fi-подібне — один канал за центром.
    public string Channels
    {
        get
        {
            if (WifiLike) { int c = Math.Clamp((int)Math.Round((Centre - 2407) / 5), 1, 13); return $"канал {c}"; }
            double need = Math.Max(0.1, Math.Min(Width / 2, 10));
            int c0 = 0, c1 = 0;
            for (int c = 1; c <= 13; c++)
            {
                double fc = 2407 + 5 * c, a = Math.Max(Lo, fc - 10), b = Math.Min(Hi, fc + 10);
                if (b - a >= need) { if (c0 == 0) c0 = c; c1 = c; }
            }
            if (c0 == 0) return Centre < 2412 ? "нижче каналу 1" : "вище каналу 13";
            return c0 == c1 ? $"канал {c0}" : $"канали {c0}–{c1}";
        }
    }
    public string Strength => Above < 12 ? "слабка" : Above < 25 ? "помірна" : "сильна";
    public string Row2 => $"{Channels} · активне {Duty * 100:0}% часу · сила: {Strength}";
    // Чи зачіпає «мою мережу» (20 МГц навколо її каналу): 0 — ні, 1 — заважає, 2 — Wi-Fi саме на її каналі (найімовірніше, вона сама).
    public int MyHit(int myChan)
    {
        if (myChan < 1 || myChan > 13) return 0;
        double fc = 2407 + 5 * myChan, a = Math.Max(Lo, fc - 10), b = Math.Min(Hi, fc + 10);
        if (b - a < 2) return 0;
        if (WifiLike && Math.Abs(Centre - fc) <= 3) return 2;
        return 1;
    }
}

public sealed class InterfClassifier
{
    public const double BandMhz = 2442, BinMhz = 0.3125;
    const int Group = 4;                 // біни пульта (80 МГц / 1024 = 78 кГц) → біни приладу 0,3125 МГц
    int _n;                              // бінів 0,3125 МГц
    double[] _mean = Array.Empty<double>(), _mx = Array.Empty<double>(), _duty = Array.Empty<double>();
    double _lo;
    public long Frames;                  // кадрів екрана (по ~20 мс)
    public double FloorDb = double.NaN;
    public List<InterfSource> Sources { get; private set; } = new();
    public int BtSpots { get; private set; }
    public DateTime? ReportAt { get; private set; }
    public const int FramesPerReport = 100;  // ~2 с
    public float[] MeanDb = Array.Empty<float>(); // для малювання: середній спектр по бінах 0,3125 МГц
    public double ViewLo => _lo;
    public int Bins => _n;

    public void Reset() { _n = 0; Frames = 0; Sources = new(); BtSpots = 0; ReportAt = null; FloorDb = double.NaN; }

    public bool Feed(SpecFrame f)
    {
        if (f.Msps != 80 || Math.Abs(f.Lo - BandMhz) > 0.01 || f.Occ == null || f.MaxDb == null) return false;
        int from = (int)(f.Nfft * (1 - Dsp.Usable) / 2), to = f.Nfft - from, n = (to - from) / Group;
        if (n != _n) { _n = n; _mean = new double[n]; _mx = new double[n]; _duty = new double[n]; Array.Fill(_mx, -200); Frames = 0; MeanDb = new float[n]; }
        _lo = Dsp.BinMhz(f.Lo, f.Msps, f.Nfft, from) - f.Msps / f.Nfft / 2;
        double w = 1.0 / Math.Min(Frames + 1, 128);      // ковзне середнє ~2,5 с (50 кадрів екрана/с)
        for (int b = 0; b < n; b++)
        {
            double p = 0, mx = -200, occ = 0;
            for (int k = 0; k < Group; k++)
            {
                int j = from + b * Group + k;
                p += Math.Pow(10, f.Db[j] / 10);
                if (f.MaxDb[j] > mx) mx = f.MaxDb[j];
                double o = f.Frames > 0 ? (double)f.Occ[j] / f.Frames : 0;
                if (o > occ) occ = o;               // вузька несуча може займати один бін пульта
            }
            double db = 10 * Math.Log10(p / Group + 1e-15);
            _mean[b] += (db - _mean[b]) * w;
            if (mx > _mx[b]) _mx[b] = mx;
            _duty[b] += (occ - _duty[b]) * w;
            MeanDb[b] = (float)_mean[b];
        }
        Frames++;
        if (Frames % FramesPerReport == 0) { Classify(); return true; }
        return false;
    }

    void Classify()
    {
        var sorted = (double[])_mean.Clone();
        Array.Sort(sorted);
        double floor = sorted[_n / 10];
        FloorDb = floor;
        var rows = new List<InterfSource>();
        int bt = 0, i = 0;
        while (i < _n)
        {
            if (!(_duty[i] > 0.05 && _mx[i] > floor + 8)) { i++; continue; }
            int a = i; double dsum = 0, pk = -200;
            while (i < _n && _duty[i] > 0.05 && _mx[i] > floor + 8) { dsum += _duty[i]; if (_mx[i] > pk) pk = _mx[i]; i++; }
            int n = i - a; double d = dsum / n;
            double lo = _lo + a * BinMhz, hi = _lo + i * BinMhz;
            if (Dsp.OwnSpur((lo + hi) / 2, 0.4) && n <= 3) continue; // власна завада плати (кратні 40 / 48 МГц) — не джерело
            InterfKind k;
            if (n <= 3 && d > 0.7) k = InterfKind.Carrier;
            else if (n <= 9 && d <= 0.7) { bt++; continue; }
            else if (n <= 9) k = InterfKind.Narrow;
            else if (n <= 36 && d > 0.6) k = InterfKind.Video;
            else if (n <= 36) k = InterfKind.Bursts;
            else if (n <= 84) k = d > 0.8 ? InterfKind.Fpv : InterfKind.Wifi20;
            else if (n <= 135) k = InterfKind.Wifi40;
            else if (d > 0.5) k = InterfKind.Wide;
            else k = InterfKind.Bursts;
            rows.Add(new InterfSource(lo, hi, d, pk - floor, k));
        }
        Sources = rows.OrderBy(r => r.Lo).ToList();
        BtSpots = bt;
        ReportAt = DateTime.Now;
    }
}

// Смуга 2,4 ГГц: середній спектр і джерела — кольорові рамки з номерами (номер = рядок переліку); клацання — вибір.
public sealed class InterfView : Control
{
    public InterfClassifier? Model;
    public int Selected = -1, MyChannel;
    public event Action<int>? Picked;
    static readonly IBrush Bg = new ImmutableSolidColorBrush(Color.FromRgb(7, 10, 20)), Axis = new ImmutableSolidColorBrush(Color.FromRgb(142, 154, 184)),
        Fill = new ImmutableSolidColorBrush(Color.FromArgb(70, 34, 200, 232)), Mine = new ImmutableSolidColorBrush(Color.FromArgb(40, 80, 210, 235));
    static readonly IPen Line = new ImmutablePen(new ImmutableSolidColorBrush(Color.FromRgb(55, 225, 255)), 1.2), Grid = new ImmutablePen(new ImmutableSolidColorBrush(Color.FromRgb(28, 36, 56)), 1);
    static readonly Typeface Face = new(FontFamily.Default);
    public static IBrush KindBrush(InterfSource s) => new ImmutableSolidColorBrush(s.Constant ? Color.FromRgb(255, 140, 40) : s.WifiLike ? Color.FromRgb(80, 210, 235) : Color.FromRgb(200, 200, 120));
    static FormattedText T(string s, double size, IBrush b) => new(s, CultureInfo.CurrentCulture, FlowDirection.LeftToRight, Face, size, b);

    double X(double mhz) { var m = Model!; double lo = m.ViewLo, hi = lo + m.Bins * InterfClassifier.BinMhz; return (mhz - lo) / (hi - lo) * Bounds.Width; }

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);
        if (Model == null || Model.Bins == 0) return;
        double x = e.GetPosition(this).X;
        var src = Model.Sources;
        for (int i = 0; i < src.Count; i++) if (x >= X(src[i].Lo) - 3 && x <= X(src[i].Hi) + 3) { Picked?.Invoke(i); return; }
    }

    public override void Render(DrawingContext ctx)
    {
        var r = new Rect(Bounds.Size);
        ctx.FillRectangle(Bg, r);
        var m = Model;
        if (m == null || m.Bins == 0) { ctx.DrawText(T("Збираю статистику ефіру…", 13, Axis), new Point(10, 10)); return; }
        double top = 18, bottom = r.Height - 18, h = bottom - top;
        float lo = float.MaxValue, hi = float.MinValue;
        foreach (var v in m.MeanDb) { lo = MathF.Min(lo, v); hi = MathF.Max(hi, v); }
        lo -= 3; hi = MathF.Max(hi + 3, lo + 30);
        double Y(float v) => bottom - (v - lo) / (hi - lo) * h;
        if (MyChannel >= 1 && MyChannel <= 13) ctx.FillRectangle(Mine, new Rect(X(2407 + 5 * MyChannel - 10), top, X(2407 + 5 * MyChannel + 10) - X(2407 + 5 * MyChannel - 10), h));
        for (int c = 1; c <= 13; c++) // підписи каналів Wi-Fi
        {
            double x = X(2407 + 5 * c);
            ctx.DrawLine(Grid, new Point(x, top), new Point(x, bottom));
            var t = T(c.ToString(CultureInfo.InvariantCulture), 11, c is 1 or 6 or 11 ? Brushes.White : Axis);
            ctx.DrawText(t, new Point(x - t.Width / 2, bottom + 2));
        }
        ctx.DrawText(T("канали Wi-Fi", 11, Axis), new Point(4, bottom + 2));
        var g = new StreamGeometry();
        using (var gc = g.Open())
        {
            gc.BeginFigure(new Point(X(m.ViewLo), bottom), true);
            for (int b = 0; b < m.Bins; b++) gc.LineTo(new Point(X(m.ViewLo + (b + 0.5) * InterfClassifier.BinMhz), Y(m.MeanDb[b])));
            gc.LineTo(new Point(X(m.ViewLo + m.Bins * InterfClassifier.BinMhz), bottom));
            gc.EndFigure(true);
        }
        ctx.DrawGeometry(Fill, Line, g);
        var src = m.Sources;
        for (int i = 0; i < src.Count; i++)
        {
            var s = src[i];
            var br = KindBrush(s);
            double x0 = X(s.Lo), x1 = Math.Max(x0 + 3, X(s.Hi));
            ctx.DrawRectangle(null, new Pen(br, i == Selected ? 3 : 1.5), new Rect(x0, top, x1 - x0, h));
            var t = T((i + 1).ToString(CultureInfo.InvariantCulture), 12, br);
            ctx.DrawText(t, new Point((x0 + x1) / 2 - t.Width / 2, 2));
        }
    }
}
