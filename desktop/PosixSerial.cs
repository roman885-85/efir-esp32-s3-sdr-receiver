// PosixSerial — послідовний порт напряму через libc (macOS, Linux): open / poll / read / write, termios «raw», DTR і RTS
// знято одразу після відкриття. Навіщо: System.IO.Ports на macOS віддає потік лише ~100 КБ/с (порціями по ~1 КБ ~100
// разів на секунду), а запис посеред безперервного потоку до плати не доходить — SPEC не зупинявся (замір 01.12).
// Той самий порт через системні виклики (як pyserial) — 441 КБ/с і миттєва зупинка.
using System;
using System.Runtime.InteropServices;

namespace Efir;

public sealed class PosixSerial : IDisposable
{
    int _fd = -1;
    static bool Mac => OperatingSystem.IsMacOS();
    static int O_RDWR => 2;
    static int O_NOCTTY => Mac ? 0x20000 : 0x100;
    static int O_NONBLOCK => Mac ? 0x4 : 0x800;
    static ulong TIOCMBIC => Mac ? 0x8004746bUL : 0x5417UL;
    static ulong FIONREAD => Mac ? 0x4004667fUL : 0x541BUL;
    const int TIOCM_DTR = 0x002, TIOCM_RTS = 0x004;
    const short POLLIN = 1, POLLOUT = 4;

    [StructLayout(LayoutKind.Sequential)] struct PollFd { public int fd; public short events, revents; }
    [DllImport("libc", SetLastError = true)] static extern int open([MarshalAs(UnmanagedType.LPUTF8Str)] string path, int flags);
    [DllImport("libc", SetLastError = true)] static extern int close(int fd);
    [DllImport("libc", SetLastError = true)] static extern nint read(int fd, byte[] buf, nint count);
    [DllImport("libc", SetLastError = true, EntryPoint = "read")] static extern nint readp(int fd, IntPtr buf, nint count);
    [DllImport("libc", SetLastError = true)] static extern nint write(int fd, byte[] buf, nint count);
    [DllImport("libc", SetLastError = true)] static extern int tcgetattr(int fd, byte[] t);
    [DllImport("libc", SetLastError = true)] static extern int tcsetattr(int fd, int act, byte[] t);
    [DllImport("libc")] static extern void cfmakeraw(byte[] t);
    [DllImport("libc", SetLastError = true)] static extern int ioctl(int fd, ulong req, ref int arg);
    [DllImport("libc", SetLastError = true)] static extern int poll([In, Out] PollFd[] fds, uint n, int timeout);
    [DllImport("libc", SetLastError = true)] static extern int fcntl(int fd, int cmd, int arg);
    [DllImport("libc", SetLastError = true)] static extern int tcflush(int fd, int queue);

    public bool IsOpen => _fd >= 0;

    public void Open(string path)
    {
        int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (fd < 0)
        {
            int e = Marshal.GetLastWin32Error();
            if (e == 16 || e == 13) throw new UnauthorizedAccessException($"порт {path} зайнятий (busy/denied, errno {e})");
            throw new System.IO.IOException($"порт {path} не відкрився (errno {e})");
        }
        int lines = TIOCM_DTR | TIOCM_RTS;
        ioctl(fd, TIOCMBIC, ref lines);            // DTR/RTS вниз одразу (інакше Mac заганяє плату в завантажувач)
        var t = new byte[512];                      // struct termios (розмір різний на Mac/Linux — беремо із запасом)
        if (tcgetattr(fd, t) == 0) { cfmakeraw(t); tcsetattr(fd, 0, t); }
        ioctl(fd, TIOCMBIC, ref lines);
        _fd = fd;
    }

    public int Available()
    {
        if (_fd < 0) return 0;
        int n = 0;
        return ioctl(_fd, FIONREAD, ref n) == 0 ? n : 0;
    }

    // Прочитати, що є (до len байтів); чекати до timeoutMs, якщо нічого немає. 0 — тайм-аут.
    public int Read(byte[] buf, int off, int len, int timeoutMs)
    {
        if (_fd < 0) throw new InvalidOperationException("порт не відкрито");
        var p = new[] { new PollFd { fd = _fd, events = POLLIN } };
        int r = poll(p, 1, timeoutMs);
        if (r <= 0) return 0;
        if ((p[0].revents & ~POLLIN) != 0 && (p[0].revents & POLLIN) == 0) throw new System.IO.IOException("порт зник");
        var h = GCHandle.Alloc(buf, GCHandleType.Pinned);
        try
        {
            nint got = readp(_fd, h.AddrOfPinnedObject() + off, len);
            if (got < 0)
            {
                int e = Marshal.GetLastWin32Error();
                if (e == 35 || e == 11) return 0; // EAGAIN
                throw new System.IO.IOException($"читання порту: errno {e}");
            }
            if (got == 0) throw new System.IO.IOException("порт зник");
            return (int)got;
        }
        finally { h.Free(); }
    }

    public void Write(byte[] data)
    {
        if (_fd < 0) throw new InvalidOperationException("порт не відкрито");
        int off = 0;
        var t0 = DateTime.UtcNow;
        while (off < data.Length)
        {
            var part = off == 0 ? data : data[off..];
            nint w = write(_fd, part, part.Length);
            if (w > 0) { off += (int)w; continue; }
            int e = Marshal.GetLastWin32Error();
            if (w < 0 && e != 35 && e != 11) throw new System.IO.IOException($"запис у порт: errno {e}");
            if ((DateTime.UtcNow - t0).TotalSeconds > 2) throw new TimeoutException("порт не приймає запис");
            var p = new[] { new PollFd { fd = _fd, events = POLLOUT } };
            poll(p, 1, 20);
        }
    }

    public void Close()
    {
        if (_fd >= 0) { close(_fd); _fd = -1; }
    }

    public void Dispose() => Close();
}
