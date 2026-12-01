# ЕФІР — SDR-приймач і аналізатор Wi-Fi на ESP32-S3

**Програмно-визначений приймач 1,8–2,7 ГГц на недорогій платі ESP32-S3 з сенсорним екраном 2,8″ — без жодної додаткової
радіочастини.** Спектр і водоспад, панорама діапазону, прослуховування, налаштування й обслуговування мереж Wi-Fi, пошук
джерела перешкод, декодери Bluetooth LE, Zigbee/Thread, LoRa 2,4 ГГц і радіопультів nRF24 — пальцем на екрані, українською
чи англійською. Плюс програма «ЕФІР пульт» для комп'ютера (macOS, Windows).

🇺🇦 Українська · [🇬🇧 English](README.en.md)

<table>
<tr>
<td><img src="docs/screenshots/device/uk/01-home.png" width="260" alt="Головне меню"></td>
<td><img src="docs/screenshots/device/uk/02-spectrum.png" width="260" alt="Спектр і водоспад"></td>
<td><img src="docs/screenshots/device/uk/03-panorama.png" width="260" alt="Панорама 1840–2720 МГц"></td>
</tr>
<tr><td align="center">Головне меню</td><td align="center">Спектр і водоспад</td><td align="center">Панорама 1840–2720 МГц</td></tr>
</table>

## Як це працює
Модем Wi-Fi чипа ESP32-S3 уміє віддавати сирі IQ-відліки недокументованим відлагоджувальним шляхом — його знайшов проєкт
[ESP-SDR](https://github.com/ESPARGOS/esp-sdr) (ESPARGOS). ЕФІР бере цей механізм і робить з плати самостійний прилад:
знімки IQ по 16 380 відліків при 80, 40 чи 16 MS/s і безперервний потік до 250 kS/s, обробка на векторному блоці S3
(БПФ, фільтри, демодулятори), власний сенсорний інтерфейс, звук через кодек на динамік, запис на карту microSD.
Антена — та, що на модулі ESP32-S3; окремого радіомодуля не потрібно (зовнішні можна під'єднати — див. «Модулі»).

## Що вміє прилад
**Спектр і панорама**
- Спектр і водоспад з оглядом 80 / 40 / 16 МГц навколо будь-якої частоти **1840–2720 МГц**; маркер, пік, усереднення,
  автошкала, автоматичне чи ручне підсилення; «канали одним дотиком» (Wi-Fi 1/6/11/13, Bluetooth 37/38/39, Zigbee 11–26, nRF24).
- Панорама всього діапазону на одному екрані (11 вікон по 80 МГц) зі шкалою діапазонів (GSM1800, 3G/4G, LTE, Wi-Fi…) і
  перемикачем «Зайнятість діапазону» — яку частку часу кожна частота зайнята.

**Слухати**
- NFM / AM / WFM / CW на динамік, крок від 1 кГц, шумодав, свайп по спектру підстроює частоту; сканер розмовних сигналів.

**Wi-Fi — для того, хто налаштовує й обслуговує мережі** (прилад сам до мереж не під'єднується і нічого не змінює — слухає й радить)
- **Мережі навколо:** назва (і приховані), канал, сила словами, захист, стандарт, WPS; картка мережі з порадами
  (відкрита мережа, застарілий WEP/WPA, увімкнений WPS, канал не 1/6/11, 40 МГц у людному місці).
- **Канал для роутера:** зайнятість ефіру кожного каналу 1–13 і порада «канал 6».
- **Що заважає Wi-Fi:** класифікатор джерел у смузі 2,4 ГГц — сусідня мережа, постійний вузький передавач, широкий шум
  (мікрохвильова піч?), цифрове відео, Bluetooth і пульти; торкніться рядка — **Шукач** веде до джерела (рівень, ▲ ближче / ▼ далі, тон, світлодіод).
- **Сила сигналу моєї мережі:** одна мережа наживо — щоб знайти «мертві зони» й місце для роутера; «тихе» сканування без запитів.
- **Розумний дім:** куди дістає сигнал пристроїв Wi-Fi (Sonoff, Tuya, Shelly, ESPHome…) — виробник за адресою, сила, стеження з графіком і позначками місць.

**Декодер** (лише прийом)
- **Bluetooth LE:** реклама пристроїв — виробник, назва, сила, «можна підключитись»; безперервно (окреме ядро) чи знімками.
- **Zigbee / Thread (802.15.4):** тип кадру, мережа, від кого → кому, цілісність.
- **LoRa 2,4 ГГц:** чірпи (ExpressLRS тощо) — частота, ширина, SF, тривалість.
- **Радіопульти 2,4 ГГц** на nRF24L01+ і сумісних (Si24R1, BK2425) — формати ShockBurst і Enhanced ShockBurst, а також XN297,
  швидкості 250 кбіт/с, 1 і 2 Мбіт/с: адреса, код (дані), лічильник пакетів, підтвердження приймача, частоти; свіп у
  заданих межах 1840–2720 МГц. Пульт на іншому чипі — рядок «Невідомий передавач» із частотою й формою сигналу.

**Ще**
- **Картка пам'яті:** знімки IQ (`.CS8` + опис), знімки екрана (довгий дотик шапки), журнали мереж, каналів, перешкод, пультів;
  перегляд файлів на самому приладі.
- **Модулі** на штатних роз'ємах: SX127x / SX126x / SX1280, CC1101, nRF24L01+ (RadioLib), RX5808 (детектор відео 5,8 ГГц),
  тюнер 1,2 ГГц — див. [docs/МОДУЛІ.md](docs/МОДУЛІ.md).
- **Довідка на кожному екрані** («?» у шапці), описи простими словами, калібрування сенсора, батарея, мова — українська / English.
- **Комп'ютер по USB:** SDR++ напряму (модуль-джерело), Gqrx / GNU Radio / SDR# через міст rtl_tcp / SpyServer
  ([docs/SDRPP.md](docs/SDRPP.md), [docs/ПРЯМО-SDR++.md](docs/ПРЯМО-SDR++.md)), інструменти на Python (`tools/`).

### Екрани приладу
<table>
<tr>
<td><img src="docs/screenshots/device/uk/04-listen.png" width="260" alt="Слухати"></td>
<td><img src="docs/screenshots/device/uk/05-wifi.png" width="260" alt="Розділ Wi-Fi"></td>
<td><img src="docs/screenshots/device/uk/06-networks.png" width="260" alt="Мережі навколо"></td>
</tr>
<tr><td align="center">Слухати (NFM)</td><td align="center">Розділ Wi-Fi</td><td align="center">Мережі навколо*</td></tr>
<tr>
<td><img src="docs/screenshots/device/uk/07-channels.png" width="260" alt="Канал для роутера"></td>
<td><img src="docs/screenshots/device/uk/08-interference.png" width="260" alt="Перешкоди"></td>
<td><img src="docs/screenshots/device/uk/09-hunter.png" width="260" alt="Шукач"></td>
</tr>
<tr><td align="center">Канал для роутера</td><td align="center">Що заважає Wi-Fi</td><td align="center">Шукач передавача</td></tr>
<tr>
<td><img src="docs/screenshots/device/uk/10-decoder-ble.png" width="260" alt="Декодер Bluetooth"></td>
<td><img src="docs/screenshots/device/uk/12-smart-home.png" width="260" alt="Розумний дім"></td>
<td><img src="docs/screenshots/device/uk/13-card.png" width="260" alt="Картка пам'яті"></td>
</tr>
<tr><td align="center">Декодер · Bluetooth</td><td align="center">Розумний дім*</td><td align="center">Картка пам'яті</td></tr>
<tr>
<td><img src="docs/screenshots/device/uk/14-modules.png" width="260" alt="Модулі"></td>
<td><img src="docs/screenshots/device/uk/15-settings.png" width="260" alt="Налаштування"></td>
<td><img src="docs/screenshots/device/uk/16-help.png" width="260" alt="Довідка"></td>
</tr>
<tr><td align="center">Модулі</td><td align="center">Налаштування</td><td align="center">Довідка</td></tr>
</table>

\* назви мереж і кінці адрес на знімках приховано.

## Програма для комп'ютера «ЕФІР пульт»
Окрема програма з власним інтерфейсом (не дзеркало екрана): з плати бере потоки й знімки IQ, а спектр, водоспад, панораму
й аналіз рахує й малює сама. Вкладки: **Спектр** (поточний / середнє / максимум, водоспад, ~45 оновлень/с, керування мишею),
**Панорама** 1840–2720 МГц із зайнятістю, **Слухати** (NFM / AM / WFM / USB / LSB / CW, звук на динаміках комп'ютера),
**Мережі Wi-Fi** (карта каналів, таблиця, поради), **Моя мережа** (~13 оновлень/с, графік, позначки місць, тон),
**Перешкоди**, **Шукач**, **Декодер**, **Розумний дім**, **Картка** (файли з карти приладу), **Прилад** (усі налаштування).
macOS і Windows перевірені; збирається й під Linux (не перевірялось). Інтерфейс — українською.

<table>
<tr>
<td><img src="docs/screenshots/app/spectrum.png" width="400" alt="Спектр і водоспад"></td>
<td><img src="docs/screenshots/app/panorama.png" width="400" alt="Панорама"></td>
</tr>
<tr><td align="center">Спектр, водоспад, завантаженість каналів</td><td align="center">Панорама 1840–2720 МГц і зайнятість</td></tr>
<tr>
<td><img src="docs/screenshots/app/wifi-networks.png" width="400" alt="Мережі Wi-Fi"></td>
<td><img src="docs/screenshots/app/my-network.png" width="400" alt="Моя мережа"></td>
</tr>
<tr><td align="center">Мережі Wi-Fi: карта каналів і поради*</td><td align="center">Сила сигналу моєї мережі*</td></tr>
<tr>
<td><img src="docs/screenshots/app/interference.png" width="400" alt="Перешкоди"></td>
<td><img src="docs/screenshots/app/hunter.png" width="400" alt="Шукач"></td>
</tr>
<tr><td align="center">Перешкоди</td><td align="center">Шукач джерела</td></tr>
<tr>
<td><img src="docs/screenshots/app/listen.png" width="400" alt="Слухати"></td>
<td><img src="docs/screenshots/app/decoder.png" width="400" alt="Декодер"></td>
</tr>
<tr><td align="center">Слухати (USB)</td><td align="center">Декодер · Bluetooth</td></tr>
<tr>
<td><img src="docs/screenshots/app/smart-home.png" width="400" alt="Розумний дім"></td>
<td><img src="docs/screenshots/app/sd-card.png" width="400" alt="Картка"></td>
</tr>
<tr><td align="center">Розумний дім*</td><td align="center">Файли з карти пам'яті приладу</td></tr>
<tr>
<td><img src="docs/screenshots/app/device.png" width="400" alt="Прилад"></td>
<td><img src="docs/screenshots/app/windows-panorama.png" width="400" alt="Windows"></td>
</tr>
<tr><td align="center">Налаштування й стан приладу</td><td align="center">Те саме у Windows 11</td></tr>
</table>

## Чого не може (чесно)
- Сам чип приймає лише **1840–2720 МГц**. 5,8 ГГц (відео FPV), 1,2 ГГц, 433/868/915 МГц — лише зовнішніми модулями;
  FM-мовлення й авіадіапазон — ні (для них потрібен RTL-SDR).
- Широкосмугові сигнали (Wi-Fi, відео) видно **знімками по ~1 мс** — 80 MS/s безперервно з чипа не вивести; безперервно — до 250 kS/s.
- Рівні спектра — у дБ відносно повної шкали АЦП (дБFS), не в дБм (калібрування немає); сила мереж Wi-Fi — у дБм від драйвера.
- Пакет пульта на 250 кбіт/с, довший за ~1 мс, у знімок не вміщується. Модулі на живому залізі не перевірялись.
- **Лише приймання.** Передавання свідомо не реалізоване.

## Залізо
Плата **ES3C28P** (LCDWIKI, «2.8inch ESP32-S3 Display»): ESP32-S3 N16R8 (16 МБ флеш, 8 МБ PSRAM), IPS-екран 2,8″
320×240 (ILI9341V), ємнісний сенсор FT6336, аудіокодек ES8311 з підсилювачем і динаміком, слот microSD, RGB-світлодіод WS2812,
живлення від акумулятора. Більше нічого не потрібно; для інших діапазонів — модулі на роз'ємах P2/P3/P4 ([docs/МОДУЛІ.md](docs/МОДУЛІ.md)).

## Збірка й прошивка
**Прошивка** — ESP-IDF 5.5 (Windows, macOS, Linux):
```bash
cd firmware
idf.py -B build-es3c28p -DIDF_TARGET=esp32s3 -DSDKCONFIG=build-es3c28p/sdkconfig -DSDKCONFIG_DEFAULTS=sdkconfig.defaults.es3c28p build
idf.py -B build-es3c28p -p <порт> flash        # порт: COMx / /dev/cu.usbmodem… / /dev/ttyACM0
```
Після першого ввімкнення відкриється калібрування сенсора — торкніться позначок у чотирьох кутах. Якщо сенсор не
слухається — утримуйте BOOT під час заставки.

**Програма для комп'ютера** — .NET SDK 10:
```bash
python3 desktop/build.py            # для поточної системи → desktop/dist/
python3 desktop/build.py mac win    # кілька систем одразу
```

**Інструменти** (`tools/`, Python 3 + numpy + pyserial): `screen.py` (знімок екрана й дотики з комп'ютера), `capture.py`
(знімок IQ → спектр), `sdcard.py` (файли з карти без виймання), `stress.py`, `coredump.py`; хост-тести декодерів —
`bash tools/host_tests.sh`. Порт плати відкривайте з DTR/RTS = 0 (`tools/espsdr.py`) — інакше плата може перезапуститись.

## Документація
- [docs/ДЕКОДЕРИ.md](docs/ДЕКОДЕРИ.md) — декодери (Bluetooth, Zigbee, LoRa, пульти), як перевірені, межі.
- [docs/МОДУЛІ.md](docs/МОДУЛІ.md) — зовнішні модулі й підключення.
- [docs/КАРТКА.md](docs/КАРТКА.md) — карта пам'яті: файли, формати, команди.
- [docs/SDRPP.md](docs/SDRPP.md), [docs/ПРЯМО-SDR++.md](docs/ПРЯМО-SDR++.md) — SDR++, Gqrx, GNU Radio.
- [firmware/UPSTREAM-README.md](firmware/UPSTREAM-README.md) — опис оригінального ESP-SDR (інші плати й цілі ESP32).
- PDF: [docs/pdf/EFIR-uk.pdf](docs/pdf/EFIR-uk.pdf) · [docs/pdf/EFIR-en.pdf](docs/pdf/EFIR-en.pdf).

## Звідки що й ліцензія
Ліцензія — **GPL-3.0** ([LICENSE](LICENSE)). В основі — [ESP-SDR](https://github.com/ESPARGOS/esp-sdr) (ESPARGOS, GPL-3.0)
через порт CardputerADV-SDR (GPL-3.0): механізм IQ, кільце, БПФ/фільтри на S3, слухання й сканер.
Також: [esp-sdr-bridge](https://github.com/z2labs/esp-sdr-bridge) (GPL-3.0) — міст у SDR++; [RadioLib](https://github.com/jgromes/RadioLib) (MIT);
esp-dsp і esp_lcd_ili9341 (Apache-2.0); шрифти Roboto (Apache-2.0) і DejaVu Sans (Bitstream Vera).

Прилад лише слухає ефір. Користуйтесь ним відповідно до законів своєї країни щодо радіоприймання.
