// Вкладка «Моя мережа»: сила сигналу однієї мережі Wi-Fi наживо — щоб знайти «мертві зони» й місце для роутера.
// Прилад раз у раз шукає лише цю мережу на її каналі (WSCAN C… B… D30 — ~9 відповідей за секунду; «тихо» — пасивно,
// лише маяки, ~5/с); не почули 6 разів поспіль — один пошук по всіх каналах (роутер міг змінити канал).
// «Моя мережа» спільна з приладом (MYNET): там вона підсвічується на сторінках Wi-Fi.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Threading.Tasks;
using Avalonia.Controls;
using Avalonia.Media;
using Avalonia.Threading;

namespace Efir;

public partial class MainWindow
{
    const int TabSpec = 0, TabPano = 1, TabListen = 2, TabNets = 3, TabMy = 4, TabInterf = 5, TabHunt = 6, TabDec = 7, TabDev = 8, TabCard = 9, TabDevice = 10;

    readonly AppSettings _set = AppSettings.Load();
    (string bssid, string ssid, int ch)? _myTarget;         // за чим стежимо зараз
    readonly List<(DateTime t, float v)> _myHist = new();   // для середнього й позначок
    float _myBest = float.NaN, _myWorst = float.NaN;
    DateTime _myHeard = DateTime.MinValue, _myStart = DateTime.Now;
    int _myUpdates; double _myMs; DateTime _myRateT = DateTime.Now; double _myRate;
    readonly List<(string place, float avg)> _myMarks = new();
    bool _mySync;
    AudioOut? _toneOut;

    void InitMyNet()
    {
        MyGraph.WindowSec = 120;
        MyNetBox.SelectionChanged += (_, _) => { if (!_mySync && MyNetBox.SelectedItem is ComboBoxItem { Tag: EfirPort.WifiNet n }) MyPick(n.Bssid, n.Ssid, n.Channel); };
        MyScanBtn.Click += async (_, _) => { await ScanNets(); FillMyNetBox(); };
        MyTrackBtn.IsCheckedChanged += (_, _) => { MyTrackBtn.Content = MyTrackBtn.IsChecked == true ? "⏸ Зупинити" : "▶ Стежити"; ApplyTabMode(); };
        MyToneBox.IsChecked = _set.ToneOn;
        MyToneBox.IsCheckedChanged += (_, _) => { _set.ToneOn = MyToneBox.IsChecked == true; SaveSettings(); UpdateTone(); };
        MyQuietBox.IsChecked = _set.TrackPassive;
        _radio.TrackPassive = _set.TrackPassive;
        MyQuietBox.IsCheckedChanged += (_, _) => { _radio.TrackPassive = _set.TrackPassive = MyQuietBox.IsChecked == true; SaveSettings(); };
        MyResetBtn.Click += (_, _) => MyReset();
        MyMarkBtn.Click += (_, _) => MyMark();
        _radio.Tracked += (n, ms, full) => Dispatcher.UIThread.Post(() => OnTracked(n, ms, full));
        NetMineBtn.Click += async (_, _) => await MakeMine();
        NetTrackBtn.Click += (_, _) =>
        {
            if (_selNet == null || _nets.Find(x => x.Bssid == _selNet) is not { } n) return;
            MyPick(n.Bssid, n.Ssid, n.Channel);
            FillMyNetBox();
            MyTrackBtn.IsChecked = true;
            Tabs.SelectedIndex = TabMy;
        };
        if (_set.MyBssid != null) MyPick(_set.MyBssid, _set.MySsid ?? "", _set.MyChannel, quiet: true);
        FillMyNetBox();
    }

    void SaveSettings() { if (UiTestPort == null) _set.Save(); } // автоперевірка не чіпає налаштувань користувача

    static string NetLabel(string ssid, int ch, int? rssi = null) =>
        $"{(ssid.Length > 0 ? ssid : "<прихована>")} · канал {ch}" + (rssi is { } r ? $" · {r} дБм" : "");

    void FillMyNetBox()
    {
        _mySync = true;
        var items = new List<ComboBoxItem>();
        var seen = new HashSet<string>();
        foreach (var n in _nets)
        {
            bool mine = n.Bssid == _set.MyBssid;
            items.Add(new ComboBoxItem { Content = (mine ? "★ " : "") + NetLabel(n.Ssid, n.Channel, n.Rssi), Tag = n });
            seen.Add(n.Bssid);
        }
        if (_myTarget is { } t && !seen.Contains(t.bssid))
            items.Insert(0, new ComboBoxItem { Content = (t.bssid == _set.MyBssid ? "★ " : "") + NetLabel(t.ssid, t.ch), Tag = new EfirPort.WifiNet(t.bssid, t.ssid, t.ch, 0, -100, 3, 4, false) });
        MyNetBox.ItemsSource = items;
        MyNetBox.SelectedItem = items.FirstOrDefault(i => i.Tag is EfirPort.WifiNet w && _myTarget is { } tt && w.Bssid == tt.bssid);
        _mySync = false;
    }

    void MyPick(string bssid, string ssid, int ch, bool quiet = false)
    {
        bool changed = _myTarget?.bssid != bssid;
        _myTarget = (bssid.ToUpperInvariant(), ssid, ch);
        _radio.TrackChannel = ch;
        _radio.TrackHidden = ssid.Length == 0;
        _radio.TrackBssid = _myTarget.Value.bssid;
        if (changed) MyReset();
        MyQuality.Text = MyTrackBtn.IsChecked == true ? "шукаю…" : "натисніть «Стежити»";
        if (!quiet) ApplyTabMode();
    }

    void MyReset()
    {
        _myHist.Clear(); _myMarks.Clear(); MyGraph.Clear(); MyMarks.Text = "";
        _myBest = _myWorst = float.NaN; _myHeard = DateTime.MinValue; _myStart = DateTime.Now;
        MyDbm.Text = "—"; MyBar.Set(float.NaN, float.NaN); MyVerdict.Text = ""; MyStats.Text = "";
    }

    async Task MakeMine()
    {
        if (_selNet == null || _nets.Find(x => x.Bssid == _selNet) is not { } n) return;
        _set.MyBssid = n.Bssid; _set.MySsid = n.Ssid; _set.MyChannel = n.Channel; SaveSettings();
        try { if (_port.IsOpen && UiTestPort == null) await _radio.Invoke(p => { p.SetMyNet(n.Bssid, n.Channel, n.Ssid); return 0; }); }
        catch (Exception ex) { SetStatus("Прилад не запам'ятав мережу: " + ex.Message); }
        ShowNets(); FillMyNetBox();
        SetStatus($"«{(n.Hidden ? "<прихована>" : n.Ssid)}» — ваша мережа (запам'ятали пульт і прилад)");
    }

    static string Verdict(int r) => r >= -55 ? "Відмінно: найвища швидкість, відео й дзвінки без проблем"
        : r >= -67 ? "Добре: усе працює, включно з відеодзвінками"
        : r >= -78 ? "Слабко: сайти відкриваються, відео може зависати"
        : r >= -88 ? "Дуже слабко: зв'язок рветься — перенесіть роутер ближче чи вище або поставте підсилювач"
        : "На межі: майже не працює";
    static IBrush QualityBrush(int r) => new SolidColorBrush(r >= -67 ? Color.FromRgb(60, 255, 120) : r >= -78 ? Color.FromRgb(255, 210, 0) : Color.FromRgb(255, 70, 60));

    void OnTracked(EfirPort.WifiNet? n, double ms, bool full)
    {
        if (_myTarget is not { } t) return;
        var now = DateTime.Now;
        _myUpdates++; _myMs = _myMs <= 0 ? ms : _myMs * 0.8 + ms * 0.2;
        if ((now - _myRateT).TotalSeconds >= 2) { _myRate = _myUpdates / (now - _myRateT).TotalSeconds; _myUpdates = 0; _myRateT = now; }
        if (n != null)
        {
            int r = n.Rssi;
            _myHeard = now;
            _myHist.Add((now, r));
            _myHist.RemoveAll(h => (now - h.t).TotalSeconds > 300);
            if (float.IsNaN(_myBest) || r > _myBest) _myBest = r;
            if (float.IsNaN(_myWorst) || r < _myWorst) _myWorst = r;
            if (n.Channel != t.ch)
            {
                _myTarget = (t.bssid, n.Ssid.Length > 0 ? n.Ssid : t.ssid, n.Channel);
                if (t.bssid == _set.MyBssid) { _set.MyChannel = n.Channel; SaveSettings(); }
            }
            MyGraph.Add(r);
            MyDbm.Text = $"{r} дБм";
            MyQuality.Text = WifiText.Quality(r);
            MyQuality.Foreground = QualityBrush(r);
            MyVerdict.Text = Verdict(r);
            MyBar.Set(r, _myBest);
        }
        else
        {
            MyGraph.Add(float.NaN);
            double gone = (now - _myHeard).TotalSeconds;
            if (_myHeard == DateTime.MinValue) MyQuality.Text = full ? "шукаю на всіх каналах…" : "шукаю…";
            else if (gone >= 3) { MyQuality.Text = $"не чути {gone:0} с"; MyQuality.Foreground = new SolidColorBrush(Color.FromRgb(120, 160, 255)); MyVerdict.Text = full ? "шукаю на всіх каналах (роутер міг змінити канал)…" : "мережу зараз не чути — можливо, тут вона не дістає"; }
        }
        var recent = _myHist.Where(h => (now - h.t).TotalSeconds <= 10).Select(h => h.v).ToList();
        string avg = recent.Count > 0 ? $"{recent.Average():0}" : "—";
        var ci = CultureInfo.InvariantCulture;
        MyStats.Text = $"{NetLabel(_myTarget.Value.ssid, _myTarget.Value.ch)}\n" +
                       $"найкраще {(_myBest is var b && !float.IsNaN(b) ? b.ToString("0", ci) : "—")} · найгірше {(_myWorst is var w && !float.IsNaN(w) ? w.ToString("0", ci) : "—")} · середнє за 10 с {avg} дБм\n" +
                       $"оновлень {_myRate.ToString("0.0", ci)}/с · пошук {_myMs:0} мс" + (_radio.TrackPassive ? " · тихо" : "");
        UpdateTone();
    }

    void MyMark()
    {
        var now = DateTime.Now;
        var recent = _myHist.Where(h => (now - h.t).TotalSeconds <= 5).Select(h => h.v).ToList();
        if (recent.Count == 0) { SetStatus("Позначка: за останні 5 с мережу не чули"); return; }
        string place = string.IsNullOrWhiteSpace(MyPlace.Text) ? $"точка {_myMarks.Count + 1}" : MyPlace.Text!.Trim();
        float a = recent.Average();
        _myMarks.Add((place, a));
        MyGraph.Mark(place);
        MyMarks.Text = string.Join(" · ", _myMarks.Select(m => $"{m.place}: {m.avg:0} дБм ({WifiText.Quality((int)Math.Round(m.avg))})"));
        MyPlace.Text = "";
    }

    // Тон на комп'ютері для «Моєї мережі» й «Шукача»: q — 0…1 (сила), NaN — тиша.
    bool _toneStarting;
    void SetTone(float q)
    {
        bool want = !float.IsNaN(q);
        if (want && _toneOut == null && !_toneStarting) // звукову карту відкриваємо у фоні (перший запуск — до кількох секунд)
        {
            _toneStarting = true;
            float vol = UiTestPort != null ? 0.01f : 0.5f; // автоперевірка — майже беззвучно
            System.Threading.Tasks.Task.Run(() => { var a = AudioOut.Create(); a.Volume = vol; return a.Start() ? a : null; })
                .ContinueWith(t => Dispatcher.UIThread.Post(() =>
                {
                    _toneStarting = false;
                    if (t.IsCompletedSuccessfully && t.Result is { } a) { _toneOut = a; UpdateTone(); }
                }));
        }
        if (_toneOut == null) return;
        if (!want) { _toneOut.ToneHz = 0; return; }
        q = Math.Clamp(q, 0f, 1f);
        _toneOut.BeepsPerSec = 1.2f + q * 7f;
        _toneOut.ToneHz = 320 + q * 1100;
    }

    void StopTone() { if (_toneOut != null) { var a = _toneOut; _toneOut = null; a.ToneHz = 0; System.Threading.Tasks.Task.Run(a.Stop); } }

    void UpdateTone()
    {
        int t = Tabs.SelectedIndex;
        if (t == TabMy && MyToneBox.IsChecked == true && MyTrackBtn.IsChecked == true)
        {
            bool fresh = (DateTime.Now - _myHeard).TotalSeconds < 1.5 && _myHist.Count > 0;
            SetTone(fresh ? (_myHist[^1].v + 95) / 60f : float.NaN);
        }
        else if (t == TabHunt && HuntToneBox.IsChecked == true && !float.IsNaN(_huntNow)) SetTone(_huntNow / 45f);
        else if (_toneOut != null) { if (t == TabMy || t == TabHunt) SetTone(float.NaN); else StopTone(); }
    }
}
