// Вкладки «Перешкоди» (класифікатор джерел у смузі Wi-Fi на потоці спектра, як interf.c на приладі) і «Шукач» (рівень
// сигналу в смузі: велике число «над шумом», графік, тренд «ближче/далі», тон — ходіть із приладом і шукайте джерело).
// Обидві беруть кадри зі звичайного потоку SPEC; «Перешкоди» тримають огляд 2442 МГц / 80 МГц (уся смуга Wi-Fi),
// при виході огляд «Спектра» повертається, яким був.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;

namespace Efir;

public partial class MainWindow
{
    readonly InterfClassifier _if = new();
    int _ifSel = -1;
    (int centre, int span)? _savedView;      // огляд «Спектра» до «Перешкод»/«Шукача»

    // ---- Шукач ----
    bool _huntBand;                           // false — найсильніший в огляді; true — смуга [_huntLo; _huntHi]
    double _huntLo, _huntHi;
    string _huntLabel = "";
    float _huntNow = float.NaN, _huntBest = float.NaN;
    readonly List<(DateTime t, float v)> _huntHist = new();
    float _winMax = float.MinValue, _winLevel = float.MinValue; double _winMhz; DateTime _winT = DateTime.Now; float _winFloor;
    static readonly (string name, double half)[] HuntWidths = { ("±0,5 МГц", 0.5), ("±1 МГц", 1), ("±2,5 МГц", 2.5), ("±5 МГц", 5), ("±10 МГц", 10) };

    void InitInterf()
    {
        IfView.Model = _if;
        IfView.Picked += i => SelectIf(i);
        IfResetBtn.Click += (_, _) => { _if.Reset(); _ifSel = -1; ShowIf(); };
        IfHuntBtn.Click += (_, _) =>
        {
            if (_ifSel < 0 || _ifSel >= _if.Sources.Count) return;
            var s = _if.Sources[_ifSel];
            HuntOnBand(s.Lo, s.Hi, s.Name);
        };
        foreach (var (name, _) in HuntWidths) HuntWidthBox.Items.Add(name);
        HuntWidthBox.SelectedIndex = 1;
        HuntGraph.WindowSec = 60; HuntGraph.AutoRange = false; HuntGraph.Min = 0; HuntGraph.Max = 50; HuntGraph.Good = 25; HuntGraph.Fair = 12; HuntGraph.Unit = "дБ";
        HuntBar.Min = 0; HuntBar.Max = 50; HuntBar.Good = 25; HuntBar.Fair = 12;
        HuntStrongestBtn.Click += (_, _) => { _huntBand = false; _huntLabel = ""; HuntResetBest(); ShowHuntTarget(); };
        HuntLockBtn.Click += (_, _) => HuntLock();
        HuntFreqBox.KeyDown += (_, e) => { if (e.Key == Key.Enter) HuntLock(); };
        HuntToneBox.IsCheckedChanged += (_, _) => UpdateTone();
        HuntResetBtn.Click += (_, _) => HuntResetBest();
        ShowHuntTarget();
    }

    // ---------- огляд для вкладки ----------
    void HoldView(int centre, int span)
    {
        _savedView ??= (_radio.CenterMhz, _radio.SpanIdx);
        _radio.CenterMhz = centre; Freq.Mhz = centre;
        SetSpan(span);
    }
    void RestoreView()
    {
        if (_savedView is not { } v) return;
        _savedView = null;
        _radio.CenterMhz = v.centre; Freq.Mhz = v.centre;
        SetSpan(v.span);
    }

    // ---------- Перешкоди ----------
    void EnterInterf()
    {
        HoldView((int)InterfClassifier.BandMhz, 0);
        IfView.MyChannel = _set.MyChannel > 0 && _set.MyBssid != null ? _set.MyChannel : 0;
        ShowIf();
    }

    void IfFeed(SpecFrame f)
    {
        bool report = _if.Feed(f);
        int pct = (int)Math.Min(100, _if.Frames * 100 / InterfClassifier.FramesPerReport);
        if (_if.ReportAt == null) { IfStatus.Text = $"Слухаю ефір… {pct}%"; IfProgress.Value = pct; IfProgress.IsVisible = true; }
        if (report) ShowIf();
        else if (_if.Frames % 10 == 0) IfView.InvalidateVisual();
    }

    void ShowIf()
    {
        var src = _if.Sources;
        int my = IfView.MyChannel;
        if (_if.ReportAt != null)
        {
            IfProgress.IsVisible = false;
            int hits = src.Count(s => s.MyHit(my) == 1);
            IfStatus.Text = src.Count == 0 && _if.BtSpots == 0 ? "Джерел не видно — ефір чистий"
                : my > 0 ? (hits > 0 ? $"Знайдено джерел: {src.Count} · заважають вашій мережі (канал {my}): {hits}" : $"Знайдено джерел: {src.Count} · вашу мережу (канал {my}) не зачіпають")
                : $"Знайдено джерел: {src.Count}";
            IfStatus.Foreground = hits > 0 ? new SolidColorBrush(Color.FromRgb(255, 110, 100)) : src.Count == 0 ? new SolidColorBrush(Color.FromRgb(60, 255, 120)) : new SolidColorBrush(Color.FromRgb(230, 240, 255));
            IfBt.Text = _if.BtSpots > 0 ? $"Bluetooth, миші, пульти — місць у смузі: {_if.BtSpots} (короткі пачки, зазвичай не заважають)" : "";
        }
        if (_ifSel >= src.Count) _ifSel = -1;
        IfView.Selected = _ifSel;
        IfView.InvalidateVisual();
        IfList.Children.Clear();
        for (int i = 0; i < src.Count; i++)
        {
            var s = src[i];
            int hit = s.MyHit(my);
            var dot = new Avalonia.Controls.Shapes.Ellipse { Width = 10, Height = 10, Margin = new Thickness(0, 4, 8, 0), VerticalAlignment = Avalonia.Layout.VerticalAlignment.Top,
                Fill = hit == 1 ? new SolidColorBrush(Color.FromRgb(255, 70, 60)) : s.Constant ? new SolidColorBrush(Color.FromRgb(255, 140, 40)) : Brushes.Transparent };
            ToolTip.SetTip(dot, hit == 1 ? "заважає вашій мережі" : s.Constant ? "заважає постійно" : null);
            var title = new TextBlock { Text = $"{i + 1}. " + (hit == 2 ? "Ваша мережа Wi-Fi?" : s.Name), FontSize = 14, FontWeight = FontWeight.SemiBold,
                Foreground = hit == 1 ? new SolidColorBrush(Color.FromRgb(255, 110, 100)) : hit == 2 ? new SolidColorBrush(Color.FromRgb(80, 210, 235)) : new SolidColorBrush(Color.FromRgb(230, 240, 255)) };
            var line2 = new TextBlock { Text = s.Row2 + $" · {s.Lo:0.0}–{s.Hi:0.0} МГц", FontSize = 12, Foreground = new SolidColorBrush(Color.FromRgb(150, 160, 190)) };
            var sp = new StackPanel { Orientation = Avalonia.Layout.Orientation.Horizontal };
            sp.Children.Add(dot);
            sp.Children.Add(new StackPanel { Children = { title, line2 } });
            int idx = i;
            var b = new Border { Child = sp, Padding = new Thickness(8, 5), CornerRadius = new CornerRadius(4), Cursor = new Cursor(StandardCursorType.Hand),
                                 Background = new SolidColorBrush(i == _ifSel ? Color.FromRgb(38, 60, 100) : Color.FromRgb(18, 24, 40)) };
            b.PointerPressed += (_, _) => SelectIf(idx);
            IfList.Children.Add(b);
        }
        if (_ifSel >= 0) ShowIfCard(src[_ifSel]);
    }

    void SelectIf(int i)
    {
        _ifSel = i;
        ShowIf();
    }

    void ShowIfCard(InterfSource s)
    {
        int my = IfView.MyChannel, hit = s.MyHit(my);
        IfCard.Text = $"{(hit == 2 ? "Ваша мережа Wi-Fi?" : s.Name)}\n\n{s.What}\n\n" +
                      $"Де: {s.Lo:0.0}–{s.Hi:0.0} МГц ({s.Channels}), ширина {s.Width:0.0} МГц\n" +
                      $"Активне: {s.Duty * 100:0}% часу" + (s.Constant ? " — заважає постійно" : "") + "\n" +
                      $"Сила: {s.Strength} ({s.Above:0} дБ над шумом)\n" +
                      (hit == 1 ? $"\nЗаважає вашій мережі на каналі {my}. Якщо це не ваше — переведіть роутер на інший із каналів 1, 6, 11 (вкладка «Мережі Wi-Fi» підкаже, який).\n" :
                       hit == 2 ? "\nНа каналі вашої мережі — найімовірніше, це вона сама.\n" : "") +
                      "\nКласифікація за шириною й часткою часу — підказка, не вирок: пересвідчіться «Шукачем».";
        IfHuntBtn.IsVisible = true;
    }

    // ---------- Шукач ----------
    void EnterHunt()
    {
        if (_huntBand)
        {
            double c = (_huntLo + _huntHi) / 2, half = Dsp.Spans[_radio.SpanIdx].msps * Dsp.Usable / 2;
            if (_huntLo < _radio.CenterMhz - half || _huntHi > _radio.CenterMhz + half)
                HoldView(Dsp.LoFor((int)Math.Round(c)), _huntHi - _huntLo > 14 ? 0 : _radio.SpanIdx);
        }
        ShowHuntTarget();
    }

    void HuntOnBand(double lo, double hi, string label)
    {
        _huntBand = true; _huntLo = lo; _huntHi = hi; _huntLabel = label;
        HuntResetBest();
        Tabs.SelectedIndex = TabHunt;
        ShowHuntTarget();
    }

    void HuntLock()
    {
        double f;
        if (double.TryParse((HuntFreqBox.Text ?? "").Replace(',', '.'), NumberStyles.Float, CultureInfo.InvariantCulture, out var v) && v >= Dsp.MinMhz && v <= Dsp.MaxMhz) f = v;
        else if (_model.Marker is { } mk) f = mk;
        else if (!_huntBand && _winMhz > 0) f = _winMhz;
        else { SetStatus("Шукач: введіть частоту (МГц) або поставте маркер на «Спектрі»"); return; }
        double half = HuntWidths[Math.Max(0, HuntWidthBox.SelectedIndex)].half;
        _huntBand = true; _huntLo = f - half; _huntHi = f + half; _huntLabel = $"{f.ToString("0.0##", CultureInfo.InvariantCulture)} МГц";
        HuntResetBest();
        EnterHunt();
    }

    void HuntResetBest() { _huntBest = float.NaN; _huntHist.Clear(); HuntGraph.Clear(); HuntBar.Set(_huntNow, float.NaN); }

    void ShowHuntTarget()
    {
        HuntTarget.Text = _huntBand
            ? (_huntLabel.Length > 0 && !_huntLabel.EndsWith("МГц") ? $"ПОШУК: {_huntLabel} · {_huntLo:0.0}–{_huntHi:0.0} МГц" : $"ЗАФІКСОВАНО: {_huntLo:0.0}–{_huntHi:0.0} МГц")
            : "НАЙСИЛЬНІШИЙ у видимому огляді";
    }

    // Кадр спектра → рівень у смузі (максимум за 0,1 с; власні завади плати оминаємо), «над шумом» — відносно 20-го
    // перцентиля кадру: так рівень не стрибає, коли АРП змінює підсилення.
    void HuntFeed(SpecFrame f)
    {
        var mx = f.MaxDb ?? f.Db;
        int from = (int)(f.Nfft * (1 - Dsp.Usable) / 2), to = f.Nfft - from;
        float floor = Dsp.Percentile(f.Db, from, to, 0.2);
        float level = float.MinValue; double at = 0;
        for (int i = from; i < to; i++)
        {
            double mhz = Dsp.BinMhz(f.Lo, f.Msps, f.Nfft, i);
            if (_huntBand && (mhz < _huntLo || mhz > _huntHi)) continue;
            if (Dsp.OwnSpur(mhz, 0.25) && (!_huntBand || _huntHi - _huntLo > 1.2)) continue;
            if (mx[i] > level) { level = mx[i]; at = mhz; }
        }
        if (level == float.MinValue) return; // смуга поза оглядом
        if (level > _winMax) { _winMax = level; _winMhz = at; _winLevel = level; }
        _winFloor = floor;
        var now = DateTime.Now;
        if ((now - _winT).TotalSeconds < 0.25) return; // точка графіка — пік за 0,25 с; велике число — пік за 1 с (пачки не мерехтять)
        _winT = now;
        float pt = MathF.Max(0, _winMax - _winFloor);
        _huntHist.Add((now, pt));
        _huntHist.RemoveAll(h => (now - h.t).TotalSeconds > 70);
        float above = _huntHist.Where(h => (now - h.t).TotalSeconds <= 1.0).Max(h => h.v);
        _huntNow = above;
        if (float.IsNaN(_huntBest) || above > _huntBest) _huntBest = above;
        HuntGraph.Add(pt);
        HuntBar.Set(above, _huntBest);
        HuntLevel.Text = $"+{above:0} дБ";
        HuntLevel.Foreground = new SolidColorBrush(above >= 25 ? Color.FromRgb(60, 255, 120) : above >= 12 ? Color.FromRgb(255, 210, 0) : Color.FromRgb(230, 240, 255));
        // тренд: останні 2 с проти 8–10 с тому
        var a = _huntHist.Where(h => (now - h.t).TotalSeconds <= 2).Select(h => h.v).ToList();
        var b = _huntHist.Where(h => (now - h.t).TotalSeconds is >= 8 and <= 10).Select(h => h.v).ToList();
        if (a.Count > 0 && b.Count > 0)
        {
            float d = a.Average() - b.Average();
            HuntTrend.Text = d > 2 ? $"▲ {d:+0}" : d < -2 ? $"▼ {d:0}" : "= 0";
            HuntTrend.Foreground = new SolidColorBrush(d > 2 ? Color.FromRgb(60, 255, 120) : d < -2 ? Color.FromRgb(255, 70, 60) : Color.FromRgb(154, 167, 192));
            HuntTrendText.Text = d > 2 ? "ближче (сильніше, ніж 10 с тому)" : d < -2 ? "далі (слабше, ніж 10 с тому)" : "так само";
        }
        else { HuntTrend.Text = ""; HuntTrendText.Text = "тренд — за 10 с руху"; }
        var ci = CultureInfo.InvariantCulture;
        HuntInfo.Text = $"частота сигналу {_winMhz.ToString("0.00", ci)} МГц\nрівень {_winLevel:0} дБFS · шум {_winFloor:0} дБFS\nнайкраще +{_huntBest:0} дБ над шумом";
        _winMax = float.MinValue;
        UpdateTone();
    }
}
