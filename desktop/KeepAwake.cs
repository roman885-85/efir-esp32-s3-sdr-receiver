// Не давати системі «приспати» пульт, коли його вікно заховане за іншими: macOS App Nap розтягує таймери й очікування
// (poll/Sleep) до ~10 с — потік із плати замирає, вікно не відповідає (знайдено 01.12 автоперевіркою: зупинки рівно по
// 10,5 с, лише коли вікно перекрите). Windows 11 так само пригальмовує фонові процеси (EcoQoS). Вимикаємо обидва.
using System;
using System.Runtime.InteropServices;

namespace Efir;

static class KeepAwake
{
    static IntPtr _activity;   // macOS: токен NSProcessInfo beginActivity (тримаємо до кінця роботи)

    public static string Start()
    {
        try
        {
            if (OperatingSystem.IsMacOS()) return Mac();
            if (OperatingSystem.IsWindows()) return Win();
        }
        catch (Exception e) { return "не вдалося: " + e.Message; }
        return "не потрібно";
    }

    // ---- macOS: [[NSProcessInfo processInfo] beginActivityWithOptions:… reason:…] ----
    const string ObjC = "/usr/lib/libobjc.dylib";
    [DllImport(ObjC)] static extern IntPtr objc_getClass([MarshalAs(UnmanagedType.LPUTF8Str)] string name);
    [DllImport(ObjC)] static extern IntPtr sel_registerName([MarshalAs(UnmanagedType.LPUTF8Str)] string name);
    [DllImport(ObjC, EntryPoint = "objc_msgSend")] static extern IntPtr Msg(IntPtr recv, IntPtr sel);
    [DllImport(ObjC, EntryPoint = "objc_msgSend")] static extern IntPtr MsgStr(IntPtr recv, IntPtr sel, [MarshalAs(UnmanagedType.LPUTF8Str)] string s);
    [DllImport(ObjC, EntryPoint = "objc_msgSend")] static extern IntPtr MsgOptsReason(IntPtr recv, IntPtr sel, ulong options, IntPtr reason);

    static string Mac()
    {
        // NSActivityUserInitiatedAllowingIdleSystemSleep (0x00EFFFFF) | NSActivityLatencyCritical (0xFF00000000):
        // без App Nap і без розтягування таймерів; сну всієї системи не забороняємо.
        const ulong opts = 0x00EFFFFFUL | 0xFF00000000UL;
        var pi = Msg(objc_getClass("NSProcessInfo"), sel_registerName("processInfo"));
        var reason = MsgStr(objc_getClass("NSString"), sel_registerName("stringWithUTF8String:"), "ЕФІР: приймання з плати в реальному часі");
        _activity = MsgOptsReason(pi, sel_registerName("beginActivityWithOptions:reason:"), opts, reason);
        if (_activity == IntPtr.Zero) return "App Nap: не вимкнено";
        Msg(_activity, sel_registerName("retain"));
        return "App Nap вимкнено";
    }

    // ---- Windows 11: SetProcessInformation(ProcessPowerThrottling) — вимкнути пригальмовування й грубий таймер ----
    [StructLayout(LayoutKind.Sequential)] struct PowerThrottling { public uint Version, ControlMask, StateMask; }
    [DllImport("kernel32.dll")] static extern IntPtr GetCurrentProcess();
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool SetProcessInformation(IntPtr h, int cls, ref PowerThrottling info, uint size);

    static string Win()
    {
        var st = new PowerThrottling { Version = 1, ControlMask = 0x1 | 0x4, StateMask = 0 }; // EXECUTION_SPEED | IGNORE_TIMER_RESOLUTION → вимкнено
        bool ok = SetProcessInformation(GetCurrentProcess(), 4 /* ProcessPowerThrottling */, ref st, (uint)Marshal.SizeOf<PowerThrottling>());
        return ok ? "пригальмовування фону вимкнено" : $"пригальмовування: код {Marshal.GetLastWin32Error()}";
    }
}
