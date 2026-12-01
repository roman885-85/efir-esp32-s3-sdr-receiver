// Налаштування пульта між запусками (не приладу): «моя мережа», тон, тихе стеження, останній порт.
// Файл — settings.json у теці користувача (Mac: ~/Library/Application Support/EFIR, Windows: %APPDATA%\EFIR).
using System;
using System.IO;
using System.Text.Json;

namespace Efir;

public sealed class AppSettings
{
    public string? MyBssid { get; set; }
    public string? MySsid { get; set; }
    public int MyChannel { get; set; }
    public bool TrackPassive { get; set; }
    public bool ToneOn { get; set; }
    public string? LastPort { get; set; }

    static string PathOf() => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "EFIR", "settings.json");

    public static AppSettings Load()
    {
        try { return JsonSerializer.Deserialize<AppSettings>(File.ReadAllText(PathOf())) ?? new AppSettings(); }
        catch { return new AppSettings(); }
    }

    public void Save()
    {
        try
        {
            var p = PathOf();
            Directory.CreateDirectory(Path.GetDirectoryName(p)!);
            File.WriteAllText(p, JsonSerializer.Serialize(this, new JsonSerializerOptions { WriteIndented = true }));
        }
        catch { }
    }
}
