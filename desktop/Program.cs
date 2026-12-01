using System;
using System.IO;
using System.Text;
using Avalonia;

namespace Efir;

static class Program
{
    [STAThread]
    static int Main(string[] args)
    {
        if (args.Length >= 2 && args[0] == "--streamdebug") return StreamDebug.Run(args[1]);
        if (args.Length >= 1 && args[0] == "--dsptest") { Console.Write(Demodulator.SelfTest()); return 0; }
        bool self = args.Length >= 2 && args[0] == "--selftest";
        bool ui = args.Length >= 3 && args[0] == "--uitest";
        // У віконного .exe на Windows консолі немає — режими перевірки ще й пишуть журнал у файл у теці результатів.
        string? dir = self ? (args.Length >= 3 ? args[2] : null) : ui ? args[2] : null;
        if (dir != null)
        {
            Directory.CreateDirectory(dir);
            var log = new StreamWriter(Path.Combine(dir, self ? "selftest.txt" : "uitest.txt"), false, new UTF8Encoding(false)) { AutoFlush = true };
            Console.SetOut(new Tee(Console.Out, log));
        }
        // Efir --selftest <порт> [тека] — перевірка зв'язку з платою без вікна
        if (self) return SelfTest.Run(args[1], dir);
        // Efir --uitest <порт> <тека> — автоперевірка вікна (знімки вікна в PNG, клацання по дзеркалу)
        if (ui) { MainWindow.UiTestPort = args[1]; MainWindow.UiTestDir = dir; }
        MainWindow.KeepAwakeState = KeepAwake.Start(); // без App Nap / EcoQoS: фоновий пульт не «засинає» посеред потоку
        BuildAvaloniaApp().StartWithClassicDesktopLifetime(args);
        return 0;
    }

    static AppBuilder BuildAvaloniaApp() => AppBuilder.Configure<App>()
        .UsePlatformDetect()
        .WithInterFont()
        .LogToTrace();

    // Писати і в консоль, і у файл.
    sealed class Tee : TextWriter
    {
        readonly TextWriter _a, _b;
        public Tee(TextWriter a, TextWriter b) { _a = a; _b = b; }
        public override Encoding Encoding => Encoding.UTF8;
        public override void Write(char c) { _a.Write(c); _b.Write(c); }
        public override void Write(string? s) { _a.Write(s); _b.Write(s); }
        public override void WriteLine(string? s) { _a.WriteLine(s); _b.WriteLine(s); }
        public override void Flush() { _a.Flush(); _b.Flush(); }
    }
}
