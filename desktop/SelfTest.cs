// Самоперевірка без вікна:  Efir --selftest <порт> [тека]
// Підключення, налаштування приладу (CFG?), знімки IQ на 80/40/16 MS/s із часом і CRC, спектр на комп'ютері, пік
// (оминаючи власні завади плати), потім повернення приладу його частоти й підсилення. Код виходу 0 — усе гаразд.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Threading;

namespace Efir;

static class SelfTest
{
    public static int Run(string port, string? dir)
    {
        var sw = Stopwatch.StartNew();
        using var p = new EfirPort();
        var ci = CultureInfo.InvariantCulture;
        try
        {
            p.Open(port);
            Console.WriteLine($"порт відкрито за {sw.ElapsedMilliseconds} мс (плата перезапускається при відкритті)");
            Console.WriteLine("INFO: " + p.Handshake());
            var cfg = p.Cfg();
            Console.WriteLine("CFG?: " + cfg);
            var orig = EfirPort.ParseKv(cfg);
            int lo = Dsp.LoFor(int.Parse(orig.GetValueOrDefault("freq", "2441"), ci));
            p.Tune(lo);
            p.SetGain(true, 0);
            foreach (var (divider, msps, name) in Dsp.Spans)
            {
                double total = 0;
                float[]? db = null;
                for (int i = 0; i < 4; i++)
                {
                    sw.Restart();
                    var iq = p.Capture(Radio.Samples, divider);
                    total += sw.Elapsed.TotalMilliseconds;
                    db = Dsp.Spectrum(iq, Radio.Nfft);
                }
                int from = (int)(Radio.Nfft * (1 - Dsp.Usable) / 2), best = -1;
                for (int i = from; i < Radio.Nfft - from; i++)
                    if (!Dsp.OwnSpur(Dsp.BinMhz(lo, msps, Radio.Nfft, i)) && (best < 0 || db![i] > db[best])) best = i;
                float floor = Dsp.Percentile(db!, from, Radio.Nfft - from, 0.2);
                Console.WriteLine($"огляд {name}: знімок {total / 4:0} мс; шум {floor:0} дБFS; пік {Dsp.BinMhz(lo, msps, Radio.Nfft, best).ToString("0.00", ci)} МГц {db![best]:0} дБFS");
            }
            Console.WriteLine("збоїв знімка (повтори після SYNC): " + p.CapturesFailed);
            // потік SPEC: запуск → читання 2 с → зупинка → знову (як при зміні частоти)
            var buf = new byte[65536];
            for (int round = 0; round < 3; round++)
            {
                sw.Restart();
                var (nfft, fs, slo) = p.StartSpec(0, Radio.Nfft, 14, 16);
                double tStart = sw.Elapsed.TotalMilliseconds;
                var parser = new SpecParser(nfft);
                int frames = 0, reads = 0; long bytes = 0;
                sw.Restart();
                while (sw.Elapsed.TotalSeconds < 2)
                {
                    int got = p.ReadStream(buf, 15);
                    if (got > 0) { reads++; bytes += got; parser.Feed(buf, got, (_, _) => frames++); }
                }
                sw.Restart();
                var end = p.StopStream("SPECEND");
                double tStop = sw.Elapsed.TotalMilliseconds;
                Console.WriteLine($"SPEC {round + 1}: заголовок {tStart:0} мс; {frames / 2.0:0} кадрів/с, {bytes / 2048.0:0} КБ/с, читань {reads / 2}/с, у середньому {(reads > 0 ? bytes / reads : 0)} Б; CRC-збоїв {parser.CrcErrors}; зупинка {tStop:0} мс: «{(end.Length > 40 ? end[..40] + "…" : end)}»");
                p.Tune(lo + round + 1); // наступний раз — інша частота, як при перестройці
            }
            var parts =$"freq={orig.GetValueOrDefault("freq", "2441")} gain={orig.GetValueOrDefault("gain", "-1")}";
            Console.WriteLine("повернення приладу (SET " + parts + "): " + p.Set(parts));
            Thread.Sleep(4000); // прилад зберігає налаштування за 3 с
            Console.WriteLine("наприкінці CFG?: " + p.Cfg());
            return 0;
        }
        catch (Exception ex)
        {
            Console.WriteLine("ПОМИЛКА: " + ex.GetType().Name + ": " + ex.Message);
            return 1;
        }
    }
}

// Відладка потоку SPEC (Efir --streamdebug <порт>): швидкість читання різними способами й що приходить після зупинки.
static class StreamDebug
{
    public static int Run(string port)
    {
        if (!OperatingSystem.IsWindows()) RunPosix(port);
        var sp = new System.IO.Ports.SerialPort(port, 115200) { DtrEnable = false, RtsEnable = false, ReadTimeout = 50, ReadBufferSize = 1 << 20 };
        sp.Open();
        Thread.Sleep(3500);
        while (sp.BytesToRead > 0) sp.ReadExisting();
        void W(string s) { var b = System.Text.Encoding.ASCII.GetBytes(s + "\n"); sp.Write(b, 0, b.Length); }
        string L() { var sb = new System.Text.StringBuilder(); var t0 = DateTime.UtcNow; while ((DateTime.UtcNow - t0).TotalSeconds < 3) { try { int c = sp.ReadByte(); if (c == '\n') return sb.ToString(); sb.Append((char)c); } catch (TimeoutException) { } } return sb.ToString(); }
        W("INFO"); Console.WriteLine("INFO: " + L());
        W("FREQ 2441"); Console.WriteLine("FREQ: " + L());
        var buf = new byte[1 << 16];
        foreach (var mode in new[] { "BaseStream.Read", "BytesToRead+Read" })
        {
            W("SPEC 0 14 16 0 0 1024"); Console.WriteLine("SPEC: " + L());
            long bytes = 0; int reads = 0; var sw = Stopwatch.StartNew();
            while (sw.Elapsed.TotalSeconds < 2)
            {
                int got = 0;
                try
                {
                    if (mode == "BaseStream.Read") got = sp.BaseStream.Read(buf, 0, buf.Length);
                    else { int a = sp.BytesToRead; if (a > 0) got = sp.Read(buf, 0, Math.Min(a, buf.Length)); else Thread.Sleep(1); }
                }
                catch (TimeoutException) { }
                if (got > 0) { bytes += got; reads++; }
            }
            Console.WriteLine($"{mode}: {bytes / 2048.0:0} КБ/с, читань {reads / 2}/с, у середньому {(reads > 0 ? bytes / reads : 0)} Б");
            W("");
            var acc = new List<byte>(); sw.Restart(); double tEnd = -1;
            while (sw.Elapsed.TotalSeconds < 3)
            {
                int got = 0;
                try { got = sp.BaseStream.Read(buf, 0, buf.Length); } catch (TimeoutException) { }
                for (int i = 0; i < got; i++) acc.Add(buf[i]);
                var s = System.Text.Encoding.Latin1.GetString(acc.ToArray());
                int at = s.IndexOf("SPECEND");
                if (at >= 0 && s.IndexOf('\n', at) > 0) { tEnd = sw.Elapsed.TotalMilliseconds; Console.WriteLine($"зупинка: SPECEND за {tEnd:0} мс після {acc.Count} Б: {s.Substring(at, Math.Min(80, s.Length - at)).Trim()}"); break; }
            }
            if (tEnd < 0) Console.WriteLine($"зупинка: SPECEND не прийшов за 3 с; отримано {acc.Count} Б; хвіст: {BitConverter.ToString(acc.ToArray(), Math.Max(0, acc.Count - 24))}");
            Thread.Sleep(300); while (sp.BytesToRead > 0) sp.ReadExisting();
        }
        sp.Close();
        return 0;
    }

    static void RunPosix(string port)
    {
        using var ps = new PosixSerial();
        ps.Open(port);
        Thread.Sleep(3500);
        var buf = new byte[1 << 16];
        while (ps.Read(buf, 0, buf.Length, 50) > 0) { }
        void W(string s) => ps.Write(System.Text.Encoding.ASCII.GetBytes(s + "\n"));
        var line = new System.Text.StringBuilder();
        string L() { line.Clear(); var one = new byte[1]; var t0 = DateTime.UtcNow; while ((DateTime.UtcNow - t0).TotalSeconds < 3) { if (ps.Read(one, 0, 1, 50) == 1) { if (one[0] == '\n') return line.ToString(); line.Append((char)one[0]); } } return line.ToString(); }
        W("INFO"); Console.WriteLine("libc INFO: " + L());
        W("FREQ 2441"); Console.WriteLine("libc FREQ: " + L());
        W("SPEC 0 14 16 0 0 1024"); Console.WriteLine("libc SPEC: " + L());
        long bytes = 0; int reads = 0; var sw = Stopwatch.StartNew();
        while (sw.Elapsed.TotalSeconds < 2) { int got = ps.Read(buf, 0, buf.Length, 20); if (got > 0) { bytes += got; reads++; } }
        Console.WriteLine($"libc read: {bytes / 2048.0:0} КБ/с, читань {reads / 2}/с, у середньому {(reads > 0 ? bytes / reads : 0)} Б");
        W("");
        var acc = new List<byte>(); sw.Restart(); double tEnd = -1;
        while (sw.Elapsed.TotalSeconds < 3)
        {
            int got = ps.Read(buf, 0, buf.Length, 20);
            for (int i = 0; i < got; i++) acc.Add(buf[i]);
            var s = System.Text.Encoding.Latin1.GetString(acc.ToArray());
            int at = s.IndexOf("SPECEND");
            if (at >= 0 && s.IndexOf('\n', at) > 0) { tEnd = sw.Elapsed.TotalMilliseconds; Console.WriteLine($"libc зупинка: SPECEND за {tEnd:0} мс після {acc.Count} Б: {s.Substring(at, Math.Min(60, s.Length - at)).Trim()}"); break; }
        }
        if (tEnd < 0) Console.WriteLine($"libc зупинка: SPECEND не прийшов за 3 с; отримано {acc.Count} Б");
        W("INFO"); Console.WriteLine("libc після зупинки INFO: " + L());
        ps.Close();
        Thread.Sleep(500);
    }
}
