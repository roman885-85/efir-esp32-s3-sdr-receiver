// Radio — приймання на окремому потоці. Єдиний користувач порту під час роботи: команди від вікна (сканування мереж,
// налаштування приладу) стають у чергу й виконуються між відрізками потоку.
//   Спектр:   безперервний потік SPEC — БПФ рахує плата (80 MS/s: ~430 кадрів/с), пульт зводить кадри в оновлення екрана
//             50 разів на секунду: середнє (у потужності), максимум, завантаженість (частка кадрів, де бін на 8 дБ вище
//             шуму кадру; шум — 20-й перцентиль за гістограмою кодів). Без SPEC (стара прошивка) — знімки CAP16.
//   Панорама: увесь діапазон 1840–2720 МГц вікнами по 80 МГц (як pano.c на приладі): два знімки на вікно з гетеродином
//             на −10 і +10 МГц від центру; рівень — менше з двох піків стовпця; зайнятість — кожен знімок окремо, без
//             ±1,6 МГц біля гетеродина й дзеркальних відгуків; шум — 20-й перцентиль стовпців знімка; поріг +8 дБ.
using System;
using System.Collections.Concurrent;
using System.Diagnostics;
using System.Threading;
using System.Threading.Tasks;

namespace Efir;

public enum RadioMode { Spectrum, Panorama, Listen, Idle, Track }

// Кадр для екрана (зведений із кадрів плати за ~20 мс).
public sealed class SpecFrame
{
    public double Lo, Msps;
    public int Nfft;
    public float[] Db = Array.Empty<float>();   // середнє за кадр екрана, дБFS, у порядку частоти
    public float[]? MaxDb;                       // максимум за кадр екрана
    public int[]? Occ;                           // скільки кадрів плати бін був на 8 дБ вище шуму
    public int Frames = 1;                       // кадрів плати в цьому кадрі екрана
    public int Gain = -1;                        // підсилення АРП, яке звітує плата
    public bool Stream;
}

public sealed class PanoData
{
    public const double ColMhz = 0.25;
    public static readonly int Cols = (int)((Dsp.MaxMhz - Dsp.MinMhz) / ColMhz);
    public readonly float[] Cur = new float[Cols], Max = new float[Cols];
    public readonly int[] Occ = new int[Cols], OccN = new int[Cols];
    public readonly float[] Floors = new float[Windows];
    public int Passes, Window;
    public const int Windows = (Dsp.MaxMhz - Dsp.MinMhz) / 80;
    public PanoData() { Reset(); }
    public void Reset()
    {
        for (int i = 0; i < Cols; i++) { Cur[i] = float.NaN; Max[i] = float.NaN; Occ[i] = 0; OccN[i] = 0; }
        for (int w = 0; w < Windows; w++) Floors[w] = float.NaN;
        Passes = 0; Window = 0;
    }
    public PanoData Clone()
    {
        var c = new PanoData();
        Array.Copy(Cur, c.Cur, Cols); Array.Copy(Max, c.Max, Cols); Array.Copy(Occ, c.Occ, Cols); Array.Copy(OccN, c.OccN, Cols);
        Array.Copy(Floors, c.Floors, Windows);
        c.Passes = Passes; c.Window = Window;
        return c;
    }
    public static double ColMhzAt(int x) => Dsp.MinMhz + (x + 0.5) * ColMhz;
    // Власні завади плати на Панорамі прибираємо ширше (як pano.c): ±3,5 МГц навколо кратних 40 («спідниці» +30 дБ),
    // ±2 МГц навколо непарних кратних 48, ±0,6 МГц навколо парних кратних 48 (вужчі; видно лише на стовпцях 0,25 МГц).
    public static bool Excluded(double mhz)
    {
        double v = mhz / 40.0, u = mhz / 48.0;
        long k = (long)Math.Round(u);
        double d48 = Math.Abs(u - k) * 48.0;
        return Math.Abs(v - Math.Round(v)) * 40.0 < 3.5 || ((k & 1) == 1 ? d48 < 2.0 : d48 < 0.6);
    }
}

// Розбір потоку IQS: «IQS1» + заголовок 24 Б + відліки (8 біт — I,Q по байту; 16 — по два, молодший перший) + CRC32.
public sealed class IqsParser
{
    byte[] _buf = new byte[1 << 17];
    int _count;
    public int CrcErrors, Gaps;
    public void Feed(byte[] data, int n, Action<byte[], int, int, int> onFrame) // (буфер, зсув відліків, пар, біт)
    {
        if (_count + n > _buf.Length) Array.Resize(ref _buf, Math.Max(_buf.Length * 2, _count + n));
        Buffer.BlockCopy(data, 0, _buf, _count, n);
        _count += n;
        int at = 0;
        while (_count - at >= 28)
        {
            if (_buf[at] != 0x49 || _buf[at + 1] != 0x51 || _buf[at + 2] != 0x53 || _buf[at + 3] != 0x31) { at++; continue; }
            int pairs = BitConverter.ToUInt16(_buf, at + 16), bits = _buf[at + 18], per = bits == 16 ? 4 : bits == 8 ? 2 : 1;
            int len = 24 + pairs * per + 4;
            if (pairs == 0 || pairs * per > 1024 || (bits != 8 && bits != 16)) { at++; continue; }
            if (_count - at < len) break;
            if (SpecParserCrc.Crc(_buf, at, len - 4) != BitConverter.ToUInt32(_buf, at + len - 4)) { CrcErrors++; at++; continue; }
            if ((_buf[at + 19] & 3) != 0) Gaps++;
            onFrame(_buf, at + 24, pairs, bits);
            at += len;
        }
        if (at > 0) { Buffer.BlockCopy(_buf, at, _buf, 0, _count - at); _count -= at; }
    }
}

static class SpecParserCrc
{
    static readonly uint[] T = MakeT();
    static uint[] MakeT()
    {
        var t = new uint[256];
        for (uint i = 0; i < 256; i++) { uint c = i; for (int k = 0; k < 8; k++) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1; t[i] = c; }
        return t;
    }
    public static uint Crc(byte[] b, int off, int len)
    {
        uint c = 0xFFFFFFFFu;
        for (int i = off; i < off + len; i++) c = T[(c ^ b[i]) & 0xFF] ^ (c >> 8);
        return c ^ 0xFFFFFFFFu;
    }
}

// Розбір потоку SPEC: «SPC1» + заголовок 28 Б + nfft кодів + CRC32 (як SpectrumDecoder у веб-інтерфейсі).
public sealed class SpecParser
{
    readonly int _n, _len;
    byte[] _buf = new byte[1 << 17];
    int _count;
    public int CrcErrors;
    public SpecParser(int nfft) { _n = nfft; _len = 28 + nfft + 4; }

    public void Feed(byte[] data, int n, Action<byte[], int> onFrame) // onFrame(буфер, зсув кадру)
    {
        if (_count + n > _buf.Length) Array.Resize(ref _buf, Math.Max(_buf.Length * 2, _count + n));
        Buffer.BlockCopy(data, 0, _buf, _count, n);
        _count += n;
        int at = 0;
        int log2 = System.Numerics.BitOperations.Log2((uint)_n);
        while (_count - at >= _len)
        {
            if (_buf[at] != 0x53 || _buf[at + 1] != 0x50 || _buf[at + 2] != 0x43 || _buf[at + 3] != 0x31) { at++; continue; }
            if (_buf[at + 26] != log2 || _buf[at + 27] != 2 || Crc(_buf, at, _len - 4) != BitConverter.ToUInt32(_buf, at + _len - 4))
            { CrcErrors++; at++; continue; }
            onFrame(_buf, at);
            at += _len;
        }
        if (at > 0) { Buffer.BlockCopy(_buf, at, _buf, 0, _count - at); _count -= at; }
    }

    static readonly uint[] T = MakeT();
    static uint[] MakeT()
    {
        var t = new uint[256];
        for (uint i = 0; i < 256; i++) { uint c = i; for (int k = 0; k < 8; k++) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1; t[i] = c; }
        return t;
    }
    static uint Crc(byte[] b, int off, int len)
    {
        uint c = 0xFFFFFFFFu;
        for (int i = off; i < off + len; i++) c = T[(c ^ b[i]) & 0xFF] ^ (c >> 8);
        return c ^ 0xFFFFFFFFu;
    }
}

public sealed class Radio
{
    readonly EfirPort _port;
    Thread? _thr;
    volatile bool _stop;

    public volatile int CenterMhz = 2441;   // гетеродин огляду «Спектр» (уже за правилом LoFor)
    public volatile int SpanIdx;            // Dsp.Spans
    public volatile bool GainAuto = true;
    public volatile int GainCode = 40;
    public volatile bool Paused;
    public volatile bool ResetPano;
    volatile RadioMode _mode = RadioMode.Spectrum;
    public RadioMode Mode { get => _mode; set => _mode = value; }
    public const int Nfft = 1024;
    public const int Samples = 16380;

    public event Action<SpecFrame>? Spectrum;
    public event Action<SpecFrame>? ListenSpectrum;   // вузький спектр навколо частоти прослуховування (FFT потоку IQ)

    // ---- прослуховування ----
    long _listenHz = 2441000000L;
    public long ListenHz { get => Interlocked.Read(ref _listenHz); set => Interlocked.Exchange(ref _listenHz, value); } // Гц; у межах ±0,35 смуги — без перезапуску потоку
    volatile DemodMode _listenMode = DemodMode.NFM;
    public DemodMode ListenMode { get => _listenMode; set => _listenMode = value; }
    public readonly Demodulator Demod = new();
    public AudioOut? Audio;                                   // null — звук не грає (лише картинка)
    public double IqRate { get; private set; }               // відліків/с, що реально приходять
    public int IqGaps { get; private set; }
    public float AudioToneHz { get; private set; }           // для самоперевірки: частота тону звуку (перетини нуля)
    int _fofs;
    public event Action<PanoData>? Panorama;

    // ---- «Моя мережа»: повторний пошук однієї мережі за адресою на її каналі (WSCAN C… B… D30: ~9 відповідей/с) ----
    volatile string? _trackBssid;
    public string? TrackBssid { get => _trackBssid; set { _trackBssid = value; _trackMiss = 0; } }
    public volatile int TrackChannel;
    public volatile bool TrackPassive, TrackHidden;
    public event Action<EfirPort.WifiNet?, double, bool>? Tracked; // мережа (null — цього разу не почули), час відповіді мс, пошук по всіх каналах
    int _trackMiss;
    public event Action<string>? Error;

    public double Fps { get; private set; }       // кадрів екрана (чи знімків панорами) на секунду
    public double RawFps { get; private set; }    // кадрів спектра від плати на секунду
    public double LastCaptureMs { get; private set; }
    public bool UsingStream { get; private set; }
    public int CrcErrors { get; private set; }
    public int ChipGain { get; private set; } = -1;

    int _lo = -1;
    bool? _gainAutoSet;
    int _gainCodeSet = -1;
    bool? _specOk;
    readonly PanoData _pano = new();
    readonly Stopwatch _sw = Stopwatch.StartNew();
    readonly ConcurrentQueue<(Func<EfirPort, object?> fn, TaskCompletionSource<object?> done)> _cmds = new();

    public Radio(EfirPort port) { _port = port; }

    public void Start()
    {
        Stop();
        _stop = false; _lo = -1; _gainAutoSet = null; _gainCodeSet = -1;
        _thr = new Thread(Loop) { IsBackground = true, Name = "radio" };
        _thr.Start();
    }

    public void Stop()
    {
        _stop = true;
        _thr?.Join(5000);
        _thr = null;
        try { if (_port.Streaming) _port.StopStream("SPECEND"); } catch { }
    }

    public bool Running => _thr != null && !_stop;

    // Команда до плати від вікна: виконується потоком приймання між відрізками потоку (або одразу, якщо він не йде).
    public Task<T> Invoke<T>(Func<EfirPort, T> fn)
    {
        if (!Running) return Task.Run(() => fn(_port));
        var tcs = new TaskCompletionSource<object?>(TaskCreationOptions.RunContinuationsAsynchronously);
        _cmds.Enqueue((p => fn(p), tcs));
        return tcs.Task.ContinueWith(t => (T)t.Result!, TaskContinuationOptions.ExecuteSynchronously);
    }

    void RunCommands()
    {
        while (_cmds.TryDequeue(out var c))
        {
            double t0 = _sw.Elapsed.TotalMilliseconds;
            try { c.done.SetResult(c.fn(_port)); }
            catch (Exception e) { c.done.SetException(e); EfirPort.Trace?.Invoke($"   ! {e.GetType().Name}: {e.Message}"); }
            double dt = _sw.Elapsed.TotalMilliseconds - t0;
            if (dt > 1500) EfirPort.Trace?.Invoke($"   ! команда йшла {dt:0} мс");
            _lo = -1; // після сканування мереж приймач перебудовано — частоту задати знову
        }
    }

    void Loop()
    {
        while (!_stop)
        {
            try
            {
                RunCommands();
                if (Paused || !_port.IsOpen || Mode == RadioMode.Idle) { Thread.Sleep(30); continue; }
                if (GainAuto != _gainAutoSet || (!GainAuto && GainCode != _gainCodeSet))
                {
                    _port.SetGain(GainAuto, GainCode);
                    _gainAutoSet = GainAuto; _gainCodeSet = GainCode;
                }
                if (Mode == RadioMode.Track) { StepTrack(); continue; }
                if (Mode == RadioMode.Spectrum)
                {
                    if (_fofs != 0) { _port.SetFofs(0); _fofs = 0; _lo = -1; }
                    if (_specOk != false) StreamSpectrum(); else StepSpectrumBurst();
                }
                else if (Mode == RadioMode.Listen) StreamListen();
                else
                {
                    if (_fofs != 0) { _port.SetFofs(0); _fofs = 0; _lo = -1; }
                    StepPanorama();
                }
            }
            catch (Exception e)
            {
                if (_stop) break;
                try { if (_port.Streaming) _port.StopStream("SPECEND"); } catch { }
                Error?.Invoke(e.Message);
                _lo = -1;
                Thread.Sleep(400);
            }
        }
        try { if (_port.Streaming) _port.StopStream("SPECEND"); } catch { }
        RunCommands();
    }

    void Tune(int lo)
    {
        if (lo == _lo) return;
        _port.Tune(lo);
        _lo = lo;
    }

    // Профілі SPEC плати (SPECINFO, два ядра): дільник → крок і кадрів за кадр.
    static (int stride, int upf) Profile(int divider) => divider switch { 0 => (14, 16), 1 => (5, 9), _ => (2, 4) };

    static readonly double[] PowLut = MakePow();
    static double[] MakePow() { var t = new double[256]; for (int c = 0; c < 256; c++) t[c] = Math.Pow(10, (c / 2.0 - 84.3) / 10); return t; }

    void StreamSpectrum()
    {
        int lo = CenterMhz, spanIdx = SpanIdx;
        bool gAuto = GainAuto; int gCode = GainCode;
        var sp = Dsp.Spans[Math.Clamp(spanIdx, 0, Dsp.Spans.Length - 1)];
        Tune(lo);
        var (stride, upf) = Profile(sp.divider);
        try { _port.StartSpec(sp.divider, Nfft, stride, upf); _specOk = true; }
        catch (Exception) when (_specOk == null) { _specOk = false; return; } // прошивка без SPEC — знімки
        UsingStream = true;
        int n = Nfft, half = n / 2, from = (int)(n * (1 - Dsp.Usable) / 2), to = n - from;
        var map = new int[n];                 // бін екрана j ← бін плати (n/2 − j) mod n (спряження, як у веб-інтерфейсі)
        for (int j = 0; j < n; j++) map[j] = (half - j + n) % n;
        var parser = new SpecParser(n);
        var buf = new byte[65536];
        var acc = new double[n];
        var mx = new byte[n];
        var occ = new int[n];
        var codes = new byte[n];
        var hist = new int[256];
        int frames = 0, rawCount = 0, gain = -1;
        double tPost = _sw.Elapsed.TotalSeconds, tRaw = tPost;
        void OnFrame(byte[] b, int off)
        {
            gain = b[off + 23];
            for (int j = 0; j < n; j++) codes[j] = b[off + 28 + map[j]];
            // постійна складова й витік гетеродина в центрі (±1 бін) — середнім із сусідів, як «fill» у веб-інтерфейсі
            double m = (PowLut[codes[half - 2]] + PowLut[codes[half + 2]]) / 2;
            byte mc = (byte)Math.Clamp(Math.Round((10 * Math.Log10(m) + 84.3) * 2), 0, 255);
            codes[half - 1] = codes[half] = codes[half + 1] = mc;
            Array.Clear(hist);
            for (int j = from; j < to; j++) hist[codes[j]]++;
            int need = (to - from) / 5, cum = 0, floorCode = 0;
            for (int c = 0; c < 256; c++) { cum += hist[c]; if (cum >= need) { floorCode = c; break; } }
            int thr = floorCode + 16; // +8 дБ (крок коду — 0,5 дБ)
            for (int j = 0; j < n; j++)
            {
                byte c = codes[j];
                acc[j] += PowLut[c];
                if (c > mx[j]) mx[j] = c;
                if (c > thr) occ[j]++;
            }
            frames++; rawCount++;
        }
        try
        {
            while (!_stop && !Paused && Mode == RadioMode.Spectrum && CenterMhz == lo && SpanIdx == spanIdx
                   && GainAuto == gAuto && GainCode == gCode && _cmds.IsEmpty)
            {
                int got = _port.ReadStream(buf, 15);
                if (got > 0) parser.Feed(buf, got, OnFrame);
                double t = _sw.Elapsed.TotalSeconds;
                if (frames > 0 && t - tPost >= 0.02)
                {
                    var db = new float[n];
                    var mdb = new float[n];
                    for (int j = 0; j < n; j++) { db[j] = (float)(10 * Math.Log10(acc[j] / frames)); mdb[j] = mx[j] / 2f - 84.3f; }
                    var f = new SpecFrame { Lo = lo, Msps = sp.msps, Nfft = n, Db = db, MaxDb = mdb, Occ = (int[])occ.Clone(), Frames = frames, Gain = gain, Stream = true };
                    Array.Clear(acc); Array.Clear(mx); Array.Clear(occ); frames = 0;
                    double dt = t - tPost; tPost = t;
                    Fps = Fps <= 0 ? 1 / dt : Fps * 0.9 + 0.1 / dt;
                    ChipGain = gain;
                    CrcErrors = parser.CrcErrors;
                    Spectrum?.Invoke(f);
                }
                if (t - tRaw >= 1.0) { RawFps = rawCount / (t - tRaw); rawCount = 0; tRaw = t; }
            }
        }
        finally { _port.StopStream("SPECEND"); }
    }

    void StreamListen()
    {
        var mode = ListenMode;
        Demod.Configure(mode);
        int dec = Demodulator.DecFor(mode), bits = mode == DemodMode.WFM ? 8 : 16;
        long wantHz = ListenHz;
        long streamKhz = (long)Math.Round(wantHz / 1000.0);       // середина потоку — ціле кГц (FOFS)
        long loKhz = streamKhz - 4000;                             // гетеродин на fs/4 нижче (16 MS/s)
        int mhz = (int)(loKhz / 1000), frac = (int)(loKhz % 1000);
        _lo = -1; _port.Tune(mhz); _lo = mhz;
        if (frac != _fofs) { _port.SetFofs(frac); _fofs = frac; }
        var (fs, rdec, rbits) = _port.StartIqs(dec, bits, 6, 2);
        double rate = (double)fs / rdec;
        double half = rate * 0.35;                                 // точне налаштування в цих межах — без перезапуску
        var parser = new IqsParser();
        var buf = new byte[65536];
        var fi = new float[1024]; var fq = new float[1024];
        var pcm = new short[4096];
        const int N = 1024;                                        // спектр потоку для екрана
        var ri = new float[N]; var rq = new float[N]; int rpos = 0;
        long samples = 0; double t0 = _sw.Elapsed.TotalSeconds, tSpec = t0;
        int zc = 0; long zcN = 0; short prev = 0; double tTone = t0;
        float scale = rbits == 16 ? 1f / 32768 : 1f / 128;
        void OnFrame(byte[] b, int off, int pairs, int fbits)
        {
            for (int k = 0; k < pairs; k++)
            {
                float i, q;
                if (fbits == 16) { i = (short)(b[off + 4 * k] | (b[off + 4 * k + 1] << 8)); q = (short)(b[off + 4 * k + 2] | (b[off + 4 * k + 3] << 8)); }
                else { i = (sbyte)b[off + 2 * k]; q = (sbyte)b[off + 2 * k + 1]; }
                fi[k] = i; fq[k] = -q;                             // спряження: сигнал вище гетеродина — на додатній частоті
                ri[rpos] = fi[k] * scale; rq[rpos] = fq[k] * scale; rpos = (rpos + 1) % N;
            }
            samples += pairs;
            int got = Demod.Process(new ReadOnlySpan<float>(fi, 0, pairs), new ReadOnlySpan<float>(fq, 0, pairs), pcm, scale);
            for (int k = 0; k < got; k++) { if ((prev < 0) != (pcm[k] < 0)) zc++; prev = pcm[k]; }
            zcN += got;
            Audio?.Write(new ReadOnlySpan<short>(pcm, 0, got));
        }
        UsingStream = true;
        try
        {
            while (!_stop && !Paused && Mode == RadioMode.Listen && ListenMode == mode && _cmds.IsEmpty
                   && Math.Abs(ListenHz - streamKhz * 1000) <= half && GainAuto == _gainAutoSet && (GainAuto || GainCode == _gainCodeSet))
            {
                Demod.ShiftHz = ListenHz - streamKhz * 1000;
                int n = _port.ReadStream(buf, 15);
                if (n > 0) parser.Feed(buf, n, OnFrame);
                double t = _sw.Elapsed.TotalSeconds;
                if (t - tSpec >= 0.04)                             // 25 разів/с — вузький спектр для екрана
                {
                    tSpec = t;
                    var re = new float[N]; var im = new float[N];
                    for (int k = 0; k < N; k++) { int j = (rpos + k) % N; re[k] = ri[j]; im[k] = rq[j]; }
                    var db = Dsp.SpectrumF(re, im);
                    ListenSpectrum?.Invoke(new SpecFrame { Lo = streamKhz / 1000.0, Msps = rate / 1e6, Nfft = N, Db = db, Frames = 1, Stream = true });
                }
                if (t - t0 >= 1.0) { IqRate = samples / (t - t0); samples = 0; t0 = t; IqGaps = parser.Gaps; CrcErrors = parser.CrcErrors; }
                if (t - tTone >= 1.0) { AudioToneHz = zcN > 0 ? zc / 2f / (zcN / (float)AudioOut.Rate) : 0; zc = 0; zcN = 0; tTone = t; }
            }
        }
        finally { _port.StopStream("IQSEND"); }
    }

    // Не почули 6 разів поспіль (роутер міг перейти на інший канал) — один пошук по всіх каналах (~2 с), далі знову на каналі.
    void StepTrack()
    {
        var b = TrackBssid;
        if (b == null) { Thread.Sleep(30); return; }
        int ch = _trackMiss >= 6 || TrackChannel < 1 ? 0 : TrackChannel;
        double t0 = _sw.Elapsed.TotalMilliseconds;
        var n = _port.WifiScanOne(b, ch, TrackPassive, TrackHidden);
        double ms = _sw.Elapsed.TotalMilliseconds - t0;
        _lo = -1; // після сканування приймач перебудовано
        if (b != TrackBssid) return; // поки шукали, вибрали іншу мережу
        if (n != null) { _trackMiss = 0; TrackChannel = n.Channel; }
        else if (ch == 0) _trackMiss = 0;
        else _trackMiss++;
        Tracked?.Invoke(n, ms, ch == 0);
    }

    void StepSpectrumBurst()
    {
        UsingStream = false;
        int lo = CenterMhz;
        var sp = Dsp.Spans[Math.Clamp(SpanIdx, 0, Dsp.Spans.Length - 1)];
        Tune(lo);
        double t0 = _sw.Elapsed.TotalMilliseconds;
        var iq = _port.Capture(Samples, sp.divider);
        LastCaptureMs = _sw.Elapsed.TotalMilliseconds - t0;
        var db = Dsp.Spectrum(iq, Nfft);
        int from = (int)(Nfft * (1 - Dsp.Usable) / 2), to = Nfft - from;
        float floor = Dsp.Percentile(db, from, to, 0.2);
        var occ = new int[Nfft];
        for (int i = from; i < to; i++) if (db[i] > floor + 8) occ[i] = 1;
        double dt = Math.Max(1e-3, LastCaptureMs / 1000);
        Fps = Fps <= 0 ? 1 / dt : Fps * 0.85 + 0.15 / dt;
        RawFps = Fps;
        Spectrum?.Invoke(new SpecFrame { Lo = lo, Msps = sp.msps, Nfft = Nfft, Db = db, Occ = occ, Frames = 1 });
    }

    void StepPanorama()
    {
        UsingStream = false;
        if (ResetPano) { _pano.Reset(); ResetPano = false; }
        int w = _pano.Window;
        double centre = Dsp.MinMhz + w * 80 + 40;
        int colsW = 80 * 4, x0 = w * colsW; // 320 стовпців по 0,25 МГц на вікно
        var level = new float[colsW];
        for (int i = 0; i < colsW; i++) level[i] = float.NaN;
        var snap = new float[colsW];
        var colMax = new float[colsW];
        double t0 = _sw.Elapsed.TotalSeconds;
        for (int k = 0; k < 2; k++)
        {
            int lo = (int)centre + (k == 0 ? -10 : 10);
            Tune(lo);
            double c0 = _sw.Elapsed.TotalMilliseconds;
            var db = Dsp.Spectrum(_port.Capture(Samples, 0), Nfft); // 80 MS/s
            LastCaptureMs = _sw.Elapsed.TotalMilliseconds - c0;
            for (int i = 0; i < colsW; i++) { snap[i] = float.NaN; colMax[i] = float.NaN; }
            int from = (int)(Nfft * (1 - Dsp.Usable) / 2), to = Nfft - from;
            for (int b = from; b < to; b++)
            {
                double f = Dsp.BinMhz(lo, 80, Nfft, b);
                int c = (int)Math.Floor((f - (centre - 40)) / PanoData.ColMhz);
                if (c < 0 || c >= colsW || PanoData.Excluded(f)) continue;
                if (float.IsNaN(colMax[c]) || db[b] > colMax[c]) colMax[c] = db[b]; // пік стовпця в цьому знімку
                double off = f - lo;
                if (Math.Abs(off) <= 1.6) continue;                                 // витік гетеродина
                int mirror = Nfft - b;                                              // дзеркало відносно гетеродина
                if (mirror > 0 && mirror < Nfft && db[mirror] > db[b] + 20) continue;
                if (float.IsNaN(snap[c]) || db[b] > snap[c]) snap[c] = db[b];
            }
            for (int c = 0; c < colsW; c++) // рівень — менше з двох знімків (у кожному — пік стовпця)
                if (!float.IsNaN(colMax[c]) && (float.IsNaN(level[c]) || colMax[c] < level[c])) level[c] = colMax[c];
            float nf = Dsp.Percentile(snap, 0, colsW, 0.2); // зайнятість цього знімка: шум — 20-й перцентиль стовпців вікна
            if (!float.IsNaN(nf))
            {
                _pano.Floors[w] = nf;
                for (int c = 0; c < colsW; c++)
                {
                    if (float.IsNaN(snap[c])) continue;
                    _pano.OccN[x0 + c]++;
                    if (snap[c] > nf + 8) _pano.Occ[x0 + c]++;
                }
            }
        }
        for (int c = 0; c < colsW; c++)
        {
            _pano.Cur[x0 + c] = level[c];
            if (!float.IsNaN(level[c]) && (float.IsNaN(_pano.Max[x0 + c]) || level[c] > _pano.Max[x0 + c])) _pano.Max[x0 + c] = level[c];
        }
        _pano.Window = (w + 1) % PanoData.Windows;
        if (_pano.Window == 0) _pano.Passes++;
        double dt = _sw.Elapsed.TotalSeconds - t0;
        Fps = dt > 0 ? 2 / dt : 0; // знімків на секунду
        Panorama?.Invoke(_pano.Clone());
    }
}
