// Вкладка «Мережі Wi-Fi»: карта каналів (кожна мережа — «шапка» над своїми каналами, висота — сила сигналу, як у
// аналізаторах Wi-Fi) і тексти: якість сигналу, захист, стандарт, поради — ті самі, що на приладі (wifi_text.c).
// Порада щодо каналу роутера — з мереж поруч (сильні важать більше) і, якщо є, із завантаженості ефіру зі «Спектра».
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Text;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;
using Avalonia.Media.Immutable;

namespace Efir;

public static class WifiText
{
    public static int Bars(int rssi) => rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -78 ? 2 : rssi >= -88 ? 1 : 0;
    public static string Quality(int rssi) => rssi >= -55 ? "відмінний" : rssi >= -67 ? "добрий" : rssi >= -78 ? "слабкий" : "дуже слабкий";
    // authmode ESP-IDF: 0 відкрита, 1 WEP, 2 WPA, 3 WPA2, 4 WPA/WPA2, 5 WPA2 корп., 6 WPA3, 7 WPA2/WPA3, 8 WAPI, 9 OWE …
    public static string Sec(int a) => a switch
    {
        0 => "відкрита", 1 => "WEP", 2 => "WPA", 3 or 4 => "WPA2", 6 or 7 => "WPA3", 5 => "корпоративна", 9 => "OWE (без пароля, шифрована)", _ => "інша",
    };
    public static bool SecBad(int a) => a <= 2;
    public static string Std(int phy) => (phy & 16) != 0 ? "Wi-Fi 6" : (phy & 4) != 0 ? "Wi-Fi 4+" : "старий b/g";
    public static string StdLong(int phy) => (phy & 16) != 0 ? "Wi-Fi 6 (802.11ax)" : (phy & 4) != 0 ? "Wi-Fi 4 (802.11n) або новіший" : "старий: 802.11b/g";

    public static string Card(EfirPort.WifiNet a, int crowded)
    {
        var sb = new StringBuilder();
        sb.AppendLine(a.Hidden ? "<прихована мережа>" : a.Ssid).AppendLine();
        sb.AppendLine($"Канал: {a.Channel} ({Dsp.WifiMhz(a.Channel):0} МГц)" + (a.Second != 0 ? $", ширина 40 МГц ({(a.Second == 1 ? "друга половина вище" : "друга половина нижче")})" : ", ширина 20 МГц"));
        sb.AppendLine($"Сигнал: {Quality(a.Rssi)}, {a.Rssi} дБм");
        sb.AppendLine($"Захист: {Sec(a.Auth)}");
        sb.AppendLine($"Стандарт: {StdLong(a.Phy)}");
        sb.AppendLine($"Адреса точки доступу: {a.Bssid}");
        if (a.Wps) sb.AppendLine("WPS: увімкнено");
        sb.AppendLine().AppendLine("Поради:");
        int adv = 0;
        if (a.Auth == 0) { sb.AppendLine("• Мережа відкрита: будь-хто може під'єднатися. Увімкніть у роутері захист WPA2 або WPA3."); adv++; }
        else if (a.Auth == 1 || a.Auth == 2) { sb.AppendLine($"• Захист {Sec(a.Auth)} застарів і зламується за хвилини. Увімкніть WPA2 або WPA3."); adv++; }
        if (a.Wps) { sb.AppendLine("• Увімкнено WPS — через нього підбирають пароль. Вимкніть WPS у роутері."); adv++; }
        if (a.Hidden) { sb.AppendLine("• Назву приховано, але це не захищає мережу: її легко дізнатися. Захищає лише пароль WPA2/WPA3."); adv++; }
        if (a.Channel >= 1 && a.Channel <= 13 && a.Channel != 1 && a.Channel != 6 && a.Channel != 11) { sb.AppendLine($"• Канал {a.Channel} перекривається з сусідніми. Краще 1, 6 або 11 (див. пораду вгорі)."); adv++; }
        if (a.Second != 0 && crowded >= 4) { sb.AppendLine("• Ширина 40 МГц у людному місці заважає сусідам і сама страждає від перешкод. Краще 20 МГц."); adv++; }
        if (a.Rssi < -78) { sb.AppendLine("• Сигнал тут слабкий — мережа працюватиме повільно. Перенесіть роутер ближче чи вище."); adv++; }
        if (adv == 0) sb.AppendLine("Зауважень немає — мережа налаштована добре.");
        return sb.ToString().TrimEnd();
    }

    // Порада щодо каналу: для 1, 6, 11 — «навантаження» від мереж, що перекривають канал (сильна мережа ≈ 1, ледь чутна ≈ 0,1)
    // плюс завантаженість ефіру з «Спектра» (якщо є; 20 % ≈ одна сильна мережа). Найменше — радимо.
    public static (int best, string text) Advice(IReadOnlyList<EfirPort.WifiNet> nets, Func<int, double>? util)
    {
        var parts = new List<string>();
        int best = -1; double bestScore = double.MaxValue;
        foreach (var ch in new[] { 1, 6, 11 })
        {
            double c = Dsp.WifiMhz(ch), score = 0; int n = 0, strong = 0;
            foreach (var a in nets)
            {
                double lo = a.CenterMhz - a.WidthMhz / 2.0, hi = a.CenterMhz + a.WidthMhz / 2.0;
                if (hi <= c - 10 || lo >= c + 10) continue;
                n++; if (a.Rssi >= -70) strong++;
                score += Math.Clamp((a.Rssi + 95) / 35.0, 0.1, 1.0);
            }
            double u = util?.Invoke(ch) ?? double.NaN;
            if (!double.IsNaN(u)) score += u / 20.0;
            parts.Add($"{ch}: мереж {n}" + (strong > 0 ? $" (сильних {strong})" : "") + (!double.IsNaN(u) ? $", ефір {u:0} %" : ""));
            if (score < bestScore) { bestScore = score; best = ch; }
        }
        return (best, $"Порада: канал {best} для роутера (міняють у його налаштуваннях). " + string.Join(" · ", parts));
    }
}

public sealed class ChannelMapView : Control
{
    IReadOnlyList<EfirPort.WifiNet> _nets = Array.Empty<EfirPort.WifiNet>();
    public IReadOnlyList<EfirPort.WifiNet> Nets { get => _nets; set { _nets = value; InvalidateVisual(); } }
    string? _sel;
    public string? Selected { get => _sel; set { _sel = value; InvalidateVisual(); } }
    public int Recommended { get; set; } = -1;
    public Func<int, double>? Util; // завантаженість каналу зі «Спектра», % (або NaN)
    public event Action<string>? Picked;

    static readonly Typeface Face = new(FontFamily.Default);
    static ImmutableSolidColorBrush B(uint rgb, byte a = 255) => new(Color.FromArgb(a, (byte)(rgb >> 16), (byte)(rgb >> 8), (byte)rgb));
    static readonly IBrush Bg = B(0x070A14), AxisB = B(0x8E9AB8), Good = B(0x3CC364, 40);
    static readonly IPen GridPen = new ImmutablePen(B(0x1C2438), 1), RecPen = new ImmutablePen(B(0x3CC364), 2, new ImmutableDashStyle(new double[] { 4, 3 }, 0));
    const double Lo = 2400, Hi = 2486, DbTop = -25, DbBottom = -100;

    public ChannelMapView()
    {
        PointerPressed += (_, e) =>
        {
            var p = e.GetPosition(this);
            EfirPort.WifiNet? hit = null; double best = double.MaxValue;
            foreach (var a in _nets) // найближча «шапка» під курсором
            {
                double x = X(a.CenterMhz), y = Y(a.Rssi), d = Math.Abs(p.Y - y) + Math.Abs(p.X - x) * 0.3;
                if (p.X >= X(a.CenterMhz - a.WidthMhz / 2.0) && p.X <= X(a.CenterMhz + a.WidthMhz / 2.0) && d < best) { best = d; hit = a; }
            }
            if (hit != null) Picked?.Invoke(hit.Bssid);
        };
    }

    double X(double mhz) => (mhz - Lo) / (Hi - Lo) * Bounds.Width;
    double Y(double dbm) => 18 + (DbTop - dbm) / (DbTop - DbBottom) * (Bounds.Height - 40);

    static uint ColorOf(string bssid)
    {
        int h = 0; foreach (var c in bssid) h = h * 31 + c;
        double hue = (h & 0xFFFF) / 65536.0 * 360;
        var c2 = HsvToRgb(hue, 0.65, 1.0);
        return c2;
    }
    static uint HsvToRgb(double h, double s, double v)
    {
        double c = v * s, x = c * (1 - Math.Abs(h / 60 % 2 - 1)), m = v - c;
        (double r, double g, double b) = h < 60 ? (c, x, 0.0) : h < 120 ? (x, c, 0.0) : h < 180 ? (0.0, c, x) : h < 240 ? (0.0, x, c) : h < 300 ? (x, 0.0, c) : (c, 0.0, x);
        return ((uint)((r + m) * 255) << 16) | ((uint)((g + m) * 255) << 8) | (uint)((b + m) * 255);
    }

    public override void Render(DrawingContext ctx)
    {
        long t0 = System.Diagnostics.Stopwatch.GetTimestamp();
        double W = Bounds.Width, H = Bounds.Height;
        ctx.FillRectangle(Bg, new Rect(0, 0, W, H));
        if (W < 100 || H < 80) return;
        double bottom = H - 22;
        // рекомендований канал — зелена смуга
        if (Recommended > 0)
        {
            double c = Dsp.WifiMhz(Recommended);
            ctx.FillRectangle(Good, new Rect(X(c - 10), 18, X(c + 10) - X(c - 10), bottom - 18));
            ctx.DrawRectangle(null, RecPen, new Rect(X(c - 10), 18, X(c + 10) - X(c - 10), bottom - 18));
        }
        for (int d = -30; d >= -90; d -= 10)
        {
            double y = Y(d);
            ctx.DrawLine(GridPen, new Point(0, y), new Point(W, y));
            var t = new FormattedText($"{d} дБм", CultureInfo.CurrentCulture, FlowDirection.LeftToRight, Face, 10, AxisB);
            ctx.DrawText(t, new Point(2, y - t.Height));
        }
        for (int ch = 1; ch <= 13; ch++)
        {
            double x = X(Dsp.WifiMhz(ch));
            ctx.DrawLine(GridPen, new Point(x, 18), new Point(x, bottom));
            string lab = ch.ToString(CultureInfo.InvariantCulture);
            double u = Util?.Invoke(ch) ?? double.NaN;
            var t = new FormattedText(lab, CultureInfo.CurrentCulture, FlowDirection.LeftToRight, Face, ch is 1 or 6 or 11 ? 13 : 11,
                                      double.IsNaN(u) ? AxisB : UtilView.ColorFor(u));
            ctx.DrawText(t, new Point(x - t.Width / 2, bottom + 3));
        }
        var title = new FormattedText("канали 2,4 ГГц: «шапка» — мережа (ширина — 20 чи 40 МГц, висота — сила сигналу); номери каналів кольором — завантаженість ефіру зі «Спектра»",
                                      CultureInfo.CurrentCulture, FlowDirection.LeftToRight, Face, 11, AxisB);
        ctx.DrawText(title, new Point(4, 1));
        // слабкі — спершу, щоб сильні й вибрана були зверху; підписи не накладаються (зсуваємо вгору)
        var used = new List<Rect>();
        foreach (var a in _nets.OrderBy(n => n.Bssid == _sel ? 1 : 0).ThenBy(n => n.Rssi))
        {
            double lo = a.CenterMhz - a.WidthMhz / 2.0, hi = a.CenterMhz + a.WidthMhz / 2.0;
            double xa = X(lo), xb = X(hi), xr = X(lo + 2), xs = X(hi - 2), y = Y(Math.Max(a.Rssi, DbBottom + 2));
            uint col = ColorOf(a.Bssid);
            bool sel = a.Bssid == _sel;
            var g = new StreamGeometry();
            using (var gc = g.Open())
            {
                gc.BeginFigure(new Point(xa, bottom), true);
                gc.CubicBezierTo(new Point(xa + (xr - xa) * 0.5, bottom), new Point(xr - (xr - xa) * 0.3, y), new Point(xr, y));
                gc.LineTo(new Point(xs, y));
                gc.CubicBezierTo(new Point(xs + (xb - xs) * 0.3, y), new Point(xb - (xb - xs) * 0.5, bottom), new Point(xb, bottom));
                gc.EndFigure(true);
            }
            ctx.DrawGeometry(B(col, (byte)(sel ? 90 : 35)), new ImmutablePen(B(col, (byte)(sel ? 255 : 200)), sel ? 3 : 1.5), g);
            var t = new FormattedText(a.Hidden ? "<прихована>" : a.Ssid, CultureInfo.CurrentCulture, FlowDirection.LeftToRight, Face, sel ? 13 : 11, B(col));
            var r = new Rect(Math.Clamp((xa + xb - t.Width) / 2, 0, W - t.Width), y - t.Height - 1, t.Width, t.Height);
            for (int k = 0; k < 6 && used.Exists(u => u.Intersects(r)); k++) r = r.WithY(r.Y - t.Height);
            used.Add(r);
            ctx.DrawText(t, r.Position);
        }
        if (_nets.Count == 0)
        {
            var t = new FormattedText("Натисніть «Сканувати» — плата шукає мережі штатним приймачем Wi-Fi (~2 с)", CultureInfo.CurrentCulture, FlowDirection.LeftToRight, Face, 13, AxisB);
            ctx.DrawText(t, new Point((W - t.Width) / 2, (H - t.Height) / 2));
        }
        RenderStats.Add("ChannelMapView", System.Diagnostics.Stopwatch.GetElapsedTime(t0).TotalMilliseconds);
    }
}
