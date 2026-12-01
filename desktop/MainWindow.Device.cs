// Вкладки, де рахує сам прилад, а пульт показує своє: «Декодер» (Bluetooth, розумний дім Zigbee/Thread, LoRa, пульти —
// рушії декодерів працюють на платі; DECL?/DECD?/DEC), «Розумний дім» (пристрої Wi-Fi поруч і стеження за одним;
// DEVL?/DEVC), «Картка» (файли на картці пам'яті приладу; SD…), «Прилад» (налаштування приладу; CFG?/SET, стан).
// На «Декодері» й «Розумному домі» пульт не тримає сеанс приймача: перемикає сторінку приладу (SET page=) і раз на 0,7 с
// читає перелік; виходячи — повертає приладу сторінку, що була до підключення.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Threading;

namespace Efir;

public partial class MainWindow
{
    DispatcherTimer? _devTimer;
    bool _polling, _decSync, _devSync, _pSync;
    int _devPage = -1;                        // сторінка, яку пульт увімкнув на приладі (−1 — не чіпали)
    int _decMode = -1;
    int _decSel = -2;
    readonly List<string> _decRows = new();
    static readonly string[] DecModes = { "Bluetooth — економно (знімками)", "Bluetooth — швидко (безперервно)", "Розумний дім (Zigbee, Thread)", "LoRa 2,4 ГГц", "Пульти 2,4 ГГц (nRF24 та подібні)" };

    void InitDevice()
    {
        foreach (var m in DecModes) DecMode.Items.Add(m);
        DecMode.SelectionChanged += async (_, _) => { if (!_decSync && DecMode.SelectedIndex >= 0) await DecCmd($"mode={DecMode.SelectedIndex}"); };
        DecChan.SelectionChanged += async (_, _) =>
        {
            if (_decSync || DecChan.SelectedIndex < 0) return;
            int i = DecChan.SelectedIndex;
            await DecCmd(_decMode == 4 ? $"chan={(i == 0 ? -1 : 0)}" : $"chan={i - 1}");
        };
        DecPause.IsCheckedChanged += async (_, _) => { if (!_decSync) await DecCmd($"pause={(DecPause.IsChecked == true ? 1 : 0)}"); };
        DecAfc.IsCheckedChanged += async (_, _) => { if (!_decSync) await DecCmd($"afc={(DecAfc.IsChecked == true ? 1 : 0)}"); };
        DecClear.Click += async (_, _) => { await DecCmd("clear"); DecCard.Text = ""; };
        DecLo.KeyDown += async (_, e) => { if (e.Key == Key.Enter && int.TryParse(DecLo.Text, out var v)) await DecCmd($"lo={v}"); };
        DecHi.KeyDown += async (_, e) => { if (e.Key == Key.Enter && int.TryParse(DecHi.Text, out var v)) await DecCmd($"hi={v}"); };

        DevGraph.WindowSec = 60;
        DevClearBtn.Click += async (_, _) => await DevCmd("clear");
        DevSugBtn.Click += async (_, _) => await DevCmd("follow=-1");
        DevBackBtn.Click += async (_, _) => await DevCmd("unfollow");
        DevMarkBtn.Click += async (_, _) =>
        {
            var r = await DevCmd("mark");
            int tab = r.IndexOf('\t');
            if (tab >= 0) { var note = r[(tab + 1)..]; int pg = note.IndexOf(" page="); SetStatus("Позначка: " + (pg > 0 ? note[..pg] : note)); }
        };
        DevToneBtn.IsCheckedChanged += async (_, _) => { if (!_devSync) await DevCmd($"tone={(DevToneBtn.IsChecked == true ? 1 : 0)}"); };

        SdRefreshBtn.Click += async (_, _) => await RefreshSd();
        SdSaveBtn.Click += async (_, _) => await SaveSdFiles();
        SdOpenDirBtn.Click += (_, _) => OpenFolder(SdDir());
        SdDeleteBtn.Click += async (_, _) => await DeleteSdFiles();
        SdFiles.SelectionChanged += async (_, _) => await PreviewSd();
        SdShotBtn.Click += async (_, _) => await SdWrite("SDSHOT", "знімок екрана", 15);
        SdNetsBtn.Click += async (_, _) => await SdWrite("SDNETS", "мережі", 15);
        SdIntfBtn.Click += async (_, _) => await SdWrite("SDINTF", "перешкоди", 30);
        SdIqBtn.Click += async (_, _) => await SdWrite($"SDIQ {_radio.CenterMhz} 6", "знімок IQ", 20);
        SdPanoBtn.Click += async (_, _) => await SdWrite("SDPANO", "серія панорами", 90);

        PLang.Items.Add("Українська"); PLang.Items.Add("English");
        foreach (var s in new[] { "вимкнено", "через 10 с", "через 15 с", "через 30 с", "через 60 с" }) PBatSave.Items.Add(s);
        foreach (var s in new[] { "авто", "широка", "вузька (20 МГц)" }) PFilter.Items.Add(s);
        foreach (var s in new[] { "без", "легке", "середнє", "сильне" }) PAvg.Items.Add(s);
        foreach (var s in new[] { "1 МГц", "2 МГц", "5 МГц", "10 МГц", "20 МГц" }) PStep.Items.Add(s);
        PBright.PropertyChanged += (_, e) => { if (e.Property == Slider.ValueProperty) PBrightLabel.Text = $"Яскравість: {(int)PBright.Value}%"; };
        PVol.PropertyChanged += (_, e) => { if (e.Property == Slider.ValueProperty) PVolLabel.Text = $"Гучність: {(int)PVol.Value}%"; };
        PBright.PointerCaptureLost += async (_, _) => await PSet("bright", (int)PBright.Value, $"яскравість {(int)PBright.Value}%");
        PBright.KeyUp += async (_, _) => await PSet("bright", (int)PBright.Value, $"яскравість {(int)PBright.Value}%");
        PVol.PointerCaptureLost += async (_, _) => await PSet("vol", (int)PVol.Value, $"гучність {(int)PVol.Value}%");
        PVol.KeyUp += async (_, _) => await PSet("vol", (int)PVol.Value, $"гучність {(int)PVol.Value}%");
        PLang.SelectionChanged += async (_, _) => await PSet("lang", PLang.SelectedIndex, "мова: " + PLang.SelectedItem);
        PBatSave.SelectionChanged += async (_, _) => await PSet("batsave", PBatSave.SelectedIndex, "економія батареї: " + PBatSave.SelectedItem);
        PFilter.SelectionChanged += async (_, _) => await PSet("filter", PFilter.SelectedIndex, "ширина прийому: " + PFilter.SelectedItem);
        PAvg.SelectionChanged += async (_, _) => await PSet("avg", PAvg.SelectedIndex, "згладжування: " + PAvg.SelectedItem);
        PStep.SelectionChanged += async (_, _) => await PSet("step", PStep.SelectedIndex, "крок: " + PStep.SelectedItem);
        PFlip.IsCheckedChanged += async (_, _) => await PSet("flip", PFlip.IsChecked == true ? 1 : 0, PFlip.IsChecked == true ? "екран перевернуто" : "екран не перевернуто");
        PPeak.IsCheckedChanged += async (_, _) => await PSet("peak", PPeak.IsChecked == true ? 1 : 0, "пам'ять піків: " + (PPeak.IsChecked == true ? "так" : "ні"));
        PMarker.IsCheckedChanged += async (_, _) => await PSet("marker", PMarker.IsChecked == true ? 1 : 0, "позначка: " + (PMarker.IsChecked == true ? "так" : "ні"));
        PDc.IsCheckedChanged += async (_, _) => await PSet("dc", PDc.IsChecked == true ? 1 : 0, "стовпчик у центрі: " + (PDc.IsChecked == true ? "прибрано" : "показано"));
        PRefreshBtn.Click += async (_, _) => await RefreshDeviceTab();
    }

    // ---------- сторінка приладу й опитування ----------
    async Task EnterDevPage(int page)
    {
        if (!_port.IsOpen) return;
        try
        {
            if (_devPage != page) { await _radio.Invoke(p => p.Set("page=" + page)); _devPage = page; }
        }
        catch (Exception ex) { SetStatus("Прилад: " + ex.Message); }
        _devTimer ??= new DispatcherTimer(TimeSpan.FromMilliseconds(700), DispatcherPriority.Background, async (_, _) => await Poll());
        _devTimer.Start();
        await Poll();
    }

    async Task LeaveDevPage()
    {
        _devTimer?.Stop();
        if (_devPage < 0 || !_port.IsOpen) return;
        string orig = _orig.GetValueOrDefault("page", "0");
        if (orig == "6" || orig == "15") orig = "0";
        try { await _radio.Invoke(p => p.Set("page=" + orig)); } catch { }
        _devPage = -1;
    }

    async Task Poll()
    {
        if (_polling || !_port.IsOpen) return;
        int t = Tabs.SelectedIndex;
        if (t != TabDec && t != TabDev) { _devTimer?.Stop(); return; }
        _polling = true;
        try
        {
            var lines = await _radio.Invoke(p => p.Lines(t == TabDec ? "DECL?" : "DEVL?"));
            if (Tabs.SelectedIndex != t) return;
            if (lines.Count > 0 && lines[0].StartsWith("ERR")) // стара прошивка без DECL?/DEVL?
            {
                (t == TabDec ? DecStatus : DevStatus).Text = "Прилад не знає цієї команди — оновіть прошивку приладу (потрібна від 01.12.2026).";
                return;
            }
            if (t == TabDec) ShowDec(lines); else ShowDev(lines);
        }
        catch (Exception ex) { (t == TabDec ? DecStatus : DevStatus).Text = "Немає відповіді від приладу: " + ex.Message + " — оновіть прошивку (потрібні DECL?/DEVL?)"; }
        finally { _polling = false; }
    }

    static Dictionary<string, string> Kv(string line) => EfirPort.ParseKv(line);

    // ---------- Декодер ----------
    async Task DecCmd(string args)
    {
        if (!_port.IsOpen) return;
        try { await _radio.Invoke(p => p.Cmd("DEC " + args)); await Poll(); }
        catch (Exception ex) { DecStatus.Text = "Прилад: " + ex.Message; }
    }

    void ShowDec(List<string> lines)
    {
        if (lines.Count == 0 || !lines[0].StartsWith("DECL")) return;
        var h = Kv(lines[0]);
        int mode = int.Parse(h.GetValueOrDefault("mode", "0")), sel = int.Parse(h.GetValueOrDefault("sel", "-1"));
        var chans = new List<string>();
        string st = "", empty = "";
        var rows = new List<(int i, bool fresh, int lvl, int sg, string t1, string t2)>();
        foreach (var l in lines.Skip(1))
        {
            if (l.StartsWith("ST\t")) st = l[3..];
            else if (l.StartsWith("C ")) { int tab = l.IndexOf('\t'); if (tab > 0) chans.Add(l[(tab + 1)..]); }
            else if (l.StartsWith("EMPTY\t")) empty = l[6..];
            else if (l.StartsWith("R "))
            {
                var parts = l.Split('\t');
                var nums = parts[0].Split(' ');
                if (nums.Length >= 7 && parts.Length >= 3)
                    rows.Add((int.Parse(nums[1]), nums[2] == "1", int.Parse(nums[3]), int.Parse(nums[4]), parts[1], parts[2]));
            }
        }
        _decSync = true;
        if (mode != _decMode || sel != _decSel || DecChan.ItemCount == 0)
        {
            DecMode.SelectedIndex = mode;
            DecChan.Items.Clear();
            if (mode == 4) { DecChan.Items.Add("Увесь діапазон приладу"); DecChan.Items.Add("Лише 2,4 ГГц (2400–2483)"); DecChan.SelectedIndex = sel == 0 ? 1 : 0; }
            else { DecChan.Items.Add("Усі по черзі (рекомендовано)"); foreach (var c in chans) DecChan.Items.Add(c); DecChan.SelectedIndex = Math.Clamp(sel + 1, 0, DecChan.ItemCount - 1); }
            if (mode != _decMode) DecCard.Text = "Клацніть рядок — подробиці: що це, виробник, адреса, сила, скільки разів чули.";
            _decMode = mode; _decSel = sel;
        }
        DecPause.IsChecked = h.GetValueOrDefault("paused") == "1";
        DecPause.Content = DecPause.IsChecked == true ? "▶ Далі" : "⏸ Пауза";
        DecAfc.IsChecked = h.GetValueOrDefault("afc") == "1";
        DecAfc.IsVisible = mode == 1;
        bool rc = mode == 4;
        DecBandLabel.IsVisible = DecLo.IsVisible = DecHi.IsVisible = rc;
        if (rc && !DecLo.IsFocused) DecLo.Text = h.GetValueOrDefault("lo");
        if (rc && !DecHi.IsFocused) DecHi.Text = h.GetValueOrDefault("hi");
        _decSync = false;
        DecStatus.Text = (h.GetValueOrDefault("paused") == "1" ? "ПАУЗА · " : "") + st + (rows.Count == 0 && empty.Length > 0 ? "\n" + empty : "");
        // рядки: оновлюємо наявні (не перебудовуємо — клацання не губиться)
        while (DecList.Children.Count > rows.Count) DecList.Children.RemoveAt(DecList.Children.Count - 1);
        for (int k = 0; k < rows.Count; k++)
        {
            var r = rows[k];
            if (k >= DecList.Children.Count) DecList.Children.Add(MakeRow(async o => { if (o is int idx) await ShowDecCard(idx); }));
            var b = (Border)DecList.Children[k];
            b.Tag = r.i;
            var g = (Grid)b.Child!;
            ((Avalonia.Controls.Shapes.Ellipse)g.Children[0]).Fill = r.fresh ? new SolidColorBrush(Color.FromRgb(60, 255, 120)) : Brushes.Transparent;
            var sp = (StackPanel)g.Children[1];
            ((TextBlock)sp.Children[0]).Text = r.t1;
            ((TextBlock)sp.Children[1]).Text = r.t2;
            var right = (TextBlock)g.Children[2];
            right.Text = mode == 2 ? "" : mode == 3 ? $"+{r.lvl} дБ" : r.sg == 2 ? "сильний" : r.sg == 1 ? "середній" : "слабкий";
            right.Foreground = new SolidColorBrush(r.sg == 2 ? Color.FromRgb(60, 255, 120) : r.sg == 1 ? Color.FromRgb(255, 210, 0) : Color.FromRgb(150, 160, 190));
        }
    }

    // Рядок переліку: крапка «чули щойно», два рядки тексту, праворуч — сила словом.
    static Border MakeRow(Func<object, Task> onClick)
    {
        var g = new Grid { ColumnDefinitions = new ColumnDefinitions("18,*,Auto") };
        g.Children.Add(new Avalonia.Controls.Shapes.Ellipse { Width = 9, Height = 9, VerticalAlignment = Avalonia.Layout.VerticalAlignment.Top, Margin = new Thickness(0, 5, 0, 0) });
        var sp = new StackPanel();
        sp.Children.Add(new TextBlock { FontSize = 14, FontWeight = FontWeight.SemiBold, Foreground = new SolidColorBrush(Color.FromRgb(230, 240, 255)), TextTrimming = TextTrimming.CharacterEllipsis });
        sp.Children.Add(new TextBlock { FontSize = 12, Foreground = new SolidColorBrush(Color.FromRgb(150, 160, 190)), TextTrimming = TextTrimming.CharacterEllipsis });
        Grid.SetColumn(sp, 1); g.Children.Add(sp);
        var right = new TextBlock { FontSize = 12, Margin = new Thickness(8, 2, 0, 0) };
        Grid.SetColumn(right, 2); g.Children.Add(right);
        var b = new Border { Child = g, Padding = new Thickness(8, 4), CornerRadius = new CornerRadius(4), Cursor = new Cursor(StandardCursorType.Hand), Background = new SolidColorBrush(Color.FromRgb(18, 24, 40)) };
        b.PointerPressed += async (_, _) => { if (b.Tag is { } t) await onClick(t); }; // Tag: номер рядка (Декодер) чи адреса (Розумний дім)
        return b;
    }

    async Task ShowDecCard(int i)
    {
        try
        {
            var lines = await _radio.Invoke(p => p.Lines("DECD? " + i));
            var text = string.Join("\n", lines.Where(l => l.StartsWith("T")).Select(l => l.Length > 2 ? l[2..] : ""));
            DecCard.Text = text.Length > 0 ? text : "Рядок уже зник із переліку (оновився) — клацніть ще раз.";
            foreach (Border b in DecList.Children) b.Background = new SolidColorBrush(b.Tag is int k && k == i ? Color.FromRgb(38, 60, 100) : Color.FromRgb(18, 24, 40));
        }
        catch (Exception ex) { DecCard.Text = "Не вдалося: " + ex.Message; }
    }

    // ---------- Розумний дім ----------
    async Task<string> DevCmd(string args)
    {
        if (!_port.IsOpen) return "";
        try { var r = await _radio.Invoke(p => p.CmdUtf8("DEVC " + args)); await Poll(); return r; }
        catch (Exception ex) { DevStatus.Text = "Прилад: " + ex.Message; return ""; }
    }

    void ShowDev(List<string> lines)
    {
        if (lines.Count == 0 || !lines[0].StartsWith("DEVL")) return;
        var h = Kv(lines[0]);
        bool trk = h.GetValueOrDefault("trk") == "1";
        string st = "";
        string? sugName = null, sugText = null;
        var rows = new List<(string mac, int avg, int ch, bool fresh, bool rnd, bool smart, string name, string row2, string ago)>();
        string[]? trkp = null;
        var hist = new List<float>();
        var marks = new List<string>();
        foreach (var l in lines.Skip(1))
        {
            if (l.StartsWith("ST\t")) st = l[3..];
            else if (l.StartsWith("SUG ")) { var p = l.Split('\t'); if (p.Length >= 3) { sugName = p[1]; sugText = p[2]; } }
            else if (l.StartsWith("R "))
            {
                var p = l.Split('\t'); var n = p[0].Split(' ');
                if (n.Length >= 10 && p.Length >= 4)
                    rows.Add((n[2], int.Parse(n[3]), int.Parse(n[4]), n[6] == "1", n[7] == "1", n[8] == "1", p[1], p[2], p[3]));
            }
            else if (l.StartsWith("TRK ")) trkp = l.Split('\t');
            else if (l.StartsWith("H"))
            {
                int sp = l.IndexOf(' ');
                if (sp > 0) foreach (var v in l[(sp + 1)..].Split(',', StringSplitOptions.RemoveEmptyEntries))
                    if (int.TryParse(v, out var x)) hist.Add(x <= -128 ? float.NaN : x);
            }
            else if (l.StartsWith("M ")) { var p = l.Split(' '); if (p.Length >= 3) marks.Add($"{p[1]}: {p[2]} дБм"); }
        }
        DevStatus.Text = st + $" · кадрів: {h.GetValueOrDefault("frames", "0")}";
        DevSug.IsVisible = !trk;
        DevSugBtn.IsEnabled = sugName != null;
        DevSugTitle.Text = sugName != null ? "Поруч: " + sugName : "Поруч нічого не чути";
        DevSugText.Text = sugText ?? "Прилад слухає канали Wi-Fi: вимикачі, розетки, реле й датчики (Sonoff, Tuya, Shelly…) з'являться в переліку. Найсильніший пристрій пропонується сам.";
        DevListScroll.IsVisible = !trk;
        DevTrack.IsVisible = trk;
        if (trk && trkp != null)
        {
            var n = trkp[0].Split(' ');
            int shown = int.Parse(n[2]); bool ok = n[3] == "1", live = n[4] == "1", lost = n[5] == "1"; int best = int.Parse(n[6]);
            DevTrackTitle.Text = (trkp.Length > 2 ? trkp[1] + " · " + trkp[2] : "");
            DevDbm.Text = ok ? $"{shown} дБм" : "—";
            DevDbm.Foreground = live ? new SolidColorBrush(Color.FromRgb(230, 240, 255)) : new SolidColorBrush(Color.FromRgb(120, 130, 160));
            DevVerdict.Text = trkp.Length > 3 ? trkp[3] : "";
            DevVerdict.Foreground = ok ? QualityBrush(shown) : new SolidColorBrush(Color.FromRgb(255, 210, 0));
            DevTrackInfo.Text = (lost ? "загубили — шукаю на інших каналах" : live ? "наживо" : "пристрій мовчить") + $" · кадрів за хвилину: {n[8]}";
            DevBar.Set(ok ? shown : float.NaN, best > -128 ? best : float.NaN);
            DevGraph.SetSeries(hist, 0.5);
            DevMarks.Text = marks.Count > 0 ? "Позначки: " + string.Join(" · ", marks) : "Позначки: ходіть із приладом і натискайте «Позначити місце» — середній сигнал за 10 с у кожній точці.";
            _devSync = true; DevToneBtn.IsChecked = h.GetValueOrDefault("tone") == "1"; _devSync = false;
            return;
        }
        while (DevList.Children.Count > rows.Count) DevList.Children.RemoveAt(DevList.Children.Count - 1);
        for (int k = 0; k < rows.Count; k++)
        {
            var r = rows[k];
            if (k >= DevList.Children.Count) DevList.Children.Add(MakeRow(async o => { if (o is string mac) await DevCmd("follow=" + mac); }));
            var b = (Border)DevList.Children[k];
            b.Tag = r.mac;
            var g = (Grid)b.Child!;
            ((Avalonia.Controls.Shapes.Ellipse)g.Children[0]).Fill = r.fresh ? new SolidColorBrush(Color.FromRgb(60, 255, 120)) : Brushes.Transparent;
            var sp = (StackPanel)g.Children[1];
            var t1 = (TextBlock)sp.Children[0];
            t1.Text = r.name;
            t1.Foreground = new SolidColorBrush(r.rnd ? Color.FromRgb(120, 130, 160) : r.smart ? Color.FromRgb(140, 235, 170) : Color.FromRgb(230, 240, 255));
            ((TextBlock)sp.Children[1]).Text = r.row2;
            var right = (TextBlock)g.Children[2];
            right.Text = r.ago;
            right.Foreground = new SolidColorBrush(r.fresh ? Color.FromRgb(60, 255, 120) : Color.FromRgb(120, 130, 160));
            ToolTip.SetTip(b, "Клацніть — стежити за силою сигналу цього пристрою");
        }
        if (rows.Count == 0 && DevList.Children.Count == 0) DevStatus.Text += " · поки нікого не чути (пристрої шлють кадри раз на кілька секунд)";
    }

    // ---------- Картка ----------
    readonly Dictionary<string, byte[]> _sdCache = new();
    List<(string name, long size)> _sdFiles = new();
    DateTime _sdDelArm = DateTime.MinValue;

    static string SdDir() => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "ЕФІР — з картки");

    static string Size(long b) => b >= 1 << 20 ? $"{b / 1048576.0:0.0} МБ" : b >= 1024 ? $"{b / 1024.0:0} КБ" : $"{b} Б";

    async Task RefreshSd()
    {
        if (!_port.IsOpen) { SdInfo.Text = "Підключіть прилад."; return; }
        try
        {
            var info = await _radio.Invoke(p => p.Sd("SD?"));
            var kv = Kv(info);
            string err = "";
            var files = await _radio.Invoke(p => p.SdList(out err));
            _sdFiles = files;
            bool mounted = kv.GetValueOrDefault("mounted") == "1";
            SdInfo.Text = mounted
                ? $"Картка {kv.GetValueOrDefault("type", "")}: вільно {kv.GetValueOrDefault("free_mb", "?")} МБ із {kv.GetValueOrDefault("total_mb", "?")} МБ · файлів: {files.Count} (тека EFIR)"
                : $"Картки немає або вона не читається ({kv.GetValueOrDefault("err", err)}). Вставте картку microSD (FAT32) у прилад і натисніть «Оновити».";
            var items = files.OrderByDescending(f => f.name).Select(f => new ListBoxItem { Content = $"{f.name}   ·   {Size(f.size)}   ·   {Kind(f.name)}", Tag = f.name }).ToList();
            SdFiles.ItemsSource = items;
        }
        catch (Exception ex) { SdInfo.Text = "Картка: " + ex.Message; }
    }

    static string Kind(string n)
    {
        var u = n.ToUpperInvariant();
        return u.EndsWith(".PNG") ? "знімок екрана" : u.StartsWith("IQ") && u.EndsWith(".TXT") ? "опис знімка IQ (частота, швидкість)" : u.EndsWith(".CS8") ? "знімок IQ (8 біт)" : u.StartsWith("NETS") ? "мережі Wi-Fi" : u.StartsWith("INTF") ? "перешкоди"
             : u.StartsWith("CHAN") ? "канали Wi-Fi" : u.StartsWith("RC") ? "коди пультів" : u.StartsWith("DEVSIG") ? "позначки «Розумного дому»" : u.EndsWith(".CSV") ? "таблиця" : u.EndsWith(".TXT") || u.EndsWith(".JSON") ? "текст" : "файл";
    }

    List<string> SelectedSd() => SdFiles.SelectedItems?.OfType<ListBoxItem>().Select(i => (string)i.Tag!).ToList() ?? new();

    async Task<byte[]> GetSd(string name)
    {
        if (_sdCache.TryGetValue(name, out var d)) return d;
        long size = _sdFiles.FirstOrDefault(f => f.name == name).size;
        var data = await _radio.Invoke(p => p.SdGet(name, (got, all) => Dispatcher.UIThread.Post(() => SdInfo.Text = $"{name}: {got * 100 / Math.Max(1, all)}% ({Size(got)} із {Size(all)})")));
        if (size < 4 << 20) _sdCache[name] = data;
        return data;
    }

    async Task PreviewSd()
    {
        var sel = SelectedSd();
        if (sel.Count != 1) { SdImage.IsVisible = false; SdText.Text = sel.Count > 1 ? $"Вибрано файлів: {sel.Count}" : ""; return; }
        string name = sel[0];
        long size = _sdFiles.FirstOrDefault(f => f.name == name).size;
        var u = name.ToUpperInvariant();
        if (u.EndsWith(".CS8")) { SdImage.IsVisible = false; SdText.Text = $"{name} — сирий знімок IQ ({Size(size)}): пари байтів I, Q зі знаком. Відкривається в SDR++/inspectrum як «cs8»; частота й швидкість — у сусідньому .TXT чи журналі."; return; }
        if (size > 2 << 20) { SdImage.IsVisible = false; SdText.Text = $"{name} — {Size(size)}: завеликий для перегляду; «Зберегти на комп'ютер»."; return; }
        try
        {
            var data = await GetSd(name);
            if (u.EndsWith(".PNG") || u.EndsWith(".BMP"))
            {
                using var ms = new MemoryStream(data);
                SdImage.Source = new Bitmap(ms);
                SdImage.IsVisible = true;
                SdText.Text = $"{name} — {Size(size)}";
            }
            else
            {
                SdImage.IsVisible = false;
                var text = System.Text.Encoding.UTF8.GetString(data);
                var lines = text.Split('\n');
                SdText.Text = lines.Length > 300 ? string.Join("\n", lines.Take(300)) + $"\n… ще {lines.Length - 300} рядків" : text;
            }
            SdInfo.Text = $"{name}: прочитано {Size(data.Length)}, контрольна сума збіглась";
        }
        catch (Exception ex) { SdText.Text = "Не вдалося прочитати: " + ex.Message; }
    }

    async Task SaveSdFiles()
    {
        var sel = SelectedSd();
        if (sel.Count == 0) { SdInfo.Text = "Виберіть файли в переліку (Ctrl/Cmd — кілька)."; return; }
        Directory.CreateDirectory(SdDir());
        int ok = 0;
        foreach (var name in sel)
        {
            try { File.WriteAllBytes(Path.Combine(SdDir(), name), await GetSd(name)); ok++; }
            catch (Exception ex) { SdInfo.Text = $"{name}: {ex.Message}"; }
        }
        SdInfo.Text = $"Збережено файлів: {ok} із {sel.Count} → {SdDir()}";
    }

    async Task DeleteSdFiles()
    {
        var sel = SelectedSd();
        if (sel.Count == 0) { SdInfo.Text = "Виберіть файли, які видалити."; return; }
        if ((DateTime.Now - _sdDelArm).TotalSeconds > 5) // спершу — підтвердження другим натисканням
        {
            _sdDelArm = DateTime.Now;
            SdDeleteBtn.Content = $"Точно видалити {sel.Count}? Натисніть ще раз";
            _ = Task.Delay(5000).ContinueWith(_ => Dispatcher.UIThread.Post(() => SdDeleteBtn.Content = "Видалити з картки…"));
            return;
        }
        _sdDelArm = DateTime.MinValue;
        SdDeleteBtn.Content = "Видалити з картки…";
        int ok = 0;
        foreach (var name in sel)
        {
            var r = await _radio.Invoke(p => p.Sd("SDRM " + name));
            if (r.StartsWith("OK")) { ok++; _sdCache.Remove(name); }
        }
        await RefreshSd();
        SdInfo.Text = $"Видалено з картки: {ok} із {sel.Count}. " + SdInfo.Text;
    }

    async Task SdWrite(string cmd, string what, double timeout)
    {
        if (!_port.IsOpen) return;
        SdInfo.Text = $"Записую {what} на картку…";
        try
        {
            var r = await _radio.Invoke(p => p.Sd(cmd, timeout));
            await RefreshSd();
            SdInfo.Text = (r.StartsWith("OK") ? $"Записано ({what}): " + r[2..].Trim() : $"Не вдалося ({what}): " + r) + " · " + SdInfo.Text;
        }
        catch (Exception ex) { SdInfo.Text = $"Не вдалося ({what}): {ex.Message}"; }
    }

    static void OpenFolder(string dir)
    {
        try
        {
            Directory.CreateDirectory(dir);
            if (OperatingSystem.IsWindows()) Process.Start(new ProcessStartInfo("explorer.exe", $"\"{dir}\"") { UseShellExecute = true });
            else if (OperatingSystem.IsMacOS()) Process.Start("open", $"\"{dir}\"");
            else Process.Start("xdg-open", dir);
        }
        catch { }
    }

    // ---------- Прилад ----------
    async Task RefreshDeviceTab()
    {
        if (!_port.IsOpen) { PState.Text = "Підключіть прилад."; return; }
        try
        {
            var cfg = Kv(await _radio.Invoke(p => p.Cfg()));
            var bat = Kv(await _radio.Invoke(p => p.Cmd("BAT?")));
            var up = Kv(await _radio.Invoke(p => p.Cmd("UP?")));
            var sd = Kv(await _radio.Invoke(p => p.Sd("SD?")));
            var my = await _radio.Invoke(p => p.MyNet());
            _pSync = true;
            int I(string k, int d) => int.TryParse(cfg.GetValueOrDefault(k), out var v) ? v : d;
            PBright.Value = I("bright", 60); PVol.Value = I("vol", 40);
            PLang.SelectedIndex = I("lang", 0); PBatSave.SelectedIndex = I("batsave", 0); PFilter.SelectedIndex = I("filter", 0);
            PAvg.SelectedIndex = I("avg", 2); PStep.SelectedIndex = I("step", 3);
            PFlip.IsChecked = I("flip", 0) == 1; PPeak.IsChecked = I("peak", 1) == 1; PMarker.IsChecked = I("marker", 1) == 1; PDc.IsChecked = I("dc", 1) == 1;
            _pSync = false;
            int pct = int.TryParse(bat.GetValueOrDefault("pct"), out var bp) ? bp : -1;
            string power = bat.GetValueOrDefault("charging") == "1" ? "заряджається" : bat.GetValueOrDefault("charged") == "1" ? "заряджено" : bat.GetValueOrDefault("power") == "1" ? "від USB" : "від батареї";
            long ms = long.TryParse(up.GetValueOrDefault("ms"), out var m) ? m : 0;
            var span = TimeSpan.FromMilliseconds(ms);
            PState.Text =
                $"Прилад: {_port.Info}\n" +
                $"Батарея: {(pct >= 0 ? pct + "%" : "—")} ({power}), {bat.GetValueOrDefault("mv", "?")} мВ\n" +
                $"Працює: {(int)span.TotalHours} год {span.Minutes} хв від увімкнення · вільної пам'яті (мінімум) {up.GetValueOrDefault("minfree", "?")} Б" + (up.GetValueOrDefault("coredump") == "1" ? " · є запис збою (CD?)" : "") + "\n" +
                $"Картка: " + (sd.GetValueOrDefault("mounted") == "1" ? $"{sd.GetValueOrDefault("type")}, вільно {sd.GetValueOrDefault("free_mb")} МБ із {sd.GetValueOrDefault("total_mb")} МБ, файлів {sd.GetValueOrDefault("files")}" : "немає") + "\n" +
                $"Частота приладу до пульта: {_orig.GetValueOrDefault("freq", "?")} МГц, підсилення {(_orig.GetValueOrDefault("gain", "-1") == "-1" ? "авто" : _orig.GetValueOrDefault("gain"))} — повернуться після відключення\n" +
                $"Моя мережа на приладі: " + (my is { } mn ? NetLabel(mn.ssid, mn.channel) : "не вибрано") + "\n" +
                $"Режим декодера: {DecModes[Math.Clamp(I("dec", 1), 0, DecModes.Length - 1)]}";
        }
        catch (Exception ex) { PState.Text = "Прилад: " + ex.Message; }
    }

    async Task PSet(string key, int value, string what)
    {
        if (_pSync || !_port.IsOpen || value < 0) return;
        try
        {
            var r = await _radio.Invoke(p => p.Set($"{key}={value}"));
            _orig[key] = value.ToString(CultureInfo.InvariantCulture);
            PSaved.Text = r.StartsWith("OK") ? $"Записано в прилад: {what}" : "Прилад: " + r;
        }
        catch (Exception ex) { PSaved.Text = "Прилад: " + ex.Message; }
    }

    // ---------- довідка для кожної вкладки ----------
    static string Help(int tab) => tab switch
    {
        TabSpec => "• Клацання по спектру чи водоспаду — маркер (частота, рівень, скільки часу зайнято); права кнопка — прибрати.\n• Подвійне клацання — перейти на цю частоту.\n• Потягніть мишею вбік — зсунути огляд (як карту).\n• Коліщатко над графіком — ширина огляду 80 / 40 / 16 МГц; над цифрою частоти — змінити цю цифру.\n• Унизу — завантаженість ефіру й оцінка каналів Wi-Fi 1–13; у рамці — порада, на який із 1, 6, 11 перевести роутер.\n• Сірі трикутники внизу — власні завади плати (кварц 40 МГц, USB 48 МГц): пік і порада їх оминають.",
        TabPano => "Увесь діапазон приладу 1840–2720 МГц вікнами по 80 МГц: рівень (зараз і максимум) і зайнятість кожної ділянки.\n• Наведіть мишу — частота, рівень, зайнятість.\n• Подвійне клацання — «Спектр» на цій частоті.\n• «Почати рахунок заново» — скинути максимум і зайнятість.",
        TabListen => "Прослуховування: прилад шле вузький потік IQ, пульт сам демодулює й грає звук на комп'ютері.\n• NFM — рації й радіоняні; AM — авіа; WFM — звук аналогових відеопередавачів; USB/LSB — радіоаматори; CW — телеграф.\n• Клацання по спектру — слухати там; коліщатко над цифрами — точне налаштування.\n• Шумодав: звук лише коли сигнал на стільки дБ вище шуму.",
        TabNets => "Мережі Wi-Fi навколо: прилад сканує 13 каналів (~2 с).\n• Карта каналів: кожна мережа — «шапка» над своїми каналами, висота — сила сигналу.\n• Клацніть мережу — картка з порадами (захист, WPS, канал, ширина).\n• «Це моя мережа» — запам'ятати (і на приладі); «Сила сигналу →» — стежити за нею.\n• Порада щодо каналу враховує і мережі, і завантаженість ефіру зі «Спектра».",
        TabMy => "Сила сигналу вашої мережі наживо — щоб знайти «мертві зони» й краще місце для роутера.\n• Виберіть мережу (або «Знайти мережі») і натисніть «Стежити»: прилад шукає лише її на її каналі — кілька оновлень за секунду.\n• Ходіть із приладом (і ноутбуком): число й графік показують, де сигнал кращий. «Тон» — гудки, що частішають, коли сильніше.\n• Межі: від −67 дБм — добре (відеодзвінки), до −78 — слабко, нижче — зв'язок рветься.\n• «Позначити» — записати середнє за 5 с для місця (кухня, спальня…).\n• «Тихо» — прилад нічого не передає, лише слухає маяки роутера.",
        TabInterf => "Що ще працює в смузі Wi-Fi 2,4 ГГц, крім мереж: пульт ~2 с слухає ефір і групує сигнали за шириною й часткою часу.\n• Помаранчева крапка — заважає постійно; червона — заважає вашій мережі (якщо її вибрано).\n• «Активне N% часу» — як часто джерело в ефірі; «сила» — наскільки воно вище шуму.\n• Клацніть рядок чи рамку на смузі — пояснення й поради; «Знайти, де це джерело» — «Шукач» на його смузі.\n• Класифікація — підказка, не вирок.",
        TabHunt => "Пошук джерела сигналу: велике число — наскільки сигнал вище шуму (дБ). Ходіть із приладом: число росте — ви ближче.\n• Стрілка ▲/▼ — порівняння з тим, що було 10 с тому.\n• «Найсильніший в огляді» — стежить за найсильнішим сигналом у смузі «Спектра»; «Зафіксувати» — міряє на заданій частоті (поле МГц чи маркер «Спектра») у вибраній ширині.\n• Тон — гудки на комп'ютері: вищі й частіші — сильніше.\n• Біля джерела вхід може перевантажитись — тоді зменште підсилення («Приймач» ліворуч).",
        TabDec => "Що передають цифрові пристрої поруч — розбирає сам прилад, пульт показує перелік.\n• Bluetooth: телефони, годинники, навушники, мітки, датчики (виробник, сила, скільки разів чули). «Швидко» — безперервно, «економно» — знімками.\n• Розумний дім: кадри Zigbee / Thread / Matter (вміст зашифрований — видно службові поля).\n• LoRa 2,4 ГГц.\n• Пульти 2,4 ГГц: nRF24L01+, Si24R1, BK2425, XN297 (дрони, іграшки, камери, підвіси) — обидва формати nRF24, і без поля керування, і з ним (Enhanced ShockBurst). Рядок — один пульт за адресою; у картці — формат, останній код, скільки різних кодів, підтвердження від приймача й частоти, де пульт чули. Пульт на іншому чипі — жовтий рядок «Невідомий передавач» із частотою.\n• Клацніть рядок — картка з поясненнями.",
        TabDev => "Куди дістає сигнал пристроїв Wi-Fi розумного дому (вимикачі, розетки, реле, датчики — Sonoff, Tuya, Shelly, ESPHome…).\n• Прилад слухає канали Wi-Fi нічого не передаючи; зелені назви — відомі виробники розумних пристроїв, сірі — телефони з випадковою адресою.\n• Найсильніший пристрій пропонується вгорі — «Стежити»; або клацніть будь-який рядок.\n• Стеження: сила сигналу, графік хвилини, межі «надійно / може губитись / на межі», позначки місць (і на картку приладу).",
        TabCard => "Файли на картці пам'яті приладу (тека EFIR): знімки екрана, знімки IQ, журнали мереж, перешкод, каналів, пультів.\n• Клацніть файл — перегляд (картинка чи таблиця); Ctrl/Cmd — кілька.\n• «Зберегти на комп'ютер» — у Документи / «ЕФІР — з картки».\n• «Записати на картку» — прилад сам зробить знімок, скан мереж, звіт перешкод, знімок IQ чи серію панорами.\n• «Видалити» — двома натисканнями (захист від випадкового).",
        TabDevice => "Налаштування самого приладу (як у його меню «Налаштування»): яскравість, гучність, мова, економія батареї, вигляд графіка.\n• Зміни записуються одразу й лишаються після вимкнення.\n• Праворуч — стан: батарея, час роботи, картка, «моя мережа».\n• Калібрування сенсора — лише на приладі (кнопка BOOT під час заставки).",
        _ => "",
    };
}
