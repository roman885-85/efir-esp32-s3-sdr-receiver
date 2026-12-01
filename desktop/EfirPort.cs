// EfirPort — зв'язок із платою ЕФІР по USB-послідовному порту.
// Протокол той самий, що в tools/espsdr.py і веб-інтерфейсі (esp-web-sdr): 115200, DTR/RTS вимкнено (на Mac будь-яке
// смикання ліній після відкриття перезапускає плату, а підняття DTR заганяє її в завантажувач). Відкриття порту теж
// перезапускає плату, тож після open чекаємо тиші.
//
// Пульт має власний інтерфейс і власну обробку: з плати беремо лише сирі відліки IQ і самі рахуємо спектр.
//   FREQ f            → OK                      гетеродин, цілі МГц
//   CAP16 n дільник   → DATA n crc мкс + n×2 Б  знімок IQ int8 (I, Q); дільник 0 = 80, 1 = 40, 6 = 16 MS/s
//   GAIN HARDWARE | GAIN MANUAL k              підсилення (АРП плати або вручну 0…82)
//   SYNC число        → SYNC число              відновити межу відповідей після збою
//   CFG? / SET …                                налаштування самого приладу (частота, яскравість, гучність)
// Поки пульт шле команди керування, прилад показує «керує комп'ютер»; через 5 с тиші інтерфейс приладу оживає.
using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Ports;
using System.Text;
using System.Threading;

namespace Efir;

public sealed class EfirPort : IDisposable
{
    SerialPort? _sp;          // Windows — штатний порт
    PosixSerial? _ps;         // macOS / Linux — напряму через libc (System.IO.Ports там гальмує потік і губить запис)
    readonly object _lock = new();

    public bool IsOpen => _sp?.IsOpen == true || _ps?.IsOpen == true;
    public string? Info { get; private set; }

    // Перелік портів: на Windows — COMx; на Mac — /dev/cu.*; на Linux — ttyUSB/ttyACM.
    public static string[] ListPorts()
    {
        try
        {
            if (OperatingSystem.IsWindows()) return SerialPort.GetPortNames();
            var list = new List<string>();
            if (Directory.Exists("/dev"))
                foreach (var f in Directory.GetFiles("/dev"))
                {
                    var n = Path.GetFileName(f);
                    if (n.StartsWith("cu.") &&
                        (n.Contains("usbmodem") || n.Contains("usbserial") || n.Contains("wchusbserial") || n.Contains("SLAB")))
                        list.Add(f);
                    else if (n.StartsWith("ttyUSB") || n.StartsWith("ttyACM"))
                        list.Add("/dev/" + n);
                }
            list.Sort();
            return list.ToArray();
        }
        catch { return Array.Empty<string>(); }
    }

    public void Open(string port)
    {
        Close();
        if (!OperatingSystem.IsWindows())
        {
            var ps = new PosixSerial();
            ps.Open(port);
            _ps = ps;
            WaitSilence(4000, 400);
            return;
        }
        var sp = new SerialPort(port, 115200, Parity.None, 8, StopBits.One)
        {
            DtrEnable = false,
            RtsEnable = false,
            ReadTimeout = 60,
            WriteTimeout = 2000,
            ReadBufferSize = 1 << 20, // увесь знімок IQ (32 КБ) з запасом
            Handshake = System.IO.Ports.Handshake.None, // повне ім'я: метод Handshake() цього класу перекриває тип
        };
        sp.Open();
        _sp = sp;
        WaitSilence(4000, 400); // відкриття перезапускає плату: дочекатися тиші після завантажувального логу
    }

    void WaitSilence(int totalMs, int gapMs)
    {
        var start = DateTime.UtcNow;
        var last = DateTime.UtcNow;
        var buf = new byte[4096];
        while ((DateTime.UtcNow - start).TotalMilliseconds < totalMs)
        {
            int got = TryRead(buf, 0, buf.Length);
            if (got > 0) last = DateTime.UtcNow;
            else if ((DateTime.UtcNow - last).TotalMilliseconds > gapMs) break;
        }
    }

    int TryRead(byte[] buf, int off, int len)
    {
        if (_ps != null) return _ps.Read(buf, off, len, 60);
        try { return _sp!.Read(buf, off, len); }
        catch (TimeoutException) { return 0; }
    }

    int Avail()
    {
        if (_ps != null) return _ps.Available();
        try { return _sp!.BytesToRead; }
        catch (InvalidOperationException) { return 0; }
    }

    // Прийняте після кінця рядка, ще не спожите (двійкові дані за заголовком) — як _espsdr_rest у tools/espsdr.py.
    byte[] _rest = Array.Empty<byte>();

    void Drain()
    {
        _rest = Array.Empty<byte>();
        var buf = new byte[4096];
        for (int pass = 0; pass < 2; pass++)
        {
            int a;
            while ((a = Avail()) > 0) TryRead(buf, 0, Math.Min(a, buf.Length));
            if (pass == 0) Thread.Sleep(5);
        }
    }

    // Рядок до \n шматками (на Mac кожне читання порту в .NET дороге — не по байту); залишок — у _rest.
    string ReadLine(double timeoutSec, bool utf8 = false)
    {
        var acc = new List<byte>(_rest);
        _rest = Array.Empty<byte>();
        var start = DateTime.UtcNow;
        var chunk = new byte[8192];
        while (true)
        {
            int nl = acc.IndexOf((byte)'\n');
            if (nl >= 0)
            {
                _rest = acc.GetRange(nl + 1, acc.Count - nl - 1).ToArray();
                var bytes = acc.GetRange(0, nl).ToArray();
                return (utf8 ? Encoding.UTF8.GetString(bytes) : Encoding.Latin1.GetString(bytes)).TrimEnd('\r', ' ');
            }
            if ((DateTime.UtcNow - start).TotalSeconds > timeoutSec) throw new TimeoutException("немає відповіді від плати");
            int a = Avail();
            int got = TryRead(chunk, 0, a > 0 ? Math.Min(a, chunk.Length) : 1);
            for (int i = 0; i < got; i++) acc.Add(chunk[i]);
        }
    }

    // Рівно n байтів: спершу залишок, далі те, що вже накопичилось у порту, великими шматками.
    byte[] ReadExact(int n, double gapSec)
    {
        var buf = new byte[n];
        int off = Math.Min(_rest.Length, n);
        Buffer.BlockCopy(_rest, 0, buf, 0, off);
        _rest = off < _rest.Length ? _rest[off..] : Array.Empty<byte>();
        var last = DateTime.UtcNow;
        while (off < n)
        {
            int a = Avail();
            if (a > 0)
            {
                int got = TryRead(buf, off, Math.Min(a, n - off));
                if (got > 0) { off += got; last = DateTime.UtcNow; continue; }
            }
            if ((DateTime.UtcNow - last).TotalSeconds > gapSec) break;
            Thread.Sleep(1);
        }
        if (off < n) throw new IOException($"отримано {off} із {n} байтів");
        return buf;
    }

    public static Action<string>? Trace;   // автоперевірка: журнал команд із часом
    static readonly System.Diagnostics.Stopwatch TraceClock = System.Diagnostics.Stopwatch.StartNew();

    void Write(string text)
    {
        Trace?.Invoke($"{TraceClock.Elapsed.TotalSeconds,8:0.000} → {text}");
        var data = Encoding.ASCII.GetBytes(text + "\n");
        if (_ps != null) _ps.Write(data);
        else _sp!.Write(data, 0, data.Length);
    }

    // Команда: надіслати рядок, повернути рядок відповіді.
    public string Cmd(string text, double timeoutSec = 3.0)
    {
        lock (_lock)
        {
            if (!IsOpen) throw new InvalidOperationException("порт не відкрито");
            Drain();
            Write(text);
            return ReadLine(timeoutSec);
        }
    }

    public string Handshake(int tries = 15)
    {
        lock (_lock)
        {
            for (int i = 0; i < tries; i++)
            {
                try
                {
                    Drain();
                    Write("INFO");
                    var line = ReadLine(0.6);
                    if (line.StartsWith("S3SDR")) { Info = line; return line; }
                }
                catch (TimeoutException) { }
                Thread.Sleep(300);
            }
            throw new IOException("плата не відповідає на INFO");
        }
    }

    // ---- приймач (сеанс керування з комп'ютера) ----

    public void Tune(int mhz)
    {
        var r = Cmd("FREQ " + mhz);
        if (!r.StartsWith("OK")) throw new IOException("FREQ: " + r);
    }

    public void SetGain(bool auto, int code)
    {
        var r = Cmd(auto ? "GAIN HARDWARE" : "GAIN MANUAL " + code);
        if (!r.StartsWith("OK")) throw new IOException("GAIN: " + r);
    }

    public int CapturesFailed { get; private set; }

    // Знімок IQ: n пар (I, Q) int8. CRC32 звіряємо; при збої — відновлюємо межу відповідей (SYNC) і пробуємо ще раз.
    public sbyte[] Capture(int n, int divider)
    {
        lock (_lock)
        {
            if (!IsOpen) throw new InvalidOperationException("порт не відкрито");
            for (int attempt = 0; ; attempt++)
            {
                try
                {
                    Drain();
                    Write($"CAP16 {n} {divider}");
                    var hdr = ReadLine(3.0);
                    var p = hdr.Split(' ');
                    if (p.Length != 4 || p[0] != "DATA" || int.Parse(p[1]) != n) throw new IOException("заголовок знімка: " + hdr);
                    uint crc = Convert.ToUInt32(p[2], 16);
                    var raw = ReadExact(n * 2, 1.0);
                    if (Crc32(raw) != crc) throw new IOException("CRC знімка не зійшлась");
                    var iq = new sbyte[n * 2];
                    Buffer.BlockCopy(raw, 0, iq, 0, raw.Length);
                    return iq;
                }
                catch (Exception e) when (e is IOException || e is TimeoutException || e is FormatException)
                {
                    CapturesFailed++;
                    if (attempt >= 2) throw;
                    Resync();
                }
            }
        }
    }

    // Межа відповідей: шлемо SYNC з числом і читаємо, доки не повернеться те саме число (хвости старих даних — геть).
    void Resync()
    {
        Thread.Sleep(30);
        Drain();
        var nonce = Environment.TickCount64.ToString();
        Write("SYNC " + nonce);
        var start = DateTime.UtcNow;
        while ((DateTime.UtcNow - start).TotalSeconds < 2.0)
        {
            try { if (ReadLine(0.5) == "SYNC " + nonce) return; }
            catch (TimeoutException) { }
        }
    }

    static readonly uint[] CrcTable = MakeCrcTable();
    static uint[] MakeCrcTable()
    {
        var t = new uint[256];
        for (uint i = 0; i < 256; i++)
        {
            uint c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }
    public static uint Crc32(byte[] data) // як zlib.crc32 і esp_rom_crc32_le на платі
    {
        uint c = 0xFFFFFFFFu;
        foreach (var b in data) c = CrcTable[(c ^ b) & 0xFF] ^ (c >> 8);
        return c ^ 0xFFFFFFFFu;
    }

    // ---- потоки з плати: SPEC (спектр, порахований на платі) ----
    // «SPEC 0 крок кадрів режим дільник nfft» → рядок «SPEC nfft fs поріг гетеродин», далі кадри «SPC1» (28 Б заголовок +
    // nfft кодів по байту + CRC32), безперервно, доки не надішлемо порожній рядок; тоді «SPECEND …». Плата рахує БПФ на
    // другому ядрі: 80 MS/s — ~430 кадрів/с, 40 — ~280, 16 — ~150 (замір 01.12), а по USB іде лише готовий спектр.
    public bool Streaming { get; private set; }

    public (int nfft, int fs, int lo) StartSpec(int divider, int nfft, int stride, int upf)
    {
        lock (_lock)
        {
            if (!IsOpen) throw new InvalidOperationException("порт не відкрито");
            Drain();
            Write($"SPEC 0 {stride} {upf} 0 {divider} {nfft}");
            var hdr = ReadLine(3.0);
            var p = hdr.Split(' ');
            if (p.Length != 5 || p[0] != "SPEC") throw new IOException("SPEC: " + hdr);
            Streaming = true;
            return (int.Parse(p[1]), int.Parse(p[2]), int.Parse(p[4]));
        }
    }

    // Те, що вже прийшло з потоку (спершу хвіст після заголовка); чекає до waitMs, якщо нічого немає.
    public int ReadStream(byte[] buf, int waitMs)
    {
        lock (_lock)
        {
            if (_rest.Length > 0)
            {
                int k = Math.Min(_rest.Length, buf.Length);
                Buffer.BlockCopy(_rest, 0, buf, 0, k);
                _rest = k < _rest.Length ? _rest[k..] : Array.Empty<byte>();
                return k;
            }
            if (_ps != null) // libc: дочекатися першого, далі забрати все, що вже є
            {
                int got = _ps.Read(buf, 0, buf.Length, waitMs), k;
                while (got > 0 && got < buf.Length - 4096 && (k = _ps.Read(buf, got, buf.Length - got, 0)) > 0) got += k;
                return got;
            }
            var t0 = DateTime.UtcNow;
            while (true)
            {
                int a = Avail();
                if (a > 0) return TryRead(buf, 0, Math.Min(a, buf.Length));
                if ((DateTime.UtcNow - t0).TotalMilliseconds >= waitMs) return 0;
                Thread.Sleep(1);
            }
        }
    }

    // Зупинити потік: порожній рядок, далі читаємо до рядка з endTag (решту кадрів — геть). Межа відповідей знову чиста.
    public string StopStream(string endTag)
    {
        lock (_lock)
        {
            if (!Streaming) return "";
            Streaming = false;
            Write("");
            var acc = new List<byte>(_rest);
            _rest = Array.Empty<byte>();
            var chunk = new byte[16384];
            var tag = Encoding.ASCII.GetBytes(endTag);
            var t0 = DateTime.UtcNow;
            while ((DateTime.UtcNow - t0).TotalSeconds < 3)
            {
                int at = IndexOf(acc, tag);
                if (at >= 0)
                {
                    int nl = acc.IndexOf((byte)'\n', at);
                    if (nl >= 0)
                    {
                        _rest = acc.GetRange(nl + 1, acc.Count - nl - 1).ToArray();
                        return Encoding.Latin1.GetString(acc.GetRange(at, nl - at).ToArray());
                    }
                }
                int a = Avail();
                int got = TryRead(chunk, 0, a > 0 ? Math.Min(a, chunk.Length) : 1);
                for (int i = 0; i < got; i++) acc.Add(chunk[i]);
            }
            Resync();
            return "";
        }
    }

    static int IndexOf(List<byte> a, byte[] tag)
    {
        for (int i = 0; i + tag.Length <= a.Count; i++)
        {
            int k = 0;
            while (k < tag.Length && a[i + k] == tag[k]) k++;
            if (k == tag.Length) return i;
        }
        return -1;
    }

    // ---- потік IQ (IQS) для прослуховування ----
    // «IQS 0 dec біти дільник зсув режим» → «IQS fs dec біти зсув режим гетеродин», далі кадри «IQS1» (24 Б заголовок +
    // до 1024 Б відліків + CRC32) до порожнього рядка; тоді «IQSEND …». Режим 2: гетеродин на fs/4 нижче, плата зсуває
    // на +fs/4 перед децимацією — витік гетеродина й шум 1/f поза смугою (як «Слухати» на приладі: 16 MS/s, ÷512 чи ÷128).
    public (int fs, int dec, int bits) StartIqs(int dec, int bits, int divider = 6, int mode = 2)
    {
        lock (_lock)
        {
            if (!IsOpen) throw new InvalidOperationException("порт не відкрито");
            Drain();
            int shift = bits < 15 ? 15 - bits : 0;
            Write($"IQS 0 {dec} {bits} {divider} {shift} {mode}");
            var hdr = ReadLine(3.0);
            var p = hdr.Split(' ');
            if (p.Length < 7 || p[0] != "IQS") throw new IOException("IQS: " + hdr);
            Streaming = true;
            return (int.Parse(p[1]), int.Parse(p[2]), int.Parse(p[3]));
        }
    }

    // Точний гетеродин: ціле FREQ + FOFS у кГц (FREQ його не скидає — повертати 0 після прослуховування).
    public void SetFofs(int khz)
    {
        var r = Cmd("FOFS " + khz);
        if (!r.StartsWith("OK")) throw new IOException("FOFS: " + r);
    }

    // ---- мережі Wi-Fi (WSCAN, прошивка з 01.12) ----
    public sealed record WifiNet(string Bssid, string Ssid, int Channel, int Second, int Rssi, int Auth, int Phy, bool Wps)
    {
        public bool Hidden => Ssid.Length == 0;
        public int WidthMhz => Second == 0 ? 20 : 40;
        public double CenterMhz => Dsp.WifiMhz(Channel) + (Second == 1 ? 10 : Second == 2 ? -10 : 0);
    }

    public List<WifiNet> WifiScan(bool passive, bool hidden)
    {
        lock (_lock)
        {
            if (!IsOpen) throw new InvalidOperationException("порт не відкрито");
            Drain();
            Write("WSCAN" + (passive || hidden ? " " + (passive ? "P" : "") + (hidden ? "H" : "") : ""));
            var list = new List<WifiNet>();
            while (true)
            {
                var l = ReadLine(10.0);
                if (l.StartsWith("END")) return list;
                if (l.StartsWith("ERR")) throw new IOException("WSCAN: " + l);
                if (ParseNet(l) is { } n) list.Add(n);
            }
        }
    }

    static WifiNet? ParseNet(string l)
    {
        var p = l.Split(' ');
        if (p.Length < 9 || p[0] != "NET") return null;
        string ssid = p[8] == "-" ? "" : Encoding.UTF8.GetString(Convert.FromHexString(p[8]));
        return new WifiNet(p[1].ToUpperInvariant(), ssid, int.Parse(p[2]), int.Parse(p[3]), int.Parse(p[4]), int.Parse(p[5]), int.Parse(p[6]), p[7] == "1");
    }

    // Одна мережа за адресою: лише на її каналі (WSCAN C… B… D…) — ~0,1 с на відповідь; канал 0 — по всіх каналах (~2 с).
    // null — цього разу не почули (буває й поруч: маяк не встиг за короткий час прослуховування).
    // hidden — прихована мережа: на запит пошуку не відповідає, ловимо її маяк (раз на ~0,1 с) — слухаємо канал довше.
    public WifiNet? WifiScanOne(string bssid, int channel, bool passive, bool hidden = false)
    {
        lock (_lock)
        {
            if (!IsOpen) throw new InvalidOperationException("порт не відкрито");
            Drain();
            string c = channel >= 1 && channel <= 14 ? $" C{channel} D{(passive ? 120 : hidden ? 110 : 30)}" : "";
            Write($"WSCAN H B{bssid.ToLowerInvariant()}{c}{(passive ? " P" : "")}"); // H — і прихована мережа (без назви) теж
            WifiNet? found = null;
            while (true)
            {
                var l = ReadLine(10.0);
                if (l.StartsWith("END")) return found;
                if (l.StartsWith("ERR")) throw new IOException("WSCAN: " + l);
                var n = ParseNet(l);
                if (n != null && string.Equals(n.Bssid, bssid, StringComparison.OrdinalIgnoreCase)) found = n;
            }
        }
    }

    // Багаторядкова відповідь (DECL?, DEVL?, DECD?, SDLS?): рядки UTF-8 до «END…» включно (або «ERR…»).
    public List<string> Lines(string cmd, double timeoutSec = 5.0)
    {
        lock (_lock)
        {
            if (!IsOpen) throw new InvalidOperationException("порт не відкрито");
            Drain();
            Write(cmd);
            var list = new List<string>();
            while (true)
            {
                var l = ReadLine(timeoutSec, utf8: true);
                list.Add(l);
                if (l.StartsWith("END") || l.StartsWith("ERR")) return list;
                if (list.Count > 4000) throw new IOException(cmd + ": задовга відповідь");
            }
        }
    }

    public string CmdUtf8(string text, double timeoutSec = 3.0)
    {
        lock (_lock)
        {
            if (!IsOpen) throw new InvalidOperationException("порт не відкрито");
            Drain();
            Write(text);
            return ReadLine(timeoutSec, utf8: true);
        }
    }

    // «Моя мережа» на приладі (MYNET): спільна з пультом — прилад підсвічує її на своїх сторінках Wi-Fi.
    public (string bssid, int channel, string ssid)? MyNet()
    {
        var r = Cmd("MYNET?");
        return ParseMyNet(r);
    }
    static (string, int, string)? ParseMyNet(string r)
    {
        var p = r.Split(' ');
        if (p.Length < 4 || p[0] != "MYNET" || p[1] == "none") return null;
        string ssid = p[3] == "-" ? "" : Encoding.UTF8.GetString(Convert.FromHexString(p[3]));
        return (p[1].ToUpperInvariant(), int.Parse(p[2]), ssid);
    }
    public void SetMyNet(string bssid, int channel, string ssid)
    {
        string hex = ssid.Length > 0 ? Convert.ToHexString(Encoding.UTF8.GetBytes(ssid)).ToLowerInvariant() : "-";
        if (hex.Length > 64) hex = hex[..64];
        Cmd($"MYNET {bssid.ToLowerInvariant()} {channel} {hex}");
    }
    public void ForgetMyNet() => Cmd("MYNET -");

    // ---- картка пам'яті приладу (SD?, SDLS?, SDGET, SDRM, SDSHOT, SDIQ, SDNETS, SDINTF, SDPANO) ----
    public List<(string name, long size)> SdList(out string err)
    {
        var list = new List<(string, long)>();
        err = "";
        foreach (var l in Lines("SDLS?", 8))
        {
            var p = l.Split(' ');
            if (p[0] == "FILE" && p.Length >= 3) list.Add((p[1], long.Parse(p[2])));
            else if (p[0] == "END" && p.Length >= 3 && p[2] != "ok" && p[2] != "-") err = string.Join(' ', p[2..]);
            else if (p[0] == "ERR") err = l;
        }
        return list;
    }

    // Файл із картки: «SDDATA розмір crc» + байти; CRC перевіряємо.
    public byte[] SdGet(string name, Action<long, long>? progress = null)
    {
        lock (_lock)
        {
            if (!IsOpen) throw new InvalidOperationException("порт не відкрито");
            Drain();
            Write("SDGET " + name);
            var h = ReadLine(10.0);
            var p = h.Split(' ');
            if (p.Length < 3 || p[0] != "SDDATA") throw new IOException("SDGET: " + h);
            long size = long.Parse(p[1]);
            uint crc = Convert.ToUInt32(p[2], 16);
            var data = new byte[size];
            long off = 0;
            while (off < size)
            {
                int part = (int)Math.Min(65536, size - off);
                var b = ReadExact(part, 5.0);
                Buffer.BlockCopy(b, 0, data, (int)off, part);
                off += part;
                progress?.Invoke(off, size);
            }
            if (Crc32(data) != crc) throw new IOException($"{name}: контрольна сума не збіглась — спробуйте ще раз");
            return data;
        }
    }

    public string Sd(string cmd, double timeoutSec = 10) => Cmd(cmd, timeoutSec);

    // ---- сам прилад ----
    public string Cfg() => Cmd("CFG?");
    public string Set(string args) => Cmd("SET " + args);

    public void Close()
    {
        lock (_lock)
        {
            try { _sp?.Close(); } catch { }
            _sp?.Dispose();
            _sp = null;
            _ps?.Close();
            _ps = null;
            Info = null;
            Streaming = false;
        }
    }

    public void Dispose() => Close();

    public static Dictionary<string, string> ParseKv(string line)
    {
        var d = new Dictionary<string, string>();
        foreach (var tok in line.Split(' ', StringSplitOptions.RemoveEmptyEntries))
        {
            int eq = tok.IndexOf('=');
            if (eq > 0) d[tok[..eq]] = tok[(eq + 1)..];
        }
        return d;
    }
}
