#!/bin/bash
# Хост-тести двигунів декодерів на комп'ютері (без плати): збирає й проганяє blec (BLE безперервно, на записах docs/iq),
# zig (802.15.4 з модулятором), lora24 (чірпи LoRa 2,4), ook (пульти PT2262/EV1527), nrf (пульти 2,4 ГГц: синтетичні
# nRF24 / Enhanced ShockBurst / XN297 і записи пульта Si24R1 користувача docs/iq/rc-si24r1). Вихід ≠ 0 — є помилки.
# Записи docs/iq у git не йдуть (.gitignore, 22 МБ) — без них відповідні перевірки пропускаються.
# host_tests.sh [тека для збірок]
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:-${TMPDIR:-/tmp}/esp-sdr-host-tests}"
S="$ROOT/firmware/main/boards/es3c28p"; T="$ROOT/tools"
mkdir -p "$OUT"; fails=0
run() { echo "=== $1 ==="; shift; "$@" || fails=$((fails + 1)); }
cc -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter -o "$OUT/blec" "$T/blec_host_test.c" "$S/blec.c" "$S/ble.c" -lm || exit 2
cc -O2 -std=c99 -Wall -Wextra -o "$OUT/zig" "$T/zig_host_test.c" "$S/zig.c" -lm || exit 2
cc -O2 -std=c99 -Wall -Wextra -o "$OUT/lora24" "$T/lora24_host_test.c" "$S/lora24.c" -lm || exit 2
cc -O2 -std=c99 -Wall -Wextra -o "$OUT/ook" "$T/ook_host_test.c" "$S/ook.c" || exit 2
cc -O2 -std=c99 -Wall -Wextra -o "$OUT/nrf" "$T/nrf_host_test.c" "$S/nrf.c" -lm || exit 2
if [ -f "$ROOT/docs/iq/ble-2479.cs8" ]; then
    run "blec: запис ble-2479 (канал 39), має бути 5 пакетів" bash -c "\"$OUT/blec\" \"$ROOT/docs/iq/ble-2479.cs8\" 39 | tail -1 | grep -q 'CRC: 5'"
    echo "--- розстроювання (пакетів за зсуву гетеродина):"; "$OUT/blec" "$ROOT/docs/iq/ble-2479.cs8" 39 0 50 100 -50 -100 -150 -200 | tail -8
else echo "blec: нема docs/iq/ble-2479.cs8 — пропущено"; fi
run "zig" "$OUT/zig"
run "lora24" "$OUT/lora24"
run "ook" "$OUT/ook"
run "nrf: синтетичні пакети nRF24 / Enhanced ShockBurst / XN297" "$OUT/nrf"
if [ -d "$ROOT/docs/iq/rc-si24r1" ]; then
    run "nrf: тестовий пульт Si24R1 (знімки 2410 МГц, 01.12) — ≥ 9 пакетів, хибних 0" env NMIN=9 "$OUT/nrf" "$ROOT"/docs/iq/rc-si24r1/*.cs8
else echo "nrf: нема docs/iq/rc-si24r1 — пропущено"; fi
if [ -f "$ROOT/docs/iq/ble-2479.cs8" ]; then
    run "nrf: записи Bluetooth docs/iq/ble-* — жодного хибного пульта" env NMIN=0 "$OUT/nrf" "$ROOT"/docs/iq/ble-*.cs8
fi
echo "=== разом: $([ $fails = 0 ] && echo 'усе гаразд' || echo "помилок у $fails тестах")"
exit $fails
