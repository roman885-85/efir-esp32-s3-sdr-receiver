#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Збирає настільний пульт «ЕФІР пульт» (Avalonia/.NET) на будь-якій системі: macOS, Windows, Linux.

    python3 desktop/build.py                 # для поточної системи
    python3 desktop/build.py mac win linux   # кілька одразу (перехресна збірка .NET це дозволяє)
    python3 desktop/build.py --out ДЕ win    # інша тека результату (типово desktop/dist)

Результат — самодостатні файли (усередині і .NET, і бібліотеки — на цільовому комп'ютері нічого ставити не треба):
    mac   → «ЕФІР пульт.app» (osx-x64; на Apple Silicon — через Rosetta)
    win   → «ЕФІР пульт.exe» (win-x64, Windows 10/11)
    linux → «efir-pult» (linux-x64; збирається, але не перевірявся)
Потрібен .NET SDK 10: https://dotnet.microsoft.com/download (або змінна DOTNET — шлях до dotnet)."""
import os, platform, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
NAME = "ЕФІР пульт"
RID = {"mac": "osx-x64", "win": "win-x64", "linux": "linux-x64"}


def dotnet():
    for c in (os.environ.get("DOTNET"), shutil.which("dotnet"), os.path.expanduser("~/.dotnet/dotnet"),
              os.path.expanduser("~/.dotnet/dotnet.exe")):
        if c and os.path.isfile(c):
            return c
    sys.exit("Не знайдено .NET SDK 10 (dotnet). Встановіть: https://dotnet.microsoft.com/download")


def publish(dn, target, out):
    pub = os.path.join(HERE, ".publish", target)
    shutil.rmtree(pub, ignore_errors=True)
    subprocess.run([dn, "publish", os.path.join(HERE, "Efir.csproj"), "-c", "Release", "-r", RID[target],
                    "--self-contained", "true", "-p:PublishSingleFile=true", "-p:IncludeNativeLibrariesForSelfExtract=true",
                    "-p:DebugType=none", "-o", pub, "-v", "q"], check=True)
    if target == "mac":
        app = os.path.join(out, NAME + ".app")
        shutil.rmtree(app, ignore_errors=True)
        os.makedirs(os.path.join(app, "Contents", "MacOS")); os.makedirs(os.path.join(app, "Contents", "Resources"))
        shutil.copy2(os.path.join(pub, "Efir"), os.path.join(app, "Contents", "MacOS", "Efir"))
        shutil.copy2(os.path.join(HERE, "Resources", "AppIcon.icns"), os.path.join(app, "Contents", "Resources", "AppIcon.icns"))
        with open(os.path.join(app, "Contents", "Info.plist"), "w", encoding="utf-8") as f:
            f.write(f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleName</key><string>{NAME}</string>
  <key>CFBundleDisplayName</key><string>{NAME}</string>
  <key>CFBundleIdentifier</key><string>ua.efir.desktop</string>
  <key>CFBundleShortVersionString</key><string>1.0</string>
  <key>CFBundleVersion</key><string>1.0</string>
  <key>CFBundleExecutable</key><string>Efir</string>
  <key>CFBundleIconFile</key><string>AppIcon</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>LSMinimumSystemVersion</key><string>10.15</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSAppSleepDisabled</key><true/>
</dict></plist>
""")
        if shutil.which("codesign"):  # підпис без сертифіката: macOS не скаже, що застосунок «пошкоджений»
            subprocess.run(["codesign", "--force", "--deep", "-s", "-", app], capture_output=True)
        res = app
    elif target == "win":
        res = os.path.join(out, NAME + ".exe"); shutil.copy2(os.path.join(pub, "Efir.exe"), res)
    else:
        res = os.path.join(out, "efir-pult"); shutil.copy2(os.path.join(pub, "Efir"), res); os.chmod(res, 0o755)
    shutil.rmtree(pub, ignore_errors=True)
    print("✓", res)


def main():
    args = sys.argv[1:]
    out = os.path.join(HERE, "dist")
    if "--out" in args:
        i = args.index("--out"); out = os.path.abspath(args[i + 1]); del args[i:i + 2]
    here_os = {"Darwin": "mac", "Windows": "win"}.get(platform.system(), "linux")
    targets = args or [here_os]
    bad = [t for t in targets if t not in RID]
    if bad:
        sys.exit("Невідома система: %s (можна: mac, win, linux)" % ", ".join(bad))
    os.makedirs(out, exist_ok=True)
    dn = dotnet()
    for t in targets:
        publish(dn, t, out)
    shutil.rmtree(os.path.join(HERE, ".publish"), ignore_errors=True)
    print("Готово:", out)


if __name__ == "__main__":
    main()
