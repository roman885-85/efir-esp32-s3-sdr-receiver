// Головне вікно пульта: власний інтерфейс (не дзеркало приладу). Плата лише віддає сирі знімки IQ; спектр, водоспад,
// завантаженість ефіру, оцінку каналів Wi-Fi і панораму рахує й малює сам пульт.
// Під час роботи прилад показує «керує комп'ютер». Наприкінці (Відключити, закриття вікна, «Віддати керування») пульт
// повертає приладу його частоту й підсилення (SET), прочитані при підключенні, — налаштування користувача не змінюються.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Threading.Tasks;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Threading;

namespace Efir;

public partial class MainWindow : Window
{
    readonly EfirPort _port = new();
    readonly Radio _radio;
    readonly SpectrumModel _model = new();
    readonly SpectrumModel _lmodel = new();      // вузький спектр «Слухати»
    readonly List<Button> _modeBtns = new();
    Dictionary<string, string> _orig = new();   // CFG? приладу при підключенні — повернути наприкінці
    readonly List<Button> _spanBtns = new();
    readonly DispatcherTimer _timer;
    bool _devRestored = true;
    List<EfirPort.WifiNet> _nets = new();
    string? _selNet;
    readonly DispatcherTimer _scanTimer;
    bool _scanning;

    public MainWindow()
    {
        InitializeComponent();
        _radio = new Radio(_port);
        Spec.Attach(_model); Wf.Attach(_model); Util.Attach(_model, utilOnly: true); // завантаженість — 4 рази/с
        FreqPlot.AnyChanged += () => { Spec.InvalidateVisual(); Wf.InvalidateVisual(); Util.InvalidateVisual(); };
        foreach (var v in new FreqPlot[] { Spec, Wf, Util }) { v.TuneRequested += m => TuneTo((int)Math.Round(m)); v.ZoomRequested += Zoom; }
        LSpec.Attach(_lmodel); LWf.Attach(_lmodel);
        foreach (var v in new FreqPlot[] { LSpec, LWf }) v.TuneRequested += m => ListenTo((long)Math.Round(m * 1e6));
        _radio.ListenSpectrum += f => Dispatcher.UIThread.Post(() => _lmodel.Add(f));
        LFreq.Changed += khz => ListenTo(khz * 1000);
        BuildModes();
        VolumeSlider.PropertyChanged += (_, e) => { if (e.Property == Slider.ValueProperty && _radio.Audio != null) _radio.Audio.Volume = (float)(VolumeSlider.Value / 100.0); };
        SquelchSlider.PropertyChanged += (_, e) => { if (e.Property == Slider.ValueProperty) _radio.Demod.SquelchDb = (float)SquelchSlider.Value; };
        AudioBtn.IsCheckedChanged += (_, _) => SetAudio(AudioBtn.IsChecked == true && Tabs.SelectedIndex == 2);
        _radio.Spectrum += f => Dispatcher.UIThread.Post(() =>
        {
            long t0 = System.Diagnostics.Stopwatch.GetTimestamp();
            _model.Add(f);
            if (Tabs.SelectedIndex == TabInterf) IfFeed(f);
            else if (Tabs.SelectedIndex == TabHunt) HuntFeed(f);
            double ms = System.Diagnostics.Stopwatch.GetElapsedTime(t0).TotalMilliseconds;
            if (ms > 150) EfirPort.Trace?.Invoke($"   ! кадр спектра оброблявся {ms:0} мс (вкладка {Tabs.SelectedIndex})");
        });
        _radio.Panorama += d => Dispatcher.UIThread.Post(() => Pano.Data = d);
        _radio.Error += e => SetStatus("Збій зв'язку (повторюю): " + e);
        Pano.OpenSpectrum += mhz => { Tabs.SelectedIndex = 0; TuneTo(mhz); };
        Pano.Hover += s => PanoHover.Text = s.Length > 0 ? s : "Наведіть мишу — частота, рівень, зайнятість; подвійне клацання — Спектр там";
        PanoResetBtn.Click += (_, _) => { _radio.ResetPano = true; };
        Tabs.SelectionChanged += (_, e) => { if (ReferenceEquals(e.Source, Tabs)) OnTab(); }; // вибір у списках усередині вкладок теж «спливає» сюди
        Freq.Changed += TuneTo;
        FreqBox.KeyDown += (_, e) =>
        {
            if (e.Key != Key.Enter) return;
            if (int.TryParse(FreqBox.Text, NumberStyles.Integer, CultureInfo.InvariantCulture, out var f) && f >= Dsp.MinMhz && f <= Dsp.MaxMhz) { TuneTo(f); FreqBox.Text = ""; }
            else SetStatus($"Частота — ціле число МГц від {Dsp.MinMhz} до {Dsp.MaxMhz}");
        };
        BuildSpans();
        BuildPresets();
        RefreshPorts();

        RefreshBtn.Click += (_, _) => RefreshPorts();
        ConnectBtn.Click += async (_, _) => { if (_port.IsOpen) await Disconnect(); else await Connect(); };
        RunBtn.Click += (_, _) => SetRunning(_radio.Paused);
        GainAutoBox.IsCheckedChanged += (_, _) => { bool a = GainAutoBox.IsChecked == true; GainSlider.IsEnabled = !a; _radio.GainAuto = a; };
        GainSlider.PropertyChanged += (_, e) => { if (e.Property == Slider.ValueProperty) { _radio.GainCode = (int)GainSlider.Value; GainLabel.Text = $"Підсилення вручну: {(int)GainSlider.Value}"; } };
        MaxBox.IsCheckedChanged += (_, _) => { _model.ShowMax = MaxBox.IsChecked == true; Spec.InvalidateVisual(); };
        AvgBox.IsCheckedChanged += (_, _) => { _model.ShowAvg = AvgBox.IsChecked == true; Spec.InvalidateVisual(); };
        AutoBox.IsCheckedChanged += (_, _) =>
        {
            bool a = AutoBox.IsChecked == true; _model.AutoScale = a; TopSlider.IsEnabled = RangeSlider.IsEnabled = !a;
            if (!a) { TopSlider.Value = _model.Top; RangeSlider.Value = _model.Range; }
        };
        TopSlider.PropertyChanged += (_, e) => { if (e.Property == Slider.ValueProperty) { TopLabel.Text = $"Верх шкали: {(int)TopSlider.Value} дБFS"; if (!_model.AutoScale) { _model.Top = (float)TopSlider.Value; Spec.InvalidateVisual(); } } };
        RangeSlider.PropertyChanged += (_, e) => { if (e.Property == Slider.ValueProperty) { RangeLabel.Text = $"Висота шкали: {(int)RangeSlider.Value} дБ"; if (!_model.AutoScale) { _model.Range = (float)RangeSlider.Value; Spec.InvalidateVisual(); } } };
        ResetBtn.Click += (_, _) => _model.ResetAccum();
        GiveBackBtn.Click += async (_, _) => { SetRunning(false); await Task.Run(RestoreDevice); SetStatus("Прилад керує собою сам (частоту й підсилення повернено). «▶ Пуск» — знову приймати"); };

        ScanBtn.Click += async (_, _) => await ScanNets();
        ChanMap.Picked += SelectNet;
        ChanMap.Util = ch => _model.HasData ? _model.ChannelUtil(ch) : double.NaN;
        _scanTimer = new DispatcherTimer(TimeSpan.FromSeconds(15), DispatcherPriority.Background, async (_, _) => { if (Tabs.SelectedIndex == TabNets) await ScanNets(); });
        AutoScanBox.IsCheckedChanged += (_, _) => { if (AutoScanBox.IsChecked == true) _scanTimer.Start(); else _scanTimer.Stop(); };
        _timer = new DispatcherTimer(TimeSpan.FromMilliseconds(400), DispatcherPriority.Background, (_, _) =>
        {
            long t0 = System.Diagnostics.Stopwatch.GetTimestamp();
            UpdateInfo();
            double ms = System.Diagnostics.Stopwatch.GetElapsedTime(t0).TotalMilliseconds;
            if (ms > 150) EfirPort.Trace?.Invoke($"   ! рядок стану оновлювався {ms:0} мс");
        });
        _timer.Start();
        InitMyNet();
        InitInterf();
        InitDevice();
        HelpText.Text = Help(Tabs.SelectedIndex);
        Closing += (_, _) => { _timer.Stop(); _devTimer?.Stop(); SetAudio(false); StopTone(); _radio.Stop(); RestoreDevice(); _port.Dispose(); };
        Opened += async (_, _) => { if (UiTestPort != null) await RunUiTest(); };
    }

    // ---------- частота й огляд ----------

    void TuneTo(int mhz)
    {
        mhz = Dsp.LoFor(Math.Clamp(mhz, Dsp.MinMhz, Dsp.MaxMhz)); // гетеродин не на сітці 20 МГц — як на приладі
        _radio.CenterMhz = mhz;
        Freq.Mhz = mhz;
        if (Tabs.SelectedIndex == 1) Tabs.SelectedIndex = 0;
    }

    void Zoom(int dir) => SetSpan(Math.Clamp(_radio.SpanIdx + dir, 0, Dsp.Spans.Length - 1));

    void SetSpan(int i)
    {
        _radio.SpanIdx = i;
        for (int k = 0; k < _spanBtns.Count; k++)
            _spanBtns[k].Background = k == i ? new SolidColorBrush(Color.FromRgb(40, 110, 200)) : new SolidColorBrush(Color.FromRgb(38, 46, 70));
    }

    void BuildSpans()
    {
        for (int i = 0; i < Dsp.Spans.Length; i++)
        {
            int idx = i;
            var b = new Button { Content = Dsp.Spans[i].name, MinWidth = 64, HorizontalContentAlignment = Avalonia.Layout.HorizontalAlignment.Center };
            ToolTip.SetTip(b, $"Ширина огляду {Dsp.Spans[i].name} (вибірка {Dsp.Spans[i].msps} MS/s); коліщатко над графіком — так само");
            b.Click += (_, _) => SetSpan(idx);
            _spanBtns.Add(b);
            SpanPanel.Children.Add(b);
        }
        SetSpan(0);
    }

    // Канали одним натисканням — та сама таблиця, що на приладі («Ще…» → «Канали одним дотиком»).
    void BuildPresets()
    {
        foreach (var (group, hint, items) in Dsp.Presets)
        {
            var row = new DockPanel();
            var label = new TextBlock { Text = group, Width = 70, VerticalAlignment = Avalonia.Layout.VerticalAlignment.Center, FontSize = 12 };
            DockPanel.SetDock(label, Dock.Left);
            row.Children.Add(label);
            var wrap = new WrapPanel();
            foreach (var (ch, mhz) in items)
            {
                var b = new Button { Content = ch.ToString(CultureInfo.InvariantCulture), MinWidth = 36, Margin = new Thickness(0, 0, 4, 4),
                                     HorizontalContentAlignment = Avalonia.Layout.HorizontalAlignment.Center };
                ToolTip.SetTip(b, $"{group} {ch} · {mhz} МГц — {hint}");
                int f = mhz;
                b.Click += (_, _) => TuneTo(f);
                wrap.Children.Add(b);
            }
            row.Children.Add(wrap);
            PresetPanel.Children.Add(row);
        }
    }

    // ---------- вкладки ----------
    int _lastTab;
    void OnTab()
    {
        int t = Tabs.SelectedIndex;
        EfirPort.Trace?.Invoke($"   [вкладка {t}]");
        if (t == TabListen && _lastTab != TabListen) // «Слухати»: з маркера «Спектра» (чи середини огляду)
        {
            double mhz = _model.Marker ?? _model.Lo;
            ListenTo((long)Math.Round(mhz * 1000) * 1000);
        }
        int prev = _lastTab;
        _lastTab = t;
        if (t != TabInterf && t != TabHunt) RestoreView();           // огляд «Спектра» — яким був до «Перешкод» / «Шукача»
        if ((prev == TabDec || prev == TabDev) && t != TabDec && t != TabDev) _ = LeaveDevPage();
        ApplyTabMode();
        if (t == TabInterf) EnterInterf();
        if (t == TabHunt) EnterHunt();
        if (t == TabDec) _ = EnterDevPage(6);
        if (t == TabDev) _ = EnterDevPage(15);
        if (t == TabCard) _ = RefreshSd();
        if (t == TabDevice) _ = RefreshDeviceTab();
        if (t == TabMy) FillMyNetBox();
        SetAudio(t == TabListen && AudioBtn.IsChecked == true);
        UpdateTone();
        HelpText.Text = Help(t);
        // бічна панель — лише те, що стосується вкладки (решта — на самій вкладці)
        RxExp.IsVisible = t is TabSpec or TabPano or TabListen or TabNets or TabInterf or TabHunt;
        ViewExp.IsVisible = t is TabSpec or TabListen;
        PresetExp.IsVisible = t == TabSpec;
    }

    // Що робить приймач на кожній вкладці: на «Мережах», «Перешкодах» і «Шукачі» йде потік спектра; «Моя мережа» —
    // повторний пошук однієї мережі; «Декодер», «Розумний дім», «Картка» й «Прилад» — приймач у приладу (пульт мовчить).
    void ApplyTabMode()
    {
        int t = Tabs.SelectedIndex;
        _radio.Mode = t switch
        {
            TabPano => RadioMode.Panorama,
            TabListen => RadioMode.Listen,
            TabMy => MyTrackBtn.IsChecked == true && _myTarget != null ? RadioMode.Track : RadioMode.Idle,
            TabDec or TabDev or TabCard or TabDevice => RadioMode.Idle,
            _ => RadioMode.Spectrum,
        };
    }

    // ---------- прослуховування ----------
    void ListenTo(long hz)
    {
        hz = Math.Clamp(hz, Dsp.MinMhz * 1_000_000L, Dsp.MaxMhz * 1_000_000L);
        _radio.ListenHz = hz;
        LFreq.Khz = (long)Math.Round(hz / 1000.0);
        UpdatePassband();
    }

    void UpdatePassband()
    {
        double c = _radio.ListenHz / 1e6;
        (double lo, double hi) = _radio.ListenMode switch
        {
            DemodMode.NFM => (-0.006, 0.006), DemodMode.AM => (-0.0045, 0.0045), DemodMode.WFM => (-0.06, 0.06),
            DemodMode.USB => (0.0003, 0.003), DemodMode.LSB => (-0.003, -0.0003), _ => (-0.00025, 0.00025),
        };
        LSpec.Passband = (c + lo, c + hi, c);
        LSpec.InvalidateVisual();
    }

    void BuildModes()
    {
        foreach (var m in Enum.GetValues<DemodMode>())
        {
            var mode = m;
            var b = new Button { Content = m.ToString(), MinWidth = 52, HorizontalContentAlignment = Avalonia.Layout.HorizontalAlignment.Center };
            ToolTip.SetTip(b, m switch
            {
                DemodMode.NFM => "Вузька ЧМ: рації, радіомікрофони, радіоняні",
                DemodMode.AM => "АМ: авіа, деякі старі передавачі",
                DemodMode.WFM => "Широка ЧМ: звук аналогових відеопередавачів, мовлення",
                DemodMode.USB => "Верхня бічна смуга (SSB): радіоаматори",
                DemodMode.LSB => "Нижня бічна смуга (SSB)",
                _ => "Телеграф: несуча на частоті → тон 700 Гц",
            });
            b.Click += (_, _) => SetMode(mode);
            _modeBtns.Add(b);
            ModePanel.Children.Add(b);
        }
        SetMode(DemodMode.NFM);
    }

    void SetMode(DemodMode m)
    {
        _radio.ListenMode = m;
        for (int i = 0; i < _modeBtns.Count; i++)
            _modeBtns[i].Background = (DemodMode)i == m ? new SolidColorBrush(Color.FromRgb(40, 110, 200)) : new SolidColorBrush(Color.FromRgb(38, 46, 70));
        UpdatePassband();
    }

    // Звукову карту відкриваємо й закриваємо не в потоці вікна: перший запуск CoreAudio триває до кількох секунд.
    bool _audioStarting;
    void SetAudio(bool on)
    {
        if (on && _radio.Audio == null && !_audioStarting)
        {
            _audioStarting = true;
            float vol = (float)(VolumeSlider.Value / 100.0);
            Task.Run(() => { var a = AudioOut.Create(); a.Volume = vol; return a.Start() ? a : null; }).ContinueWith(t => Dispatcher.UIThread.Post(() =>
            {
                _audioStarting = false;
                var a = t.IsCompletedSuccessfully ? t.Result : null;
                if (a == null) { SetStatus("Звук не запустився на цьому комп'ютері"); return; }
                if (Tabs.SelectedIndex == TabListen && AudioBtn.IsChecked == true && _radio.Audio == null) _radio.Audio = a;
                else Task.Run(a.Stop);
            }));
        }
        else if (!on && _radio.Audio != null) { var a = _radio.Audio; _radio.Audio = null; Task.Run(a.Stop); }
    }

    // ---------- мережі Wi-Fi ----------

    async Task ScanNets()
    {
        if (_scanning) return;
        if (!_port.IsOpen) { ScanInfo.Text = "Спершу підключіть плату"; return; }
        _scanning = true; ScanBtn.IsEnabled = false;
        ScanInfo.Text = "Сканую… (плата слухає всі 13 каналів, ~2 с)";
        bool passive = PassiveBox.IsChecked == true, hidden = HiddenBox.IsChecked == true;
        var t0 = DateTime.Now;
        try
        {
            var nets = await _radio.Invoke(p => p.WifiScan(passive, hidden)); // між відрізками потоку спектра
            nets.Sort((a, b) => b.Rssi.CompareTo(a.Rssi));
            _nets = nets;
            ShowNets();
            ScanInfo.Text = $"мереж: {nets.Count} · {t0:HH:mm:ss} · {(DateTime.Now - t0).TotalSeconds:0.0} с" + (passive ? " · тихо" : "");
        }
        catch (Exception ex) { ScanInfo.Text = "Не вдалося: " + ex.Message + (ex.Message.Contains("command") ? " — оновіть прошивку (потрібна команда WSCAN)" : ""); }
        finally { _scanning = false; ScanBtn.IsEnabled = true; }
    }

    void ShowNets()
    {
        Func<int, double> util = ch => _model.HasData ? _model.ChannelUtil(ch) : double.NaN;
        var (best, text) = WifiText.Advice(_nets, util);
        AdviceText.Text = _nets.Count > 0 ? text : "Мереж не знайдено.";
        ChanMap.Recommended = _nets.Count > 0 ? best : -1;
        ChanMap.Nets = _nets.ToArray();
        NetList.Children.Clear();
        foreach (var a in _nets)
        {
            var row = new Grid { ColumnDefinitions = new ColumnDefinitions("52,52,*,64,96,80,130"), Margin = new Thickness(0) };
            void Cell(int col, string s, IBrush? fg = null, FontWeight w = FontWeight.Normal)
            {
                var t = new TextBlock { Text = s, FontSize = 12, FontWeight = w, Foreground = fg ?? new SolidColorBrush(Color.FromRgb(201, 211, 234)), VerticalAlignment = Avalonia.Layout.VerticalAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis };
                Grid.SetColumn(t, col); row.Children.Add(t);
            }
            int bars = WifiText.Bars(a.Rssi);
            Cell(0, new string('▮', bars) + new string('▯', 4 - bars), bars >= 3 ? Brushes.LightGreen : bars == 2 ? Brushes.Gold : Brushes.OrangeRed);
            Cell(1, $"{a.Rssi} дБм");
            Cell(2, (a.Bssid == _set.MyBssid ? "★ " : "") + (a.Hidden ? "<прихована>" : a.Ssid), a.Bssid == _set.MyBssid ? new SolidColorBrush(Color.FromRgb(80, 210, 235)) : null, FontWeight.SemiBold);
            Cell(3, $"кан. {a.Channel}" + (a.Second != 0 ? "+" : ""));
            Cell(4, WifiText.Sec(a.Auth), WifiText.SecBad(a.Auth) ? Brushes.OrangeRed : null);
            Cell(5, WifiText.Std(a.Phy));
            Cell(6, a.Bssid, new SolidColorBrush(Color.FromRgb(127, 141, 176)));
            var b = new Border { Child = row, Padding = new Thickness(6, 4), CornerRadius = new CornerRadius(4), Cursor = new Cursor(StandardCursorType.Hand),
                                 Background = new SolidColorBrush(a.Bssid == _selNet ? Color.FromRgb(38, 60, 100) : Color.FromRgb(18, 24, 40)) };
            ToolTip.SetTip(b, a.Second != 0 ? "+ — ширина 40 МГц" : "ширина 20 МГц");
            string id = a.Bssid;
            b.PointerPressed += (_, _) => SelectNet(id);
            NetList.Children.Add(b);
        }
        if (_selNet != null && _nets.Find(n => n.Bssid == _selNet) is { } s) ShowCard(s);
        NetMineBtn.IsEnabled = NetTrackBtn.IsEnabled = _selNet != null && _nets.Exists(n => n.Bssid == _selNet);
        NetMineBtn.Content = _selNet != null && _selNet == _set.MyBssid ? "★ Моя мережа" : "Це моя мережа";
    }

    void SelectNet(string bssid)
    {
        _selNet = bssid;
        ChanMap.Selected = bssid;
        ShowNets();
    }

    void ShowCard(EfirPort.WifiNet a)
    {
        int crowded = _nets.Count(n => n.Rssi >= -80 && Math.Abs(n.CenterMhz - a.CenterMhz) < (n.WidthMhz + a.WidthMhz) / 2.0);
        NetCard.Text = WifiText.Card(a, crowded);
    }

    // ---------- підключення ----------

    void RefreshPorts()
    {
        var sel = PortBox.SelectedItem as string;
        var ports = EfirPort.ListPorts();
        PortBox.ItemsSource = ports;
        if (sel != null && Array.IndexOf(ports, sel) >= 0) PortBox.SelectedItem = sel;
        else if (ports.Length > 0) PortBox.SelectedIndex = 0;
    }

    async Task Connect()
    {
        if (PortBox.SelectedItem is not string port)
        {
            SetStatus("Оберіть порт");
            ShowHint(EfirPort.ListPorts().Length == 0
                ? "Портів не видно. Під'єднайте плату кабелем USB, що передає дані (не лише заряджає), і натисніть ↻. У Windows плата — «USB Serial Device (COMx)», драйвери не потрібні."
                : "Виберіть порт плати в переліку (на Mac — /dev/cu.usbmodem…, у Windows — COMx).");
            return;
        }
        ConnectBtn.IsEnabled = false;
        ShowHint(null);
        SetStatus("Підключення…");
        try
        {
            string cfg = await Task.Run(() => { _port.Open(port); _port.Handshake(); return _port.Cfg(); });
            _orig = EfirPort.ParseKv(cfg);
            _devRestored = false;
            if (_orig.TryGetValue("freq", out var f) && int.TryParse(f, out var fm)) { _radio.CenterMhz = Dsp.LoFor(Math.Clamp(fm, Dsp.MinMhz, Dsp.MaxMhz)); Freq.Mhz = _radio.CenterMhz; }
            if (_orig.TryGetValue("gain", out var g) && int.TryParse(g, out var gv))
            {
                GainAutoBox.IsChecked = gv < 0;
                if (gv >= 0) GainSlider.Value = gv;
            }
            DevInfo.Text = $"{_port.Info}\nчастота приладу {_orig.GetValueOrDefault("freq", "?")} МГц, підсилення {(_orig.GetValueOrDefault("gain", "-1") == "-1" ? "авто" : _orig["gain"])} — повернуться після відключення";
            ConnectBtn.Content = "Відключити";
            RunBtn.IsEnabled = true;
            SetStatus("Підключено до ЕФІР · " + port);
            try // «моя мережа», вибрана на приладі, — і в пульті (якщо в пульті ще не вибрано)
            {
                if (_set.MyBssid == null && await Task.Run(() => _port.MyNet()) is { } mn)
                {
                    _set.MyBssid = mn.bssid; _set.MySsid = mn.ssid; _set.MyChannel = mn.channel; SaveSettings();
                    MyPick(mn.bssid, mn.ssid, mn.channel, quiet: true); FillMyNetBox();
                }
            }
            catch { } // стара прошивка без MYNET
            _devPage = -1;
            ApplyTabMode();
            _radio.Start();
            SetRunning(true);
            OnTab();
        }
        catch (Exception ex)
        {
            _port.Close();
            var (shortText, hint) = Explain(ex);
            SetStatus("Не вдалося: " + shortText);
            ShowHint(hint);
        }
        finally { ConnectBtn.IsEnabled = true; }
    }

    async Task Disconnect()
    {
        ConnectBtn.IsEnabled = false;
        _devTimer?.Stop();
        StopTone();
        await Task.Run(() => { _radio.Stop(); RestoreDevice(); _port.Close(); });
        ConnectBtn.Content = "Підключити";
        ConnectBtn.IsEnabled = true;
        RunBtn.IsEnabled = false;
        RunBtn.Content = "▶ Пуск";
        SetStatus("Не підключено (частоту й підсилення приладу повернено)");
    }

    // Повернути приладу його частоту й підсилення. SET перебудовує й гетеродин — прилад, відпускаючи керування,
    // бере собі саме цю частоту (і ніщо з пульта не лишається в налаштуваннях користувача).
    void RestoreDevice()
    {
        if (_devRestored || !_port.IsOpen || _orig.Count == 0) return;
        try
        {
            _radio.Stop();
            var parts = new List<string>();
            if (_orig.TryGetValue("freq", out var f)) parts.Add("freq=" + f);
            if (_orig.TryGetValue("gain", out var g)) parts.Add("gain=" + g);
            if (_devPage >= 0) { var pg = _orig.GetValueOrDefault("page", "0"); parts.Add("page=" + (pg == "6" || pg == "15" ? "0" : pg)); _devPage = -1; }
            if (parts.Count > 0) LastRestore = _port.Set(string.Join(" ", parts));
            _devRestored = true;
        }
        catch { }
    }
    public string LastRestore { get; private set; } = "";

    void SetRunning(bool run)
    {
        if (!_port.IsOpen) return;
        if (run)
        {
            if (!_radio.Running) _radio.Start();
            _radio.Paused = false;
            _devRestored = false;
            RunBtn.Content = "⏸ Пауза";
        }
        else
        {
            _radio.Paused = true;
            RunBtn.Content = "▶ Пуск";
        }
    }

    // Типові збої підключення — простими словами й що робити.
    static (string, string) Explain(Exception ex)
    {
        string m = ex.Message ?? "";
        if (ex is UnauthorizedAccessException || m.Contains("denied", StringComparison.OrdinalIgnoreCase) ||
            m.Contains("busy", StringComparison.OrdinalIgnoreCase) || m.Contains("in use", StringComparison.OrdinalIgnoreCase))
            return ("порт зайнятий іншою програмою",
                    "Порт уже відкрила інша програма: монітор порту, Arduino IDE, PlatformIO, інша копія пульта чи веб-сторінка в Chrome. Закрийте її й натисніть «Підключити» ще раз.");
        if (ex is System.IO.FileNotFoundException || m.Contains("does not exist", StringComparison.OrdinalIgnoreCase) || m.Contains("not found", StringComparison.OrdinalIgnoreCase))
            return ("порт зник", "Плату від'єднано або вона перезапустилась на іншому порту. Натисніть ↻, виберіть порт знову й підключіться.");
        if (m.Contains("INFO"))
            return ("плата не відповідає",
                    "Порт відкрився, але плата мовчить. Перевірте: кабель має передавати дані (не лише заряджати); спробуйте інший роз'єм USB, " +
                    "краще без розгалужувача; якщо екран плати темний — увімкніть її. Потім «Підключити» ще раз.");
        return (m, "Спробуйте ↻ і «Підключити» ще раз. Якщо повторюється — від'єднайте й знову під'єднайте кабель.");
    }

    void ShowHint(string? text)
    {
        void Set() { HintText.Text = text ?? ""; HintText.IsVisible = !string.IsNullOrEmpty(text); }
        if (Dispatcher.UIThread.CheckAccess()) Set(); else Dispatcher.UIThread.Post(Set);
    }

    void SetStatus(string s)
    {
        if (Dispatcher.UIThread.CheckAccess()) StatusText.Text = s;
        else Dispatcher.UIThread.Post(() => StatusText.Text = s);
    }

    void UpdateInfo()
    {
        if (!_port.IsOpen) { InfoText.Text = "Підключіть плату: зверху виберіть порт і натисніть «Підключити»"; return; }
        if (_radio.Paused) { InfoText.Text = "Пауза — прилад за 5 с знову керує собою сам; «▶ Пуск» — продовжити"; return; }
        var ci = CultureInfo.InvariantCulture;
        string speed = _radio.Mode == RadioMode.Spectrum && _radio.UsingStream
            ? $"потік з плати {_radio.RawFps:0} кадрів/с → екран {_radio.Fps:0}/с · збоїв CRC {_radio.CrcErrors}" + (_radio.ChipGain >= 0 && _radio.GainAuto ? $" · АРП: підсилення {_radio.ChipGain}" : "")
            : $"{_radio.Fps.ToString("0.0", ci)} знімків/с · знімок {_radio.LastCaptureMs:0} мс · збоїв {_port.CapturesFailed}";
        if (_radio.Mode == RadioMode.Listen)
        {
            var d = _radio.Demod;
            string sq = d.SquelchDb > 0 ? (d.Open ? " · шумодав: відкрито" : " · шумодав: тиша") : "";
            LevelText.Text = $"сигнал {d.LevelDb:0} дБFS · шум {d.NoiseDb:0} · над шумом {d.LevelDb - d.NoiseDb:0} дБ{sq}";
            var au = _radio.Audio;
            InfoText.Text = $"Слухати {(_radio.ListenHz / 1e6).ToString("0.000000", ci)} МГц · {_radio.ListenMode} · потік IQ {_radio.IqRate / 1000:0.0} тис. відл./с (пропусків {_radio.IqGaps}, CRC {_radio.CrcErrors})" +
                            (au != null ? $" · звук: у буфері {au.Buffered * 1000 / AudioOut.Rate} мс, недоборів {au.Underruns}" : " · звук вимкнено");
            return;
        }
        int tab = Tabs.SelectedIndex;
        if (tab == TabMy)
        {
            InfoText.Text = _radio.Mode == RadioMode.Track
                ? $"Моя мережа: прилад шукає лише її на каналі {_radio.TrackChannel} (WSCAN) · оновлень {_myRate.ToString("0.0", ci)}/с · пошук {_myMs:0} мс" + (_radio.TrackPassive ? " · тихо (пасивно)" : "")
                : "Моя мережа: виберіть мережу й натисніть «Стежити»";
            return;
        }
        if (tab == TabDec || tab == TabDev)
        {
            InfoText.Text = (tab == TabDec ? "Декодер" : "Розумний дім") + ": рахує сам прилад (його сторінка), пульт раз на 0,7 с читає перелік і малює своє";
            return;
        }
        if (tab == TabCard || tab == TabDevice) { InfoText.Text = tab == TabCard ? "Картка пам'яті приладу" : "Налаштування й стан приладу"; return; }
        if (_radio.Mode == RadioMode.Panorama)
        {
            var d = Pano.Data;
            InfoText.Text = $"Панорама 1840–2720 МГц · {speed} · проходів: {d?.Passes ?? 0} (прохід — 11 вікон по 80 МГц, по 2 знімки)";
            return;
        }
        string s = (tab == TabInterf ? $"Перешкоди: смуга Wi-Fi {_model.Lo:0} МГц ± 40 · кадрів у статистиці {_if.Frames} · " : tab == TabHunt ? "Шукач · " : "") +
                   $"Спектр {_model.Lo:0} МГц · огляд {Dsp.Spans[_radio.SpanIdx].name} · {speed} · шум {_model.Floor:0} дБFS";
        if (_model.Marker is { } mk)
        {
            int bin = (int)Math.Round(_model.BinOfMhz(mk));
            if (bin >= _model.From && bin < _model.To && _model.Cur != null)
                s += $" · маркер {mk.ToString("0.00", ci)} МГц {_model.Cur[bin]:0} дБFS, зайнято {_model.UtilAt(bin):0} % часу";
        }
        InfoText.Text = s;
    }

    // ---------- автоперевірка вікна:  Efir --uitest <порт> <тека> ----------
    public static string? UiTestPort, UiTestDir;
    public static string KeepAwakeState = "";

    void Shot(string name)
    {
        EfirPort.Trace?.Invoke("   [знімок " + name + "]");
        var size = new PixelSize(Math.Max(1, (int)Bounds.Width), Math.Max(1, (int)Bounds.Height));
        using var rtb = new RenderTargetBitmap(size, new Vector(96, 96));
        rtb.Render(this);
        rtb.Save(System.IO.Path.Combine(UiTestDir!, name));
        Console.WriteLine("знімок вікна: " + name);
    }

    // Нові вкладки: «Моя мережа», «Перешкоди», «Шукач», «Декодер», «Розумний дім», «Картка», «Прилад» — лише читання й
    // перегляд: позначок на картку не ставимо, налаштувань приладу не змінюємо (режим декодера потім повертаємо).
    async Task UiTestNewTabs()
    {
        var ci = CultureInfo.InvariantCulture;
        if (_nets.Count > 0)
        {
            var n = _nets[0];
            MyPick(n.Bssid, n.Ssid, n.Channel); FillMyNetBox();
            MyToneBox.IsChecked = true;
            MyTrackBtn.IsChecked = true;
            Tabs.SelectedIndex = TabMy;
            await Task.Delay(8000);
            Console.WriteLine($"моя мережа: {NetLabel(n.Ssid, n.Channel)} · {MyDbm.Text} · {MyQuality.Text} · оновлень {_myRate.ToString("0.0", ci)}/с · пошук {_myMs:0} мс · точок {_myHist.Count} · тон {(_toneOut != null ? _toneOut.ToneHz.ToString("0", ci) + " Гц" : "немає")}");
            MyPlace.Text = "стіл"; MyMark();
            Console.WriteLine("позначка: " + MyMarks.Text);
            Shot("ui-6-mynet.png");
            MyQuietBox.IsChecked = true;
            await Task.Delay(5000);
            Console.WriteLine($"моя мережа тихо: {MyDbm.Text} · оновлень {_myRate.ToString("0.0", ci)}/с · пошук {_myMs:0} мс");
            MyQuietBox.IsChecked = false; MyToneBox.IsChecked = false; MyTrackBtn.IsChecked = false;
        }
        Tabs.SelectedIndex = TabInterf;
        await Task.Delay(9000);
        Console.WriteLine($"перешкоди: {IfStatus.Text} · {IfBt.Text} · кадрів {_if.Frames}, шум {_if.FloorDb:0.0} дБFS");
        foreach (var src in _if.Sources) Console.WriteLine($"   {src.Name} · {src.Lo:0.0}–{src.Hi:0.0} МГц · {src.Row2}");
        if (_if.Sources.Count > 0) SelectIf(0);
        await Task.Delay(300);
        Shot("ui-7-interf.png");
        if (_if.Sources.Count > 0) { var s0 = _if.Sources[0]; HuntOnBand(s0.Lo, s0.Hi, s0.Name); }
        else { Tabs.SelectedIndex = TabHunt; _huntBand = false; ShowHuntTarget(); }
        HuntToneBox.IsChecked = true;
        await Task.Delay(7000);
        Console.WriteLine($"шукач: {HuntTarget.Text} · {HuntLevel.Text} · {HuntTrend.Text} {HuntTrendText.Text} · {(HuntInfo.Text ?? "").Replace('\n', ' ')} · огляд {_model.Lo:0} МГц");
        Shot("ui-8-hunt.png");
        HuntToneBox.IsChecked = false;
        Tabs.SelectedIndex = TabDec;
        await Task.Delay(1500);
        Console.WriteLine("декодер: " + await _radio.Invoke(p => p.Cmd("DEC mode=1")));
        await Task.Delay(5000);
        Console.WriteLine($"декодер (Bluetooth — швидко): {(DecStatus.Text ?? "").Replace('\n', ' ')} · рядків {DecList.Children.Count}");
        if (DecList.Children.Count == 0) { Console.WriteLine("зразкові рядки: " + await _radio.Invoke(p => p.Cmd("DECDEMO"))); await Task.Delay(1500); }
        if (DecList.Children.Count > 0 && ((Border)DecList.Children[0]).Tag is int i0) await ShowDecCard(i0);
        Console.WriteLine("картка рядка: " + (DecCard.Text ?? "").Split('\n')[0]);
        await Task.Delay(800);
        Shot("ui-9-decoder.png");
        Tabs.SelectedIndex = TabDev;
        await Task.Delay(10000);
        Console.WriteLine($"розумний дім: {DevStatus.Text} · {DevSugTitle.Text} · рядків {DevList.Children.Count}");
        Shot("ui-10-smart.png");
        if (DevSugBtn.IsEnabled)
        {
            await DevCmd("follow=-1");
            await Task.Delay(5000);
            Console.WriteLine($"стеження: {DevTrackTitle.Text} · {DevDbm.Text} · {DevVerdict.Text} · {DevTrackInfo.Text}");
            Shot("ui-11-smart-track.png");
            await DevCmd("unfollow");
        }
        Tabs.SelectedIndex = TabCard;
        await Task.Delay(3000);
        Console.WriteLine($"картка: {SdInfo.Text} · файлів у переліку {_sdFiles.Count}");
        var png = _sdFiles.Where(f => f.name.EndsWith(".PNG", StringComparison.OrdinalIgnoreCase) && f.size < 400_000).Select(f => f.name).FirstOrDefault();
        if (png != null && SdFiles.ItemsSource is IEnumerable<ListBoxItem> items && items.FirstOrDefault(x => (string)x.Tag! == png) is { } it)
        {
            SdFiles.SelectedItems!.Clear(); SdFiles.SelectedItems.Add(it);
            await Task.Delay(4000);
            Console.WriteLine($"перегляд {png}: {SdInfo.Text}");
        }
        Shot("ui-12-card.png");
        Tabs.SelectedIndex = TabDevice;
        await Task.Delay(3000);
        Console.WriteLine("прилад: " + (PState.Text ?? "").Replace("\n", " | "));
        Shot("ui-13-device.png");
    }

    async Task RunUiTest()
    {
        var trace = new System.IO.StreamWriter(System.IO.Path.Combine(UiTestDir!, "commands.txt")) { AutoFlush = true };
        EfirPort.Trace = l => { lock (trace) trace.WriteLine($"{l}  [{System.Threading.Thread.CurrentThread.Name ?? System.Environment.CurrentManagedThreadId.ToString()}]"); };
        var uiClock = System.Diagnostics.Stopwatch.StartNew();
        double uiSeen = 0;
        var watchdog = new System.Threading.Thread(() => // чи не стоїть потік вікна
        {
            while (UiTestDir != null)
            {
                double now = uiClock.Elapsed.TotalSeconds;
                Dispatcher.UIThread.Post(() => uiSeen = uiClock.Elapsed.TotalSeconds, DispatcherPriority.Send);
                System.Threading.Thread.Sleep(500);
                if (uiClock.Elapsed.TotalSeconds - uiSeen > 1.5) EfirPort.Trace?.Invoke($"   ! вікно не відповідає {uiClock.Elapsed.TotalSeconds - uiSeen:0.0} с");
            }
        }) { IsBackground = true, Name = "watchdog" };
        watchdog.Start();
        try
        {
            await Task.Delay(800);
            var ports = EfirPort.ListPorts();
            Console.WriteLine("порти: " + string.Join(", ", ports) + " · " + KeepAwakeState);
            if (Array.IndexOf(ports, UiTestPort) < 0) PortBox.ItemsSource = new List<string>(ports) { UiTestPort! };
            PortBox.SelectedItem = UiTestPort;
            await Connect();
            Console.WriteLine("статус: " + StatusText.Text);
            if (!_port.IsOpen) { Console.WriteLine("не підключено; підказка: " + HintText.Text); return; }
            Console.WriteLine("прилад при підключенні: freq=" + _orig.GetValueOrDefault("freq") + " gain=" + _orig.GetValueOrDefault("gain"));
            if (Environment.GetEnvironmentVariable("EFIR_UITEST_QUICK") == "1") // лише нові вкладки (швидка перевірка)
            {
                string od = _orig.GetValueOrDefault("dec", "1");
                Tabs.SelectedIndex = TabNets; await ScanNets();
                await UiTestNewTabs();
                Tabs.SelectedIndex = TabSpec; await Task.Delay(1500);
                Console.WriteLine("декодер користувача: " + await _radio.Invoke(p => p.Cmd($"DEC mode={od}")));
                _devPage = 6;
                await Task.Run(() => { _radio.Stop(); RestoreDevice(); });
                Console.WriteLine("повернення приладу: " + LastRestore);
                await Task.Delay(4500);
                Console.WriteLine("наприкінці: " + await Task.Run(() => _port.Cfg()));
                return;
            }
            await Task.Delay(7000);
            var ci = CultureInfo.InvariantCulture;
            Console.WriteLine($"спектр: потік SPEC {(_radio.UsingStream ? "так" : "ні (знімки)")}, з плати {_radio.RawFps:0} кадрів/с, на екран {_radio.Fps:0}/с, кадрів плати в статистиці {_model.Frames}, збоїв CRC {_radio.CrcErrors}, шум {_model.Floor:0} дБFS, підсилення АРП {_radio.ChipGain}");
            Console.WriteLine("малювання: " + RenderStats.Report());
            int pk = _model.PeakBin();
            if (pk >= 0) { _model.Marker = _model.MhzOfBin(pk); Spec.InvalidateVisual(); Wf.InvalidateVisual(); Util.InvalidateVisual(); }
            await Task.Delay(400);
            Shot("ui-1-spectrum.png");
            TuneTo(2437); // «Wi-Fi 6»
            await Task.Delay(6000);
            Console.WriteLine($"Wi-Fi 6: огляд {_model.Lo:0} МГц, кадрів {_model.Frames}; канали 1/6/11: {_model.ChannelUtil(1):0}% / {_model.ChannelUtil(6):0}% / {_model.ChannelUtil(11):0}%");
            Shot("ui-2-wifi6.png");
            SetSpan(1); // 40 МГц
            await Task.Delay(3000);
            Shot("ui-3-span40.png");
            SetSpan(0);
            TuneTo(2442);
            await Task.Delay(3000);
            AudioBtn.IsChecked = false; // спершу без звуку, далі — майже беззвучний вихід для перевірки
            Tabs.SelectedIndex = 2; // Слухати
            SetAudio(false);
            var quiet = await Task.Run(() => { var q = AudioOut.Create(); q.Volume = 0.01f; return q.Start() ? q : null; }); // майже беззвучно
            if (quiet != null) _radio.Audio = quiet;
            SetMode(DemodMode.USB); ListenTo(2447999000);
            await Task.Delay(4000);
            Console.WriteLine($"слухати USB 2447,999 (несуча 2448,000 → тон 1 кГц): тон {_radio.AudioToneHz:0} Гц, сигнал {_radio.Demod.LevelDb:0} дБFS, шум {_radio.Demod.NoiseDb:0}, потік {_radio.IqRate:0} відл./с, пропусків {_radio.IqGaps}, CRC {_radio.CrcErrors}");
            var au0 = _radio.Audio;
            Console.WriteLine(au0 != null ? $"звук: віддано {au0.Played} відл. ({au0.Played / (double)AudioOut.Rate:0.0} с), у буфері {au0.Buffered} відл., недоборів {au0.Underruns}" : "звук: не запустився");
            Shot("ui-5-listen-usb.png");
            SetMode(DemodMode.LSB);
            await Task.Delay(3000);
            Console.WriteLine($"слухати LSB 2447,999 (несуча вище — у LSB її бути не повинно): тон {_radio.AudioToneHz:0} Гц, сигнал {_radio.Demod.LevelDb:0} дБFS");
            SetMode(DemodMode.NFM); ListenTo(2441000000);
            await Task.Delay(2500);
            Console.WriteLine($"слухати NFM 2441,000: потік {_radio.IqRate:0} відл./с, пропусків {_radio.IqGaps}; малювання: {RenderStats.Report()}");
            SetAudio(false); AudioBtn.IsChecked = true;
            Tabs.SelectedIndex = 3; // Мережі Wi-Fi
            await ScanNets();
            if (_nets.Count > 0) SelectNet(_nets[0].Bssid);
            await Task.Delay(800);
            Console.WriteLine($"мережі: {ScanInfo.Text}; {AdviceText.Text}");
            foreach (var n in _nets.Take(5)) Console.WriteLine($"   {(n.Hidden ? "<прихована>" : n.Ssid)} · кан. {n.Channel}{(n.Second != 0 ? "+" : "")} · {n.Rssi} дБм · {WifiText.Sec(n.Auth)} · {WifiText.Std(n.Phy)}");
            Shot("ui-5-wifi.png");
            string origDec = _orig.GetValueOrDefault("dec", "1");
            await UiTestNewTabs();
            Tabs.SelectedIndex = 1; // Панорама
            await Task.Delay(16000);
            Console.WriteLine($"панорама: проходів {Pano.Data?.Passes ?? 0}, {_radio.Fps.ToString("0.0", ci)} знімків/с, збоїв {_port.CapturesFailed}");
            Console.WriteLine("малювання: " + RenderStats.Report());
            if (Pano.Data is { } pd) // одиночні «голки» зайнятості — кандидати у власні завади плати
            {
                var needles = new List<string>();
                double P(int c) => c >= 0 && c < PanoData.Cols && pd.OccN[c] > 0 ? 100.0 * pd.Occ[c] / pd.OccN[c] : 0;
                for (int c = 0; c < PanoData.Cols && needles.Count < 24; c++)
                    if (P(c) >= 80 && P(c - 3) < 30 && P(c + 3) < 30 && P(c - 4) < 30 && P(c + 4) < 30)
                        needles.Add($"{PanoData.ColMhzAt(c).ToString("0.00", ci)}({P(c):0}%)");
                Console.WriteLine("одиночні голки ≥80 %: " + (needles.Count > 0 ? string.Join(" ", needles) : "немає"));
            }
            Shot("ui-4-panorama.png");
            Tabs.SelectedIndex = 0;
            await Task.Delay(500);
            // режим декодера користувача (прилад зберігає його сам, коли змінюють) — повернути; сторінку — головну
            Console.WriteLine("декодер користувача: " + await _radio.Invoke(p => p.Cmd($"DEC mode={origDec}")));
            _devPage = 6;
            await Task.Run(() => { _radio.Stop(); RestoreDevice(); });
            Console.WriteLine("повернення приладу: " + LastRestore);
            await Task.Delay(4500); // прилад зберігає налаштування за 3 с
            Console.WriteLine("наприкінці: " + await Task.Run(() => _port.Cfg()));
        }
        catch (Exception ex) { Console.WriteLine("ПОМИЛКА UI: " + ex); }
        finally { _radio.Stop(); _port.Close(); Close(); }
    }
}
