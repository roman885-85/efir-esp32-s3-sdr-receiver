# EFIR — SDR receiver and Wi-Fi analyzer on an ESP32-S3

**A 1.8–2.7 GHz software-defined receiver on an inexpensive ESP32-S3 board with a 2.8″ touch screen — no extra radio
hardware at all.** Spectrum and waterfall, a band panorama, listening, tools to set up and maintain Wi-Fi networks, hunting
down interference sources, decoders for Bluetooth LE, Zigbee/Thread, 2.4 GHz LoRa and nRF24 radio remotes — all by finger on
the screen, in English or Ukrainian. Plus the "EFIR pult" desktop app (macOS, Windows).

[🇺🇦 Українська](README.md) · 🇬🇧 English

<table>
<tr>
<td><img src="docs/screenshots/device/en/01-home.png" width="260" alt="Home"></td>
<td><img src="docs/screenshots/device/en/02-spectrum.png" width="260" alt="Spectrum and waterfall"></td>
<td><img src="docs/screenshots/device/en/03-panorama.png" width="260" alt="Panorama 1840–2720 MHz"></td>
</tr>
<tr><td align="center">Home</td><td align="center">Spectrum and waterfall</td><td align="center">Panorama 1840–2720 MHz</td></tr>
</table>

## How it works
The Wi-Fi modem of the ESP32-S3 can hand out raw IQ samples through an undocumented debug path, discovered by the
[ESP-SDR](https://github.com/ESPARGOS/esp-sdr) project (ESPARGOS). EFIR builds on that mechanism and turns the board into a
standalone instrument: IQ snapshots of 16,380 samples at 80, 40 or 16 MS/s and a continuous stream of up to 250 kS/s,
processing on the S3 vector unit (FFT, filters, demodulators), its own touch interface, audio through the codec to the speaker,
recording to a microSD card. The antenna is the one on the ESP32-S3 module; no separate radio is needed (external modules can be
attached — see Modules).

## What the device does
**Spectrum and panorama**
- Spectrum and waterfall with an 80 / 40 / 16 MHz span around any frequency in **1840–2720 MHz**; marker, peak, averaging,
  auto scale, automatic or manual gain; one-tap channels (Wi-Fi 1/6/11/13, Bluetooth 37/38/39, Zigbee 11–26, nRF24).
- A panorama of the whole range on one screen (11 windows of 80 MHz) with a band ruler (GSM1800, 3G/4G, LTE, Wi-Fi…) and an
  "Occupancy" switch — the share of time each frequency is busy.

**Listen**
- NFM / AM / WFM / CW to the speaker, steps from 1 kHz, squelch, swipe the spectrum to fine-tune; a scanner for voice signals.

**Wi-Fi — for whoever sets up and maintains networks** (the device never joins a network or changes anything — it listens and advises)
- **Networks around:** name (hidden ones too), channel, strength in words, security, standard, WPS; a network card with advice
  (open network, outdated WEP/WPA, WPS enabled, channel other than 1/6/11, 40 MHz in a crowded place).
- **Pick a channel for the router:** airtime of every channel 1–13 and advice such as "channel 6".
- **What disturbs Wi-Fi:** an interference classifier for the 2.4 GHz band — neighbouring network, steady narrow transmitter,
  wideband noise (microwave oven?), digital video, Bluetooth and remotes; tap a row and the **Hunter** leads you to the source
  (level, ▲ closer / ▼ farther, tone, LED).
- **My network signal:** one network live — to find dead zones and a spot for the router; a "quiet" passive scan.
- **Smart home:** how far Wi-Fi devices reach (Sonoff, Tuya, Shelly, ESPHome…) — maker by address, strength, tracking with a graph and place marks.

**Decoder** (receive only)
- **Bluetooth LE:** device advertising — maker, name, strength, "connectable"; continuous (a dedicated core) or snapshots.
- **Zigbee / Thread (802.15.4):** frame type, network, from → to, integrity.
- **LoRa 2.4 GHz:** chirps (ExpressLRS etc.) — frequency, bandwidth, SF, duration.
- **2.4 GHz radio remotes** on nRF24L01+ and compatibles (Si24R1, BK2425) — ShockBurst and Enhanced ShockBurst formats, plus
  XN297, at 250 kbit/s, 1 and 2 Mbit/s: address, code (data), packet counter, receiver acknowledgements, frequencies; a sweep
  within user-set limits of 1840–2720 MHz. A remote on another chip shows as "Unknown transmitter" with its frequency and signal shape.

**More**
- **Memory card:** IQ snapshots (`.CS8` + description), screenshots (long press on the title bar), logs of networks, channels,
  interference and remotes; files can be viewed on the device itself.
- **Modules** on the stock connectors: SX127x / SX126x / SX1280, CC1101, nRF24L01+ (RadioLib), RX5808 (5.8 GHz video
  detector), 1.2 GHz tuner — see [docs/МОДУЛІ.md](docs/МОДУЛІ.md) (Ukrainian).
- **Help on every screen** ("?" in the title bar), plain-language descriptions, touch calibration, battery, language — English / Українська.
- **Computer over USB:** SDR++ directly (a source module), Gqrx / GNU Radio / SDR# through an rtl_tcp / SpyServer bridge
  ([docs/SDRPP.md](docs/SDRPP.md), [docs/ПРЯМО-SDR++.md](docs/ПРЯМО-SDR++.md), Ukrainian), Python tools (`tools/`).

### Device screens
<table>
<tr>
<td><img src="docs/screenshots/device/en/04-listen.png" width="260" alt="Listen"></td>
<td><img src="docs/screenshots/device/en/05-wifi.png" width="260" alt="Wi-Fi section"></td>
<td><img src="docs/screenshots/device/en/06-networks.png" width="260" alt="Networks around"></td>
</tr>
<tr><td align="center">Listen (NFM)</td><td align="center">Wi-Fi section</td><td align="center">Networks around*</td></tr>
<tr>
<td><img src="docs/screenshots/device/en/07-channels.png" width="260" alt="Channel for the router"></td>
<td><img src="docs/screenshots/device/en/08-interference.png" width="260" alt="Interference"></td>
<td><img src="docs/screenshots/device/en/09-hunter.png" width="260" alt="Hunter"></td>
</tr>
<tr><td align="center">Channel for the router</td><td align="center">What disturbs Wi-Fi</td><td align="center">Transmitter hunter</td></tr>
<tr>
<td><img src="docs/screenshots/device/en/10-decoder-ble.png" width="260" alt="Bluetooth decoder"></td>
<td><img src="docs/screenshots/device/en/12-smart-home.png" width="260" alt="Smart home"></td>
<td><img src="docs/screenshots/device/en/13-card.png" width="260" alt="SD card"></td>
</tr>
<tr><td align="center">Decoder · Bluetooth</td><td align="center">Smart home*</td><td align="center">SD card</td></tr>
<tr>
<td><img src="docs/screenshots/device/en/14-modules.png" width="260" alt="Modules"></td>
<td><img src="docs/screenshots/device/en/15-settings.png" width="260" alt="Settings"></td>
<td><img src="docs/screenshots/device/en/16-help.png" width="260" alt="Help"></td>
</tr>
<tr><td align="center">Modules</td><td align="center">Settings</td><td align="center">Help</td></tr>
</table>

\* network names and address tails are hidden on the screenshots.

## Desktop app "EFIR pult"
A separate program with its own interface (not a screen mirror): it takes streams and IQ snapshots from the board and computes
and draws the spectrum, waterfall, panorama and analysis itself. Tabs: **Spectrum** (current / average / max, waterfall, ~45 updates/s,
mouse control), **Panorama** 1840–2720 MHz with occupancy, **Listen** (NFM / AM / WFM / USB / LSB / CW, sound on the computer's
speakers), **Wi-Fi networks** (channel map, table, advice), **My network** (~13 updates/s, graph, place marks, tone),
**Interference**, **Hunter**, **Decoder**, **Smart home**, **SD card** (files from the device's card), **Device** (all settings).
Tested on macOS and Windows; it also builds for Linux (untested). The app's interface is in Ukrainian.

<table>
<tr>
<td><img src="docs/screenshots/app/spectrum.png" width="400" alt="Spectrum and waterfall"></td>
<td><img src="docs/screenshots/app/panorama.png" width="400" alt="Panorama"></td>
</tr>
<tr><td align="center">Spectrum, waterfall, channel airtime</td><td align="center">Panorama 1840–2720 MHz and occupancy</td></tr>
<tr>
<td><img src="docs/screenshots/app/wifi-networks.png" width="400" alt="Wi-Fi networks"></td>
<td><img src="docs/screenshots/app/my-network.png" width="400" alt="My network"></td>
</tr>
<tr><td align="center">Wi-Fi networks: channel map and advice*</td><td align="center">My network signal strength*</td></tr>
<tr>
<td><img src="docs/screenshots/app/interference.png" width="400" alt="Interference"></td>
<td><img src="docs/screenshots/app/hunter.png" width="400" alt="Hunter"></td>
</tr>
<tr><td align="center">Interference</td><td align="center">Source hunter</td></tr>
<tr>
<td><img src="docs/screenshots/app/listen.png" width="400" alt="Listen"></td>
<td><img src="docs/screenshots/app/decoder.png" width="400" alt="Decoder"></td>
</tr>
<tr><td align="center">Listen (USB)</td><td align="center">Decoder · Bluetooth</td></tr>
<tr>
<td><img src="docs/screenshots/app/smart-home.png" width="400" alt="Smart home"></td>
<td><img src="docs/screenshots/app/sd-card.png" width="400" alt="SD card"></td>
</tr>
<tr><td align="center">Smart home*</td><td align="center">Files from the device's memory card</td></tr>
<tr>
<td><img src="docs/screenshots/app/device.png" width="400" alt="Device"></td>
<td><img src="docs/screenshots/app/windows-panorama.png" width="400" alt="Windows"></td>
</tr>
<tr><td align="center">Device settings and status</td><td align="center">The same on Windows 11</td></tr>
</table>

## What it cannot do (honestly)
- The chip itself receives only **1840–2720 MHz**. 5.8 GHz (FPV video), 1.2 GHz, 433/868/915 MHz — only with external modules;
  FM broadcast and the airband — no (use an RTL-SDR for those).
- Wideband signals (Wi-Fi, video) are seen in **~1 ms snapshots** — 80 MS/s cannot be streamed out of the chip; continuously — up to 250 kS/s.
- Spectrum levels are in dB relative to ADC full scale (dBFS), not dBm (no calibration); Wi-Fi network strength is in dBm from the driver.
- A 250 kbit/s remote packet longer than ~1 ms does not fit into a snapshot. The modules have not been tested on live hardware.
- **Receive only.** Transmitting is deliberately not implemented.

## Hardware
The **ES3C28P** board (LCDWIKI "2.8inch ESP32-S3 Display"): ESP32-S3 N16R8 (16 MB flash, 8 MB PSRAM), 2.8″ 320×240 IPS screen
(ILI9341V), FT6336 capacitive touch, ES8311 audio codec with amplifier and speaker, microSD slot, WS2812 RGB LED, battery
power. Nothing else is needed; for other bands — modules on the P2/P3/P4 connectors ([docs/МОДУЛІ.md](docs/МОДУЛІ.md)).

## Build and flash
**Firmware** — ESP-IDF 5.5 (Windows, macOS, Linux):
```bash
cd firmware
idf.py -B build-es3c28p -DIDF_TARGET=esp32s3 -DSDKCONFIG=build-es3c28p/sdkconfig -DSDKCONFIG_DEFAULTS=sdkconfig.defaults.es3c28p build
idf.py -B build-es3c28p -p <port> flash        # port: COMx / /dev/cu.usbmodem… / /dev/ttyACM0
```
On the first start, touch calibration opens — tap the marks in the four corners. If the touch does not respond at all, hold
BOOT during the splash screen.

**Desktop app** — .NET SDK 10:
```bash
python3 desktop/build.py            # for the current OS → desktop/dist/
python3 desktop/build.py mac win    # several systems at once
```

**Tools** (`tools/`, Python 3 + numpy + pyserial): `screen.py` (screenshots and taps from the computer), `capture.py`
(IQ snapshot → spectrum), `sdcard.py` (files from the card without removing it), `stress.py`, `coredump.py`; decoder host
tests — `bash tools/host_tests.sh`. Open the board's port with DTR/RTS = 0 (`tools/espsdr.py`), otherwise the board may reset.

## Documentation
The detailed documents are in Ukrainian:
- [docs/ДЕКОДЕРИ.md](docs/ДЕКОДЕРИ.md) — decoders (Bluetooth, Zigbee, LoRa, remotes), how they were tested, limits.
- [docs/МОДУЛІ.md](docs/МОДУЛІ.md) — external modules and wiring.
- [docs/КАРТКА.md](docs/КАРТКА.md) — memory card: files, formats, commands.
- [docs/SDRPP.md](docs/SDRPP.md), [docs/ПРЯМО-SDR++.md](docs/ПРЯМО-SDR++.md) — SDR++, Gqrx, GNU Radio.
- [firmware/UPSTREAM-README.md](firmware/UPSTREAM-README.md) — the original ESP-SDR description (other boards and ESP32 targets), English.
- PDF: [docs/pdf/EFIR-en.pdf](docs/pdf/EFIR-en.pdf) · [docs/pdf/EFIR-uk.pdf](docs/pdf/EFIR-uk.pdf).

## Credits and license
License — **GPL-3.0** ([LICENSE](LICENSE)). Built on [ESP-SDR](https://github.com/ESPARGOS/esp-sdr) (ESPARGOS, GPL-3.0) via the
CardputerADV-SDR port (GPL-3.0): the IQ mechanism, ring buffer, FFT/filters on the S3, listening and scanner.
Also: [esp-sdr-bridge](https://github.com/z2labs/esp-sdr-bridge) (GPL-3.0) — the bridge to SDR++; [RadioLib](https://github.com/jgromes/RadioLib) (MIT);
esp-dsp and esp_lcd_ili9341 (Apache-2.0); fonts Roboto (Apache-2.0) and DejaVu Sans (Bitstream Vera).

The device only listens. Use it in accordance with your country's laws on radio reception.
