#!/bin/bash
# Встановити модуль-джерело ЕФІР у SDR++ (macOS): зібрати (якщо треба) і покласти .dylib у Plugins застосунку,
# щоб у SDR++ з'явилося джерело «ESP-SDR (serial)» — підключення до плати напряму, без моста.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
APP="$HERE/../../upstream/sdrpp/SDR++.app"
DYLIB="$HERE/build/espsdr_source/espsdr_source.dylib"
[ -f "$DYLIB" ] || { echo "Спершу зберіть: cmake -S $HERE -B $HERE/build && cmake --build $HERE/build"; exit 1; }
# у яку копію SDR++ класти (збірка проєкту або встановлений застосунок)
for A in "$APP" "/Applications/SDR++.app"; do [ -d "$A/Contents/Plugins" ] && { APP="$A"; break; }; done
cp "$DYLIB" "$APP/Contents/Plugins/espsdr_source.dylib"
echo "Скопійовано у $APP/Contents/Plugins/espsdr_source.dylib"

# шкала діапазонів у самому SDR++ (band plan «ЕФІР» + кольори типів під пристрій)
BP="$APP/Contents/Resources/bandplans"
[ -d "$BP" ] && { cp "$HERE/efir-bandplan.json" "$BP/efir.json"; echo "Band plan встановлено: $BP/efir.json"; }
CFG="$HOME/Library/Application Support/sdrpp/config.json"
if [ -f "$CFG" ] && command -v python3 >/dev/null; then
  cp "$CFG" "$CFG.efir-bak"
  python3 -I - "$CFG" <<'PY'
import json, io, sys
p = sys.argv[1]; c = json.load(io.open(p, encoding="utf-8"))
c.setdefault("bandColors", {}).update({
    "efir.gsm1800":"#6E96FFFF","efir.dect":"#5AD2AAFF","efir.mobup":"#5A78BEFF",
    "efir.sat":"#8C91A0FF","efir.3g4g":"#5ADC8CFF","efir.space":"#8C91A0FF",
    "efir.lte40":"#FFD246FF","efir.wifi":"#50D2EBFF","efir.lte738":"#FF9646FF",
    "efir.radar":"#FF78C8FF"})
c["bandPlan"] = "ЕФІР"; c["bandPlanEnabled"] = True
io.open(p, "w", encoding="utf-8").write(json.dumps(c, indent=4, ensure_ascii=False) + "\n")
print("config.json: обрано band plan «ЕФІР», додано кольори діапазонів")
PY
else
  echo "Увімкнути вручну: у Display → Band Plan вибрати «ЕФІР» (і ввімкнути показ)."
fi

echo "У SDR++: модуль завантажиться автоматично (modulesDirectory=../Plugins). Якщо ні — у config.json додайте"
echo '  "modules": ["espsdr_source"]  і  "moduleInstances": { "ESP-SDR": { "enabled": true, "module": "espsdr_source" } }'
echo "Потім у списку джерел вибрати «ESP-SDR (serial)», вказати порт плати й натиснути Play."
echo "На шкалі частот буде смуга «ЕФІР»: GSM1800, 3G/4G, LTE40, LTE7/38, Радари (кольори як на пристрої)."
