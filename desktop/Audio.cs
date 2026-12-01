// Audio — звук на комп'ютері без сторонніх бібліотек: macOS — AudioToolbox (AudioQueue), Windows — winmm (waveOut).
// Між демодулятором (потік приймання) і звуковою картою — кільцевий буфер; якщо даних не вистачило — тиша (недобір
// рахуємо). 48 кГц, 16 біт, моно.
using System;
using System.Runtime.InteropServices;
using System.Threading;

namespace Efir;

public abstract class AudioOut : IDisposable
{
    public const int Rate = 48000;
    readonly short[] _ring = new short[Rate * 2];  // до 2 с
    int _w, _r, _count;
    readonly object _lk = new();
    public long Played { get; protected set; }      // відліків віддано звуковій карті
    public int Underruns { get; protected set; }    // скільки разів бракувало даних
    public int Buffered { get { lock (_lk) return _count; } }
    public float Volume = 0.6f;
    public abstract bool Start();
    public abstract void Stop();
    public void Dispose() => Stop();

    public static AudioOut Create() => OperatingSystem.IsMacOS() ? new MacAudio() : OperatingSystem.IsWindows() ? new WinAudio() : new NullAudio();

    // Демодулятор кладе звук. Затримку тримаємо малою: більше 0,4 с — відкидаємо найстаріше.
    public void Write(ReadOnlySpan<short> pcm)
    {
        lock (_lk)
        {
            foreach (var s in pcm)
            {
                if (_count == _ring.Length) { _r = (_r + 1) % _ring.Length; _count--; }
                _ring[_w] = s; _w = (_w + 1) % _ring.Length; _count++;
            }
            int max = Rate * 2 / 5;
            while (_count > max) { _r = (_r + 1) % _ring.Length; _count--; }
        }
    }

    // Тон пошуку («Моя мережа», «Шукач»): замість звуку з буфера — гудки; вищий і частіший — сильніший сигнал.
    public volatile float ToneHz;        // 0 — тону немає
    public volatile float BeepsPerSec;   // 0 — безперервно
    double _tph; long _tt;
    void Tone(Span<short> dst, float hz, float bps)
    {
        double dph = 2 * Math.PI * hz / Rate;
        long per = bps > 0 ? (long)(Rate / bps) : 0, on = per > 0 ? Math.Min(per / 2, Rate * 70 / 1000) : 0, ramp = Rate * 3 / 1000;
        float v = Volume;
        for (int i = 0; i < dst.Length; i++, _tt++)
        {
            _tph += dph; if (_tph > 2 * Math.PI) _tph -= 2 * Math.PI;
            double a = 1;
            if (per > 0)
            {
                long pos = _tt % per;
                a = pos >= on ? 0 : Math.Min(1.0, Math.Min(pos, on - pos) / (double)ramp); // без клацань на краях гудка
            }
            dst[i] = (short)(Math.Sin(_tph) * 11000 * v * a);
        }
    }

    // Звукова карта бере звук; повертає, скільки справжніх відліків було (решта — тиша). Потік з плати йде пачками,
    // тож спершу (і після кожного недобору) накопичуємо 80 мс — інакше між пачками тріщить.
    bool _primed;
    const int Prime = Rate * 80 / 1000;
    protected int Read(Span<short> dst)
    {
        float th = ToneHz;
        if (th > 0) { Tone(dst, th, BeepsPerSec); Played += dst.Length; return dst.Length; }
        lock (_lk)
        {
            if (!_primed && _count < Prime) { dst.Clear(); Played += dst.Length; return 0; }
            _primed = true;
            if (_count < dst.Length) { _primed = false; }
            int n = Math.Min(dst.Length, _count);
            float v = Volume;
            for (int i = 0; i < n; i++) { dst[i] = (short)Math.Clamp(_ring[_r] * v, short.MinValue, short.MaxValue); _r = (_r + 1) % _ring.Length; }
            _count -= n;
            if (n < dst.Length) { dst[n..].Clear(); if (Played > 0) Underruns++; }
            Played += dst.Length;
            return n;
        }
    }
}

sealed class NullAudio : AudioOut
{
    public override bool Start() => false;
    public override void Stop() { }
}

// macOS: AudioQueue з трьома буферами по 20 мс; зворотний виклик — на внутрішньому потоці AudioQueue.
sealed class MacAudio : AudioOut
{
    const string AT = "/System/Library/Frameworks/AudioToolbox.framework/AudioToolbox";
    [StructLayout(LayoutKind.Sequential)]
    struct Asbd { public double SampleRate; public uint FormatID, FormatFlags, BytesPerPacket, FramesPerPacket, BytesPerFrame, ChannelsPerFrame, BitsPerChannel, Reserved; }
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate void OutCb(IntPtr user, IntPtr queue, IntPtr buffer);
    [DllImport(AT)] static extern int AudioQueueNewOutput(ref Asbd fmt, OutCb cb, IntPtr user, IntPtr runLoop, IntPtr mode, uint flags, out IntPtr queue);
    [DllImport(AT)] static extern int AudioQueueAllocateBuffer(IntPtr queue, uint size, out IntPtr buffer);
    [DllImport(AT)] static extern int AudioQueueEnqueueBuffer(IntPtr queue, IntPtr buffer, uint n, IntPtr descs);
    [DllImport(AT)] static extern int AudioQueueStart(IntPtr queue, IntPtr time);
    [DllImport(AT)] static extern int AudioQueueStop(IntPtr queue, bool immediate);
    [DllImport(AT)] static extern int AudioQueueDispose(IntPtr queue, bool immediate);
    IntPtr _q;
    OutCb? _cb;                       // тримаємо делегат, щоб збирач сміття його не прибрав
    const int Frames = Rate / 50;     // 20 мс
    readonly short[] _tmp = new short[Frames];
    public int LastError { get; private set; }

    public override bool Start()
    {
        if (_q != IntPtr.Zero) return true;
        var f = new Asbd { SampleRate = Rate, FormatID = 0x6C70636D /* 'lpcm' */, FormatFlags = 4 | 8 /* signed, packed */,
                           BytesPerPacket = 2, FramesPerPacket = 1, BytesPerFrame = 2, ChannelsPerFrame = 1, BitsPerChannel = 16 };
        _cb = Fill;
        int e = AudioQueueNewOutput(ref f, _cb, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, 0, out _q);
        if (e != 0) { LastError = e; _q = IntPtr.Zero; return false; }
        for (int i = 0; i < 3; i++)
        {
            if (AudioQueueAllocateBuffer(_q, Frames * 2, out var b) != 0) continue;
            Fill(IntPtr.Zero, _q, b); // спершу — тиша, далі звук
        }
        e = AudioQueueStart(_q, IntPtr.Zero);
        if (e != 0) { LastError = e; Stop(); return false; }
        return true;
    }

    void Fill(IntPtr user, IntPtr queue, IntPtr buffer)
    {
        Read(_tmp);
        // AudioQueueBuffer: UInt32 capacity @0, void* data @8, UInt32 byteSize @16
        IntPtr data = Marshal.ReadIntPtr(buffer, 8);
        Marshal.Copy(_tmp, 0, data, Frames);
        Marshal.WriteInt32(buffer, 16, Frames * 2);
        AudioQueueEnqueueBuffer(queue, buffer, 0, IntPtr.Zero);
    }

    public override void Stop()
    {
        if (_q == IntPtr.Zero) return;
        AudioQueueStop(_q, true);
        AudioQueueDispose(_q, true);
        _q = IntPtr.Zero;
    }
}

// Windows: waveOut, чотири буфери по 20 мс; окремий потік доливає ті, що програлися.
sealed class WinAudio : AudioOut
{
    [StructLayout(LayoutKind.Sequential)]
    struct WaveFormatEx { public ushort wFormatTag, nChannels; public uint nSamplesPerSec, nAvgBytesPerSec; public ushort nBlockAlign, wBitsPerSample, cbSize; }
    [StructLayout(LayoutKind.Sequential)]
    struct WaveHdr { public IntPtr lpData; public uint dwBufferLength, dwBytesRecorded; public IntPtr dwUser; public uint dwFlags, dwLoops; public IntPtr lpNext, reserved; }
    [DllImport("winmm.dll")] static extern int waveOutOpen(out IntPtr hwo, uint dev, ref WaveFormatEx fmt, IntPtr cb, IntPtr inst, uint flags);
    [DllImport("winmm.dll")] static extern int waveOutPrepareHeader(IntPtr hwo, IntPtr hdr, uint size);
    [DllImport("winmm.dll")] static extern int waveOutUnprepareHeader(IntPtr hwo, IntPtr hdr, uint size);
    [DllImport("winmm.dll")] static extern int waveOutWrite(IntPtr hwo, IntPtr hdr, uint size);
    [DllImport("winmm.dll")] static extern int waveOutReset(IntPtr hwo);
    [DllImport("winmm.dll")] static extern int waveOutClose(IntPtr hwo);
    const uint WHDR_DONE = 1;
    const int Frames = Rate / 50, NBuf = 4;
    IntPtr _h;
    readonly IntPtr[] _hdr = new IntPtr[NBuf], _data = new IntPtr[NBuf];
    Thread? _thr;
    volatile bool _run;
    readonly short[] _tmp = new short[Frames];
    public int LastError { get; private set; }

    public override bool Start()
    {
        if (_h != IntPtr.Zero) return true;
        var f = new WaveFormatEx { wFormatTag = 1, nChannels = 1, nSamplesPerSec = Rate, nAvgBytesPerSec = Rate * 2, nBlockAlign = 2, wBitsPerSample = 16 };
        int e = waveOutOpen(out _h, 0xFFFFFFFF, ref f, IntPtr.Zero, IntPtr.Zero, 0);
        if (e != 0) { LastError = e; _h = IntPtr.Zero; return false; }
        int hs = Marshal.SizeOf<WaveHdr>();
        for (int i = 0; i < NBuf; i++)
        {
            _data[i] = Marshal.AllocHGlobal(Frames * 2);
            _hdr[i] = Marshal.AllocHGlobal(hs);
            Marshal.StructureToPtr(new WaveHdr { lpData = _data[i], dwBufferLength = Frames * 2 }, _hdr[i], false);
            waveOutPrepareHeader(_h, _hdr[i], (uint)hs);
            Submit(i);
        }
        _run = true;
        _thr = new Thread(Loop) { IsBackground = true, Name = "audio", Priority = ThreadPriority.AboveNormal };
        _thr.Start();
        return true;
    }

    void Submit(int i)
    {
        Read(_tmp);
        Marshal.Copy(_tmp, 0, _data[i], Frames);
        var h = Marshal.PtrToStructure<WaveHdr>(_hdr[i]);
        h.dwFlags &= ~WHDR_DONE;
        Marshal.StructureToPtr(h, _hdr[i], false);
        waveOutWrite(_h, _hdr[i], (uint)Marshal.SizeOf<WaveHdr>());
    }

    void Loop()
    {
        while (_run)
        {
            for (int i = 0; i < NBuf; i++)
            {
                var h = Marshal.PtrToStructure<WaveHdr>(_hdr[i]);
                if ((h.dwFlags & WHDR_DONE) != 0) Submit(i);
            }
            Thread.Sleep(4);
        }
    }

    public override void Stop()
    {
        if (_h == IntPtr.Zero) return;
        _run = false;
        _thr?.Join(500);
        waveOutReset(_h);
        int hs = Marshal.SizeOf<WaveHdr>();
        for (int i = 0; i < NBuf; i++)
        {
            if (_hdr[i] != IntPtr.Zero) { waveOutUnprepareHeader(_h, _hdr[i], (uint)hs); Marshal.FreeHGlobal(_hdr[i]); _hdr[i] = IntPtr.Zero; }
            if (_data[i] != IntPtr.Zero) { Marshal.FreeHGlobal(_data[i]); _data[i] = IntPtr.Zero; }
        }
        waveOutClose(_h);
        _h = IntPtr.Zero;
    }
}
