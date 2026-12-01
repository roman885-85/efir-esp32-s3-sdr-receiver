#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Генерує firmware/main/boards/es3c28p/texts.h: описи розділів простими словами (uk/en) і підказки під рядками меню.
Описи переносяться по словах на пристрої; «\n\n» — новий абзац, рядок, що починається з «• », — пункт списку."""
import os
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "..", "firmware", "main", "boards", "es3c28p", "texts.h")

TX = [
("TX_SPEC",
"СПЕКТР — що звучить в ефірі просто зараз.\n\n"
"Графік угорі показує радіосигнали поруч: чим вища «гора», тим сильніший сигнал на цій частоті. Нижче — «водоспад»: та сама картина в часі, нові рядки з'являються згори, яскраві кольори — сильні сигнали. Так видно навіть короткі сплески.\n\n"
"Як користуватись:\n"
"• торкніться графіка — з'явиться маркер, внизу буде частота й сила сигналу під пальцем;\n"
"• утримуйте палець на графіку — приймач перейде на цю частоту;\n"
"• проведіть пальцем уліво чи вправо — пересунете вікно частот;\n"
"• ◀ ▶ — крок униз чи вгору;\n"
"• «Ще…» → «Канали одним дотиком» — одразу на канал Wi-Fi (1, 6, 11, 13), рекламний канал Bluetooth (37, 38, 39), Zigbee чи пульта nRF24, без вводу частоти;\n"
"• «Слухати» — увімкнути звук з частоти маркера;\n"
"• «Ще…» — крок кнопок ◀ ▶ і ширина огляду (перемикачами з усіма варіантами), підсилення (повзунком), введення частоти цифрами, Панорама, Шукач, Канали, «Налаштування приймача» й «Головне меню».\n\n"
"Без маркера внизу — найсильніший сигнал («пік»). Власні завади плати — вузькі лінії на кратних 40 МГц (кварц: 2400, 2440, 2480) і кратних 48 МГц (тактова USB: 2448, 2016, 2688 тощо) — пік оминає, на графіку вони лишаються.\n\n"
"Приймач плати чує 1840–2720 МГц: Wi-Fi і Bluetooth 2,4 ГГц, мобільний зв'язок LTE, бездротові камери, пульти й дрони цього діапазону.",
"SPECTRUM — what is on the air right now.\n\n"
"The graph on top shows radio signals nearby: the higher the peak, the stronger the signal at that frequency. Below is the waterfall: the same picture over time, new lines appear at the top, bright colours are strong signals. Even short bursts become visible.\n\n"
"How to use:\n"
"• tap the graph to place a marker; the frequency and strength under your finger appear below;\n"
"• hold your finger on the graph to retune to that frequency;\n"
"• swipe left or right to move the frequency window;\n"
"• ◀ ▶ step down or up;\n"
"• More… → Channel presets — straight to a Wi-Fi channel (1, 6, 11, 13), a Bluetooth advertising channel (37, 38, 39), Zigbee or an nRF24 remote channel, no typing;\n"
"• Listen plays the signal at the marker on the speaker;\n"
"• More… — the ◀ ▶ step and view width (switches with every option visible), gain (slider), typing a frequency, Panorama, Hunt, Channels, Receiver settings and Home screen.\n\n"
"Without a marker, the bottom line shows the strongest signal (peak). The board's own interference — narrow lines at multiples of 40 MHz (crystal: 2400, 2440, 2480) and multiples of 48 MHz (USB clock: 2448, 2016, 2688 etc.) — is skipped by the peak, though it stays on the graph.\n\n"
"The board's receiver hears 1840–2720 MHz: Wi-Fi and Bluetooth 2.4 GHz, LTE mobile, wireless cameras, remotes and drones in this band."),
("TX_PANO",
"ПАНОРАМА — увесь діапазон приймача (1840–2720 МГц) на одному екрані.\n\n"
"Приймач по черзі оглядає 11 відрізків по 80 МГц і складає з них загальну картину. Зелене — що є зараз, жовті точки — найсильніше, що вже траплялося (пам'ять піків).\n\n"
"Як користуватись:\n"
"• торкніться місця на графіку — відкриється Спектр на цій частоті;\n"
"• «Очистити» — забути збережені піки;\n"
"• «Пауза» — зупинити оновлення, щоб роздивитися;\n"
"• «Ще…» → «Зайнятість діапазону» — замість рівня видно, яку частку часу кожна частота зайнята (сигнал на 8 дБ понад шум): червоне — передавач працює постійно (камера, завантажений роутер), жовте — часто, зелене — зрідка; лінії — 25, 50 і 75 %. Що довше дивитися, то точніше (у заголовку — скільки проходів); «Очистити» починає рахунок заново.\n\n"
"Корисно, щоб швидко побачити, де взагалі є сигнали, а потім розглянути їх у Спектрі. Однакові вузькі піки через кожні 40 МГц і на непарних кратних 48 МГц (1968, 2064, 2256, 2352, 2448, 2544 МГц — тактова USB) — це власні сигнали плати, їх прибрано з картинки.\n\n"
"Кольорові смуги внизу шкали — діапазони зв'язку (сірі — службові/супутникові, їх звичайним приймачем майже не чути):\n"
"• GSM1800 — моб. зв'язок, вишки → телефони, 1805–1880 МГц;\n"
"• DECT — радіотелефони, 1880–1920 МГц;\n"
"• Моб.вих. — 3G/4G, телефони → вишки, 1920–1980 МГц;\n"
"• Супутник — супутниковий і фіксований зв'язок, 1980–2110 і 2483–2500 МГц;\n"
"• 3G/4G — вишки → телефони, 2110–2170 МГц;\n"
"• Космос — космічна телеметрія, S-діапазон, 2170–2300 МГц;\n"
"• LTE40 — 2300–2400 МГц;\n"
"• Wi-Fi — Wi-Fi і Bluetooth, 2400–2483 МГц;\n"
"• LTE7/38 — 2500–2690 МГц;\n"
"• Радари — авіаційні й метеорадіолокатори, 2700–2900 МГц.\n"
"Порожніх місць немає: у проміжках стандарти теж є, але сигнал слабкий, вузькоспрямований або супутниковий.",
"PANORAMA — the whole receiver range (1840–2720 MHz) on one screen.\n\n"
"The receiver looks at 11 slices of 80 MHz one after another and joins them into one picture. Green is what is there now, yellow dots are the strongest seen so far (peak memory).\n\n"
"How to use:\n"
"• tap a place on the graph to open the Spectrum at that frequency;\n"
"• Clear forgets the stored peaks;\n"
"• Pause freezes the picture;\n"
"• More… → Band occupancy — instead of level, shows what share of the time each frequency is busy (a signal 8 dB above noise): red — a transmitter that is always on (camera, busy router), yellow — often, green — now and then; lines at 25, 50 and 75 %. The longer you watch, the more accurate (the title shows the number of passes); Clear restarts the count.\n\n"
"Useful to see quickly where signals are, then look closer in the Spectrum. Identical narrow peaks every 40 MHz and at odd multiples of 48 MHz (1968, 2064, 2256, 2352, 2448, 2544 MHz — the USB clock) are the board's own signals and are removed from the picture.\n\n"
"Colored strips at the bottom are communication bands (grey = service/satellite, barely audible on a simple receiver):\n"
"• GSM1800 — mobile, towers to phones, 1805–1880 MHz;\n"
"• DECT — cordless phones, 1880–1920 MHz;\n"
"• Mob.TX — 3G/4G, phones to towers, 1920–1980 MHz;\n"
"• Satellite — satellite and fixed links, 1980–2110 and 2483–2500 MHz;\n"
"• 3G/4G — towers to phones, 2110–2170 MHz;\n"
"• Space — space telemetry, S-band, 2170–2300 MHz;\n"
"• LTE40 — 2300–2400 MHz;\n"
"• Wi-Fi — Wi-Fi and Bluetooth, 2400–2483 MHz;\n"
"• LTE7/38 — 2500–2690 MHz;\n"
"• Radar — aviation and weather radars, 2700–2900 MHz.\n"
"No gaps are truly empty: the in-between ranges also carry standards, but the signal is weak, directional or satellite."),
("TX_LISTEN",
"СЛУХАТИ — почути радіосигнал у динаміку.\n\n"
"Приймач перетворює сигнал на звук. Режими: NFM — вузька FM (рації, радіоняні), WFM — широка FM, AM — амплітудна, CW — тональні сигнали (морзе).\n\n"
"Як користуватись:\n"
"• ◀ ▶ — підстроїти частоту (крок змінюється в «Ще…»);\n"
"• «Режим» (на кнопці — поточний) — список усіх режимів із поясненнями, торкніться потрібного;\n"
"• «Ще…» — гучність і шумоподавлення (глушить шипіння, коли сигналу немає) повзунками, крок і діапазон сканера — перемикачами з усіма варіантами; там же сканер, введення частоти й «Головне меню»;\n"
"• сканер сам шукає ділянки, де щось передають, і перестрибує між ними;\n"
"• «Назад» — вийти туди, звідки ввімкнули слухання.\n\n"
"Смужка «рівень» показує силу сигналу; «зсув» — наскільки сигнал відхилився від частоти (підстройтеся в той бік).\n\n"
"Що чути в динаміку. У цьому діапазоні (1,8–2,7 ГГц) майже все цифрове — Wi-Fi, Bluetooth, 3G/4G, GSM: у динаміку це шум або пульсуючий тріск, цифру в мову не перетворити. Справжній звук чи голос буває лише від аналогових джерел: бездротові мікрофони й «сендери» звуку 2,4 ГГц, деякі радіоняні, старі аналогові радіотелефони 2,4 ГГц, аматорський зв'язок 2,3–2,45 ГГц (FM/SSB, а морзе — у режимі CW). На слух зручно й як детектор: за ритмом тріску видно, що сигнал є. Чого не вийде — розібрати цифру в мову або почути широкий сигнал (Wi-Fi ~20 МГц) цілком: смуга слуху вузька (до 250 кГц). Усе нижче 1,8 ГГц (FM-радіо, рації, авіація) — лише через зовнішні модулі.",
"LISTEN — hear a radio signal on the speaker.\n\n"
"The receiver turns the signal into sound. Modes: NFM narrow FM (walkie-talkies, baby monitors), WFM wide FM, AM, CW tone signals (Morse).\n\n"
"How to use:\n"
"• ◀ ▶ fine-tune (the step is in More…);\n"
"• Mode (the button shows the current one) — a list of all modes with explanations, tap the one you need;\n"
"• More… — volume and squelch (mutes hiss when there is no signal) as sliders, step and scanner range as switches with every option visible; also the scanner, typing a frequency and Home screen;\n"
"• the scanner finds places where something transmits and hops between them;\n"
"• Back leaves to where listening was started.\n\n"
"The level bar shows signal strength; offset shows how far the signal is from the tuned frequency (tune that way).\n\n"
"What you can hear. In this range (1.8–2.7 GHz) almost everything is digital — Wi-Fi, Bluetooth, 3G/4G, GSM: on the speaker it is noise or a pulsing crackle, digital cannot be turned into speech. Real sound or voice comes only from analogue sources: 2.4 GHz wireless mics and audio senders, some baby monitors, old analogue 2.4 GHz cordless phones, amateur 2.3–2.45 GHz (FM/SSB, and Morse in CW mode). By ear it also works as a detector: the crackle rhythm shows a signal is present. What will not work — decoding digital into speech, or hearing a wide signal (Wi-Fi ~20 MHz) whole: the audio bandwidth is narrow (up to 250 kHz). Anything below 1.8 GHz (FM radio, walkie-talkies, aviation) needs external modules."),
("TX_CHAN",
"КАНАЛИ Wi-Fi — наскільки зайнятий кожен канал Wi-Fi 2,4 ГГц і який краще поставити в роутері.\n\n"
"Угорі зеленим — порада: найвільніший із каналів 1, 6, 11 (лише вони не заважають один одному). Канал змінюють у налаштуваннях роутера — сам пристрій роутер не налаштовує.\n\n"
"Стовпчик — частка часу, коли на каналі хтось передавав: зелений — вільно, жовтий — помірно, червоний — завантажено. Біла риска — що відбувається зараз. Жовте число над стовпчиком — скільки мереж на цьому каналі (після пошуку мереж).\n\n"
"Якщо вибрано «Мою мережу» (розділ Wi-Fi), номер її каналу — блакитний із рискою, а праворуч угорі написано, де вона зараз; «ваша вже на ньому» — канал міняти не треба.\n\n"
"Як користуватись:\n"
"• зачекайте 15–30 секунд, поки накопичиться статистика;\n"
"• «Мережі» — список мереж навколо з подробицями;\n"
"• «Перешкоди» — що саме заважає, якщо зайнято все;\n"
"• «Скинути» — почати підрахунок заново; «Назад» — туди, звідки прийшли.",
"Wi-Fi CHANNELS — how busy each 2.4 GHz Wi-Fi channel is and which one to set in the router.\n\n"
"In green at the top is the advice: the freest of channels 1, 6, 11 (only they do not overlap). The channel is changed in the router settings — the device itself does not configure the router.\n\n"
"A bar is the share of time someone transmitted on the channel: green is free, yellow moderate, red busy. The white tick is what happens right now. The yellow number above a bar is how many networks use that channel (after a network scan).\n\n"
"If My network is chosen (Wi-Fi section), its channel number is blue and underlined, and the top right says where it is now; yours is already on it means there is no need to change the channel.\n\n"
"How to use:\n"
"• wait 15–30 seconds for the statistics to build up;\n"
"• Networks lists the networks around with details;\n"
"• Interference shows what exactly is in the way if everything is busy;\n"
"• Reset starts counting again; Back returns to where you came from."),
("TX_INTERF",
"ПЕРЕШКОДИ — що саме заважає Wi-Fi і на яких каналах.\n\n"
"Пристрій кілька секунд слухає ефір у смузі Wi-Fi (2404–2479 МГц) і розпізнає джерела за виглядом сигналу. Угорі — хід («Слухаю ефір…»), потім «Знайдено джерел: N».\n\n"
"Кожне джерело — два рядки:\n"
"• назва простими словами: сусідня мережа Wi-Fi, короткі передачі (Bluetooth, пульти), постійний вузький передавач (відеосендер, телеметрія, несправний пристрій), аналогове відео або глушилка, цифрове відео (дрон) чи дуже завантажений Wi-Fi, широкий шум (мікрохвильова піч);\n"
"• помаранчева крапка — джерело працює майже без перерв і заважає постійно;\n"
"• «канали» — на які канали Wi-Fi воно потрапляє;\n"
"• «активне N% часу» — яку частку часу воно передає;\n"
"• «сила» — слабка, помірна чи сильна: наскільки вище за шум.\n\n"
"Якщо вибрано «Мою мережу» (розділ Wi-Fi): червона крапка й червона назва — джерело потрапляє на канал вашої мережі й заважає їй; угорі — скільки таких. «Ваша мережа Wi-Fi?» (блакитним) — Wi-Fi саме на вашому каналі: найімовірніше, це ваша ж мережа або сусідня на тому самому каналі.\n\n"
"Торкніться рядка — відкриється Шукач, налаштований на це джерело: ходіть і дивіться, де рівень росте, — так знаходять, де воно стоїть. «Назад» із Шукача повертає сюди з тими самими рядками.\n\n"
"«Знову» — почати збір заново. Розпізнавання приблизне: схожі сигнали можна сплутати.",
"INTERFERENCE — what exactly disturbs Wi-Fi and on which channels.\n\n"
"The device listens to the Wi-Fi band (2404–2479 MHz) for a few seconds and recognises sources by the look of the signal. At the top is the progress (Listening…), then Sources found: N.\n\n"
"Each source has two lines:\n"
"• a plain name: neighbouring Wi-Fi, short transmissions (Bluetooth, remotes), constant narrow transmitter (video sender, telemetry, faulty device), analogue video or jammer, digital video (drone) or very busy Wi-Fi, wide noise (microwave oven);\n"
"• an orange dot means the source transmits almost without pauses and disturbs constantly;\n"
"• channels — which Wi-Fi channels it falls on;\n"
"• busy N% of time — how much of the time it transmits;\n"
"• strength — weak, moderate or strong: how far above the noise.\n\n"
"If My network is chosen (Wi-Fi section): a red dot and a red name mean the source falls on your network's channel and disturbs it; the top line says how many there are. Your Wi-Fi network? (in blue) is Wi-Fi exactly on your channel: most likely your own network or a neighbour on the same channel.\n\n"
"Tap a row to open Hunt tuned to that source: walk and watch where the level rises — that is how you find where it is. Back from Hunt returns here with the same rows.\n\n"
"Again starts collecting anew. Recognition is approximate: similar signals can be confused."),
("TX_HUNT",
"ШУКАЧ — знайти, де стоїть передавач.\n\n"
"Великі цифри — частота сигналу і його сила. Смуга показує, наскільки сигнал сильніший за фоновий шум. Світлодіод плати змінює колір: синій — слабко, далі зелений, жовтий, червоний — дуже сильно.\n\n"
"Як шукати:\n"
"• «Фіксув.» — стежити саме за цією частотою (інакше показується найсильніший сигнал);\n"
"• «Тон» — звук, що частішає, коли сигнал сильнішає;\n"
"• повільно ходіть з пристроєм і дивіться на стрілку: ▲ — ви наближаєтесь (сигнал зріс за 10 секунд), ▼ — віддаляєтесь;\n"
"• графік знизу — сила сигналу за останні 30 секунд.\n\n"
"Порада: тримайте пристрій однаково й повертайтеся повільно — корпус і тіло затуляють сигнал.",
"HUNT — find where a transmitter is.\n\n"
"The big numbers are the signal frequency and its strength. The bar shows how much stronger than the background noise the signal is. The board LED changes colour: blue is weak, then green, yellow, red is very strong.\n\n"
"How to search:\n"
"• Lock follows this very frequency (otherwise the strongest signal is shown);\n"
"• Tone beeps faster as the signal gets stronger;\n"
"• walk slowly with the device and watch the arrow: ▲ you are getting closer (the signal grew over 10 seconds), ▼ moving away;\n"
"• the graph below is the signal strength over the last 30 seconds.\n\n"
"Tip: hold the device the same way and turn slowly; the case and your body block the signal."),
("TX_DECODE",
"ДЕКОДЕР — що передають цифрові пристрої поруч.\n\n"
"Чотири режими (кнопка «Режим»):\n"
"• BLE у знімках — пристрої Bluetooth (телефони, годинники, мітки): адреса, тип оголошення, ім'я; приймач слухає короткими знімками, тож список росте повільно;\n"
"• BLE безперервно — те саме, але друге ядро чипа слухає канал без пауз: пакети з'являються в десятки разів швидше; «АПЧ» в «Ще…» сам підстроює частоту за прийнятими пакетами;\n"
"• 802.15.4 / Zigbee — кадри датчиків розумного дому, Thread, Zigbee: тип кадру, мережа (PAN), адреси, чи зійшлася контрольна сума; канали 11–26 перебираються самі, «Канал» — вручну;\n"
"• LoRa 2,4 ГГц — не розшифровує, а розпізнає «чірпи» (SX1280, ExpressLRS): смуга, SF, нахил, де саме в діапазоні.\n\n"
"Праворуч у списку BLE — сила сигналу й скільки разів чули; зелене — щойно. «Очистити» — почати список заново; «Пауза» — в «Ще…».",
"DECODER — what digital devices nearby transmit.\n\n"
"Four modes (the Mode button):\n"
"• BLE snapshots — Bluetooth devices (phones, watches, tags): address, advertisement type, name; the receiver listens in short snapshots, so the list grows slowly;\n"
"• BLE continuous — the same, but the chip's second core listens without pauses: packets appear tens of times faster; AFC in More… tunes the frequency from received packets;\n"
"• 802.15.4 / Zigbee — frames of smart-home sensors, Thread, Zigbee: frame type, network (PAN), addresses, whether the checksum matches; channels 11–26 cycle by themselves, Channel picks one;\n"
"• LoRa 2.4 GHz — does not decode but recognises chirps (SX1280, ExpressLRS): bandwidth, SF, slope, where in the band.\n\n"
"On the right of the BLE list: signal strength and how many times heard; green means just now. Clear restarts the list; Pause is in More…."),
("TX_EXT",
"МОДУЛІ — з чого працює приймач і як додати інші діапазони.\n\n"
"Типово працює вбудований приймач — радіочастина самого чипа ESP32-S3: 1840–2720 МГц, антена на платі. Нічого підключати не потрібно.\n\n"
"Щоб чути інші частоти, можна під'єднати зовнішній модуль до роз'ємів на звороті плати (P3, P2 UART, P4 I2C):\n"
"• LoRa SX127x / SX126x — 433 і 868 МГц (датчики, Meshtastic);\n"
"• SX1280 — LoRa 2,4 ГГц;\n"
"• CC1101 — 300–928 МГц (пульти, шлагбауми, датчики);\n"
"• nRF24 — 2,4 ГГц (іграшкові дрони, бездротові клавіатури);\n"
"• RX5808 — відеоканали 5,8 ГГц (дрони FPV), лише сила сигналу;\n"
"• TA8804 — тюнер 1,2 ГГц, лише сила сигналу.\n\n"
"Як користуватись: «Модуль» — вибрати тип зі списку; «Перевір.» — чи відповідає модуль; «Скан» — сила сигналу по діапазону; «Ще…» → «Пакети» — прийняті повідомлення LoRa / nRF24. Схема підключення — на екрані для кожного модуля.",
"MODULES — what the receiver runs on and how to add other bands.\n\n"
"By default the built-in receiver works: the radio of the ESP32-S3 chip itself, 1840–2720 MHz, antenna on the board. Nothing needs to be connected.\n\n"
"To hear other frequencies, connect an external module to the connectors on the back of the board (P3, P2 UART, P4 I2C):\n"
"• LoRa SX127x / SX126x: 433 and 868 MHz (sensors, Meshtastic);\n"
"• SX1280: LoRa 2.4 GHz;\n"
"• CC1101: 300–928 MHz (remotes, gates, sensors);\n"
"• nRF24: 2.4 GHz (toy drones, wireless keyboards);\n"
"• RX5808: 5.8 GHz video channels (FPV drones), signal strength only;\n"
"• TA8804: 1.2 GHz tuner, signal strength only.\n\n"
"How to use: Module picks the type from a list; Probe checks the module answers; Scan shows signal strength across the band; More… → Packets shows received LoRa / nRF24 messages. The wiring is on screen for each module."),
("TX_SET",
"НАЛАШТУВАННЯ зібрані в групи: «Екран і звук», «Приймач», «Пристрій». Торкніться групи, щоб відкрити її; кнопка «Назад» унизу повертає до списку груп.\n\n"
"Як змінювати:\n"
"• числа (яскравість, гучність, рівень підсилення) — повзунком: значення видно праворуч зеленим; торкніться потрібного місця на смужці або ведіть пальцем уздовж неї;\n"
"• вибір із кількох (мова, ширина прийому, згладжування, час до згасання екрана) — перемикачем: усі варіанти видно одразу, вибраний підсвічено зеленим, торкніться потрібного;\n"
"• так/ні — перемикачем праворуч (зелений — увімкнено), дотик до рядка перемикає;\n"
"• список гортається пальцем угору й униз; під групами в списку видно, що в них зараз вибрано.\n\n"
"Найважливіше:\n"
"• «Калібрування сенсора» (група «Пристрій») — якщо дотик потрапляє не туди, куди натискаєте;\n"
"• «Гасити екран без дотиків» — економія батареї: екран гасне, коли його не торкаються вибраний час (перший дотик лише будить екран);\n"
"• «Підсилення» — «авто» підходить майже завжди; «вручну» — для дуже слабких чи дуже сильних сигналів, тоді рівень задається повзунком «Рівень підсилення»;\n"
"• «Скинути налаштування» — повернути все як було спочатку; пристрій перепитає, а калібрування сенсора не скидається.",
"SETTINGS are grouped: Screen and sound, Receiver, Device. Tap a group to open it; the Back button at the bottom returns to the list of groups.\n\n"
"How to change:\n"
"• numbers (brightness, volume, gain level) use a slider: the value is shown in green on the right; tap the place you want on the bar or slide your finger along it;\n"
"• a choice of several (language, receive width, smoothing, time before the screen dims) uses a switch: every option is visible, the chosen one is lit green, tap the one you need;\n"
"• yes/no uses the switch on the right (green is on), tapping the line toggles it;\n"
"• the list scrolls with your finger; under the groups in the list you can see what is chosen in them now.\n\n"
"Most important:\n"
"• Touch calibration (Device group), if a tap lands somewhere other than where you press;\n"
"• Dim the screen when idle saves the battery: the screen goes dark when untouched for the chosen time (the first touch only wakes it);\n"
"• Gain: auto suits almost always; manual is for very weak or very strong signals, then the level is set with the Gain level slider;\n"
"• Reset settings brings everything back to the start; the device asks first, and the touch calibration is kept."),
("TX_HELP",
"ЕФІР — кишеньковий приймач радіосигналів.\n\n"
"Він показує, які радіосигнали є поруч у діапазоні 1840–2720 МГц (Wi-Fi, Bluetooth, мобільний зв'язок, бездротові камери, пульти й дрони), допомагає вибрати вільний канал Wi-Fi, знайти джерело перешкод чи передавач, послухати аналогові сигнали.\n\n"
"Керування:\n"
"• головний екран — плитки розділів; торкніться плитки, щоб відкрити розділ;\n"
"• жовта кнопка «?» угорі праворуч є на кожному екрані — вона пояснює саме цей екран; на головному екрані відкриває «Довідку» з усіма темами; коли пояснення відкрите, на кнопці «×» — закрити;\n"
"• внизу кожної сторінки великі кнопки: ліворуч «Назад» — повернутися туди, звідки прийшли; праворуч «Ще…» — решта дій і налаштувань цього розділу, останнім рядком — «Головне меню»;\n"
"• у «Ще…» перемикачі, повзунки й списки з галочкою міняють значення одразу — меню лишається відкритим, нове значення видно на місці, а що зроблено — у шапці; закриває меню «Назад» (або перехід в інший розділ);\n"
"• довгі тексти й списки гортаються пальцем, як на телефоні;\n"
"• квадратик у шапці блимає — пристрій працює; праворуч — заряд батареї;\n"
"• утримайте палець на шапці півтори секунди — знімок екрана збережеться на картку пам'яті.\n\n"
"Якщо дотик потрапляє не туди — Налаштування → Пристрій → Калібрування сенсора, або вимкніть і ввімкніть пристрій, утримуючи кнопку BOOT під час заставки.\n\n"
"Як під'єднати до комп'ютера — тема «Підключення до комп'ютера» в «Довідці».",
"EFIR — a pocket radio signal receiver.\n\n"
"It shows which radio signals are nearby in 1840–2720 MHz (Wi-Fi, Bluetooth, mobile networks, wireless cameras, remotes and drones), helps to pick a free Wi-Fi channel, find a source of interference or a transmitter, and listen to analogue signals.\n\n"
"Controls:\n"
"• the home screen has section tiles; tap a tile to open it;\n"
"• the yellow ? button at the top right is on every screen — it explains that very screen; on the home screen it opens Help with all topics; while an explanation is open the button shows × to close it;\n"
"• each page has big buttons at the bottom: Back on the left returns to where you came from; More… on the right holds the other actions and settings of this section, with Home screen as the last line;\n"
"• in More… switches, sliders and lists with a tick change the value at once — the menu stays open, the new value is shown in place and the header says what was done; Back (or going to another section) closes it;\n"
"• long texts and lists scroll with your finger, like on a phone;\n"
"• the square in the header blinks while the device works; the battery charge is on the right;\n"
"• hold your finger on the header for a second and a half to save a screenshot to the memory card.\n\n"
"If taps land in the wrong place: Settings → Device → Touch calibration, or switch the device off and on holding the BOOT button during the splash screen.\n\n"
"How to connect a computer: the topic Connecting to a computer in Help."),
("TX_CAL",
"КАЛІБРУВАННЯ — щоб дотик потрапляв туди, куди ви натискаєте.\n\n"
"По черзі торкніться чотирьох червоних позначок у кутах — кінчиком пальця, точно в центр. Потім торкайтеся будь-де: жовтий хрестик має з'являтися під пальцем.\n\n"
"Калібрування відкривається саме при першому ввімкненні. Якщо сенсор зовсім не слухається — вимкніть і ввімкніть пристрій, утримуючи кнопку BOOT під час заставки.",
"CALIBRATION — so that a tap lands where you press.\n\n"
"Tap the four red marks in the corners one by one, with your fingertip, right in the centre. Then touch anywhere: the yellow cross must appear under your finger.\n\n"
"Calibration opens by itself on the first start. If the touch panel does not respond at all, switch the device off and on holding the BOOT button during the splash screen."),
("TX_USB",
"ПІДКЛЮЧЕННЯ ДО КОМП'ЮТЕРА\n\n"
"З'єднайте плату з комп'ютером кабелем USB-C (тим самим, що для зарядки). На екрані з'явиться «USB: керує комп'ютер».\n\n"
"1. Веб-сторінка у браузері — найпростіше:\n"
"• потрібен Google Chrome або Microsoft Edge (Safari не підходить);\n"
"• у теці проєкту на комп'ютері виконайте tools/web.sh — відкриється сторінка localhost:8765;\n"
"• натисніть на сторінці «Підключити» і виберіть порт плати;\n"
"• побачите спектр і водоспад, зможете слухати.\n\n"
"2. Справжній SDR++ / SDR# / Gqrx — більше можливостей:\n"
"• запустіть міст: python -m esp_sdr_bridge.bridge --port ПОРТ (тека upstream/esp-sdr-bridge);\n"
"• у SDR++ додайте джерело SpyServer, адреса localhost:5555 (або rtl_tcp localhost:1234);\n"
"• натисніть Play — піде безперервний потік 250 тис. відліків/с.\n\n"
"Поки керує комп'ютер, кнопки плати не діють. Щоб повернути керування платі — закрийте сторінку або міст.",
"CONNECT TO A COMPUTER\n\n"
"Join the board to a computer with a USB-C cable (the same one used for charging). The screen then says the USB host is in control.\n\n"
"1. Web page in a browser — the simplest:\n"
"• needs Google Chrome or Microsoft Edge (Safari does not work);\n"
"• on the computer, in the project folder run tools/web.sh — it opens the page at localhost:8765;\n"
"• click Connect on the page and pick the board's port;\n"
"• you see the spectrum and waterfall and can listen.\n\n"
"2. Real SDR++ / SDR# / Gqrx — more features:\n"
"• start the bridge: python -m esp_sdr_bridge.bridge --port PORT (folder upstream/esp-sdr-bridge);\n"
"• in SDR++ add a SpyServer source, address localhost:5555 (or rtl_tcp localhost:1234);\n"
"• press Play — a continuous 250 kSps stream begins.\n\n"
"While the computer is in control the board buttons do nothing. To give control back to the board, close the page or the bridge."),
("TX_LIMITS",
"ЩО МОЖЕ І ЧОГО НЕ МОЖЕ (чесно)\n\n"
"Приймач вбудований у чип і чує 1840–2720 МГц: Wi-Fi і Bluetooth 2,4 ГГц, мобільний LTE, багато бездротових камер, пультів і дронів цього діапазону.\n\n"
"Не чує (поза діапазоном чипа): FM-радіо, рації й GPS нижче 1,8 ГГц, відео дронів на 5,8 і 1,2 ГГц, LoRa 433/868 МГц. Для них потрібен зовнішній модуль (розділ «Модулі»).\n\n"
"Відео з камери дрона:\n"
"• аналогове 5,8 або 1,2 ГГц — поза діапазоном; можна лише виявити передавач за рівнем (модуль RX5808 на 5,8);\n"
"• цифрове FPV (DJI, Walksnail, HDZero) — на 5,8 ГГц, широка смуга ~20 МГц і закритий зашифрований потік: ні прийняти, ні розшифрувати не можна. Такий самий сигнал у смузі 2,4 ГГц видно в «Перешкодах» як широкий цифровий — це лише виявлення, не картинка.\n\n"
"Чому так: чип віддає безперервно лише 0,25 МГц, а відео потребує ~20 МГц; широке — тільки миттєвими знімками 1 мс.\n\n"
"Що вдається добре: подивитись, що в ефірі (Спектр, Панорама), вибрати вільний канал Wi-Fi, знайти джерело перешкод і передавач, послухати аналогові сигнали, бачити пристрої Bluetooth поруч.",
"WHAT IT CAN AND CANNOT DO (honestly)\n\n"
"The receiver is built into the chip and hears 1840–2720 MHz: Wi-Fi and Bluetooth 2.4 GHz, LTE mobile, many wireless cameras, remotes and drones in this band.\n\n"
"It cannot hear (outside the chip's range): FM radio, walkie-talkies and GPS below 1.8 GHz, drone video on 5.8 and 1.2 GHz, LoRa 433/868 MHz. For those you need an external module (the Modules section).\n\n"
"Drone camera video:\n"
"• analogue 5.8 or 1.2 GHz — out of range; you can only detect the transmitter by level (RX5808 module on 5.8);\n"
"• digital FPV (DJI, Walksnail, HDZero) — on 5.8 GHz, a wide ~20 MHz encrypted stream: it cannot be received or decoded. The same kind of signal in the 2.4 GHz band shows in Interference as a wide digital source — detection only, not a picture.\n\n"
"Why: the chip delivers only 0.25 MHz continuously, while video needs ~20 MHz; wide signals come only as 1 ms snapshots.\n\n"
"What it does well: see what is on the air (Spectrum, Panorama), pick a free Wi-Fi channel, find a source of interference and a transmitter, listen to analogue signals, see Bluetooth devices nearby."),
("TX_CARD",
"КАРТКА ПАМ'ЯТІ — зберегти побачене на microSD.\n\n"
"На картку (тека EFIR) записуються: знімки радіосигналу (файли IQ…CS8 з описом IQ…TXT), знімки екрана (SC…PNG), журнал мереж Wi-Fi (NETS.CSV — дописується після кожного сканування «Мережі»), зайнятість каналів (CHAN.CSV) і журнал перешкод (INTF.CSV).\n\n"
"Усе це можна переглянути тут же: торкніться файла.\n"
"• Знімок екрана — картинкою; дотик по картинці (або «Весь екр.») — на весь екран, ще дотик — назад.\n"
"• Знімок радіосигналу — спектром (угорі; чим вища «гора», тим сильніший сигнал) і водоспадом (унизу: той самий знімок у часі, згори вниз); над спектром — частота, ширина огляду, тривалість знімка й рівень; «Опис» — усі подробиці запису.\n"
"• Журнали й описи — текстом простими словами (канал, сила сигналу, захист, що заважає); гортайте пальцем.\n"
"• «Попер.» / «Наступ.» — сусідні файли, «Видалити» — цей файл (спершу спитає; запис IQ — разом з описом), «Назад» — до списку.\n"
"На комп'ютері ці файли теж відкриваються: tools/cs8png.py, tools/pano_png.py або SDR-програми.\n\n"
"Як користуватись:\n"
"• Спектр → «Ще…» → «Записати знімок IQ» — запис з поточної частоти й смуги;\n"
"• Панорама → «Ще…» → «Записати серію» — 22 знімки по всьому діапазону (по одному за такт, поступ у рядку підказки);\n"
"• Перешкоди → «Ще…» → «Записати звіт» — рядки звіту в INTF.CSV;\n"
"• утримуйте шапку (верхній рядок) на будь-якій сторінці — знімок екрана на картку;\n"
"• тут: дотик по файлу — відкрити, ▲ ▼ — гортати, «Видалити» — вибраний файл (спершу спитає); у «Ще…» — знімок, екран, «Оновити» після заміни картки, «Очистити все» (спершу спитає).\n\n"
"Картку міняйте на вимкненому пристрої або натискайте «Оновити» після заміни. Картка має бути FAT32 (як відформатовано заводом, до 32 ГБ); пристрій її не форматує. Годинника немає: дата файлів умовна (час збірки прошивки плюс час роботи), точний час від увімкнення є в описі .TXT.",
"MEMORY CARD — keep what you saw on a microSD.\n\n"
"The card (folder EFIR) receives: radio signal snapshots (files IQ…CS8 with a description IQ…TXT), screenshots (SC…PNG), the Wi-Fi network log (NETS.CSV, appended after every Networks scan), channel occupancy (CHAN.CSV) and the interference log (INTF.CSV).\n\n"
"All of it can be viewed right here: tap a file.\n"
"• A screenshot is shown as a picture; tap it (or Full) for full screen, tap again to come back.\n"
"• A radio snapshot is shown as a spectrum (top; the higher the hill, the stronger the signal) and a waterfall (bottom: the same snapshot over time, top to bottom); above the spectrum — frequency, span, snapshot length and level; Details shows everything about the recording.\n"
"• Logs and descriptions are shown as plain text (channel, signal strength, security, what interferes); scroll with your finger.\n"
"• Prev / Next — neighbouring files, Delete — this file (asks first; an IQ recording goes together with its description), Back — to the list.\n"
"On a computer these files open too: tools/cs8png.py, tools/pano_png.py or SDR software.\n\n"
"How to use:\n"
"• Spectrum → More… → Save an IQ snapshot: a recording at the current frequency and span;\n"
"• Panorama → More… → Save a panorama series: 22 snapshots across the whole range (one per tick, progress in the hint line);\n"
"• Interference → More… → Save the report: report rows to INTF.CSV;\n"
"• hold the header (top line) on any page: a screenshot to the card;\n"
"• here: tap a file to open it, ▲ ▼ scroll, Delete removes the selected file (asks first); More… holds snapshot, screenshot, Refresh after swapping the card and Wipe all (asks first).\n\n"
"Swap the card with the device off, or press Refresh afterwards. The card must be FAT32 (as formatted at the factory, up to 32 GB); the device does not format it. There is no clock: file dates are nominal (firmware build time plus run time); the exact time since power-on is in the .TXT description."),
("TX_START",
"З ЧОГО ПОЧАТИ — коротко, як усім цим користуватись.\n\n"
"• На головному екрані — плитки розділів. Торкніться плитки, щоб відкрити розділ.\n"
"• Угорі праворуч на кожному екрані є жовта кнопка «?». Торкніться її — пристрій пояснить, що на цьому екрані й як ним користуватись. Ще один дотик (на кнопці тоді «×») закриває пояснення.\n"
"• Внизу великі кнопки: ліворуч «Назад» — туди, звідки прийшли; праворуч «Ще…» — решта дій і налаштувань розділу, останнім рядком — «Головне меню».\n"
"• У «Ще…» значення міняються одразу, меню не закривається: видно, що вибрано, а в шапці — що зроблено. Закрити — «Назад».\n"
"• Довгі списки й тексти гортаються пальцем угору-вниз.\n"
"• Утримайте палець на шапці півтори секунди — знімок екрана збережеться на картку пам'яті.\n\n"
"Що спробувати спершу:\n"
"• «Спектр» — побачити сигнали поруч;\n"
"• «Wi-Fi» — мережі навколо, вільніший канал для роутера, що заважає Wi-Fi і де воно;\n"
"• «Розумний дім» — куди дістає сигнал розетки, вимикача чи датчика Wi-Fi;\n"
"• «Слухати» — почути сигнал у динаміку.",
"GETTING STARTED — in short, how to use all this.\n\n"
"• The home screen has section tiles. Tap a tile to open a section.\n"
"• At the top right of every screen there is a yellow ? button. Tap it and the device explains what this screen shows and how to use it. One more tap (the button then shows ×) closes the explanation.\n"
"• Big buttons at the bottom: Back on the left returns to where you came from; More… on the right holds the other actions and settings of the section, with Home screen as the last line.\n"
"• In More… values change at once and the menu stays open: you see what is chosen, and the header says what was done. Back closes it.\n"
"• Long lists and texts scroll with your finger up and down.\n"
"• Hold your finger on the header for a second and a half to save a screenshot to the memory card.\n\n"
"What to try first:\n"
"• Spectrum — see the signals nearby;\n"
"• Wi-Fi — networks around, a freer channel for the router, what disturbs Wi-Fi and where it is;\n"
"• Smart home — how far the signal of a Wi-Fi plug, switch or sensor reaches;\n"
"• Listen — hear a signal on the speaker."),
("TX_WIFI",
"WI-FI — інструменти для того, хто налаштовує й обслуговує мережі Wi-Fi.\n\n"
"Пристрій не під'єднується до мереж і не змінює налаштувань роутера — він слухає ефір і підказує, що змінити в роутері.\n\n"
"Що тут є:\n"
"• «Мережі навколо» — усі мережі поруч: назва, канал, сила сигналу, захист, стандарт; торкніться мережі — подробиці й поради;\n"
"• «Вибрати канал для роутера» — наскільки зайнятий кожен канал і який із 1, 6, 11 вільніший;\n"
"• «Що заважає Wi-Fi» — що саме створює перешкоди (сусідні мережі, Bluetooth, мікрохвильовка, відеопередавачі) і на яких каналах;\n"
"• «Знайти джерело перешкод» — виберіть джерело, і Шукач поведе до нього за силою сигналу;\n"
"• «Сила сигналу моєї мережі» — ходіть із пристроєм: видно, де сигнал сильніший, — так шукають «мертві зони» й місце для роутера;\n"
"• «Моя мережа» — позначте свою мережу один раз: у списку вона з галочкою ✓, на «Каналах» її канал блакитний, у «Перешкодах» червоним видно, що заважає саме їй; «Забути мою мережу» — зняти позначку;\n"
"• «Тихе сканування» — «так»: пристрій лише слухає маяки мереж і нічого не передає (не видає себе); пошук трохи повільніший. «Ні»: коротко передає запити, як телефон, що шукає Wi-Fi;\n"
"• «Зберегти звіт на картку» — мережі, зайнятість каналів і перешкоди, які вже виміряно, у файли NETS.CSV, CHAN.CSV, INTF.CSV на картці пам'яті.\n\n"
"Пошук мереж триває близько 2 секунд.",
"WI-FI — tools for whoever sets up and maintains Wi-Fi networks.\n\n"
"The device does not join networks and does not change router settings — it listens to the air and tells you what to change in the router.\n\n"
"What is here:\n"
"• Networks around — every network nearby: name, channel, signal strength, security, standard; tap a network for details and advice;\n"
"• Pick a channel for the router — how busy each channel is and which of 1, 6, 11 is freer;\n"
"• What disturbs Wi-Fi — what exactly causes interference (neighbouring networks, Bluetooth, microwave, video transmitters) and on which channels;\n"
"• Find an interference source — pick a source and Hunt leads you to it by signal strength;\n"
"• Signal of my network — walk with the device: you see where the signal is stronger — that is how dead zones and a place for the router are found;\n"
"• My network — mark your network once: in the list it has a check mark ✓, on Channels its channel is blue, in Interference whatever disturbs it is red; Forget my network removes the mark;\n"
"• Quiet scanning — yes: the device only listens to network beacons and transmits nothing (stays unseen); scanning is a little slower. No: it briefly sends requests, like a phone looking for Wi-Fi;\n"
"• Save a report to the card — the networks, channel airtime and interference measured so far go to NETS.CSV, CHAN.CSV, INTF.CSV on the memory card.\n\n"
"A network scan takes about 2 seconds."),
("TX_NETS",
"МЕРЕЖІ НАВКОЛО — мережі Wi-Fi, які пристрій чує, від найсильнішої.\n\n"
"У кожному рядку:\n"
"• назва мережі й смужки сили сигналу праворуч;\n"
"• канал (1–13), якість сигналу словом і в дБм: −50 — дуже близько, −70 — нормально, −85 — ледь чути;\n"
"• захист: відкрита (без пароля), WEP і WPA — застарілі, WPA2 і WPA3 — надійні;\n"
"• у картці мережі — ще стандарт (Wi-Fi 4+ — 802.11n чи новіший, Wi-Fi 6, старий b/g), ширина каналу й адреса.\n\n"
"Галочка ✓ перед назвою — ваша мережа (її вибирають у розділі Wi-Fi → «Моя мережа» або кнопкою «Це моя» в картці). <прихована> — мережа без назви: назву сховано в роутері.\n\n"
"Торкніться мережі — відкриється картка з усіма подробицями, порадами, що покращити, і кнопками «Стежити» (сила сигналу цієї мережі наживо) та «Це моя» / «Не моя».\n\n"
"«Знову» — шукати ще раз (близько 2 с).",
"NETWORKS AROUND — the Wi-Fi networks the device hears, strongest first.\n\n"
"In each row:\n"
"• the network name and signal bars on the right;\n"
"• channel (1–13), signal quality in words and in dBm: −50 is very close, −70 normal, −85 barely heard;\n"
"• security: open (no password), WEP and WPA are outdated, WPA2 and WPA3 are reliable;\n"
"• the network card also shows the standard (Wi-Fi 4+ — 802.11n or newer, Wi-Fi 6, old b/g), channel width and address.\n\n"
"A check mark ✓ before the name marks your network (chosen in Wi-Fi → My network or with the Mine button in the card). <hidden> is a network without a name: the name is hidden in the router.\n\n"
"Tap a network to open a card with all the details, advice on what to improve and the buttons Follow (this network's signal live) and Mine / Not mine.\n\n"
"Again scans once more (about 2 s)."),
("TX_NETSIG",
"СИЛА СИГНАЛУ МЕРЕЖІ — стежить за однією мережею й показує, як добре її чути тут і зараз.\n\n"
"Як користуватись: ходіть із пристроєм і дивіться на число й смугу — де сигнал сильніший, там зв'язок кращий. Так знаходять «мертві зони» й місце для роутера чи підсилювача.\n\n"
"• велике число — сила сигналу в дБм: −55 і вище — відмінно, до −67 — добре, до −78 — слабко, нижче — дуже слабко;\n"
"• смуга й графік — те саме наочно; графік — останні пів хвилини;\n"
"• «найкраще» — найсильніше значення, відколи ви тут;\n"
"• «наживо» (зелене) — значення свіже; «мережу не чути N с» — давно не чути;\n"
"• «Тон» — звук, що вищає, коли сигнал сильнішає.\n\n"
"Пристрій слухає лише канал цієї мережі, тож значення оновлюється кілька разів на секунду. Якщо мережу довго не чути (роутер міг змінити канал), пристрій сам перевіряє всі канали.\n\n"
"Якщо вибрано «Мою мережу», цей екран одразу стежить за нею. Стежити за іншою — «Мережі навколо» → мережа → «Стежити».",
"NETWORK SIGNAL — follows one network and shows how well it is heard here and now.\n\n"
"How to use: walk with the device and watch the number and the bar — where the signal is stronger, the connection is better. That is how dead zones and a place for a router or extender are found.\n\n"
"• the big number is the signal strength in dBm: −55 and above is excellent, down to −67 good, down to −78 weak, below that very weak;\n"
"• the bar and the graph show the same at a glance; the graph covers the last half minute;\n"
"• best is the strongest value since you came here;\n"
"• live (green) means the value is fresh; not heard for N s means it has not been heard for a while;\n"
"• Tone plays a sound that rises as the signal gets stronger.\n\n"
"The device listens only to this network's channel, so the value updates several times a second. If the network is not heard for a while (the router may have changed channel), the device checks all channels by itself.\n\n"
"If My network is chosen, this screen follows it right away. To follow another one: Networks around → the network → Follow."),
("TX_DEC_BLE",
"ДЕКОДЕР · BLUETOOTH — пристрої Bluetooth поруч: телефони, годинники, навушники, мітки, датчики.\n\n"
"Такі пристрої кілька разів на секунду коротко повідомляють про себе («оголошення») на трьох каналах — 37, 38, 39. Декодер їх ловить і показує списком.\n\n"
"У кожному рядку:\n"
"• назва, яку пристрій повідомляє сам, або виробник (наприклад, «Apple-пристрій»), або «Невідомий пристрій»;\n"
"• праворуч — сила сигналу: сильний, середній, слабкий (ближче — сильніше);\n"
"• зелена крапка ліворуч — чули щойно (за 5 с);\n"
"• «почуто: N» — скільки разів, коли востаннє, і що це за оголошення: «можна під'єднатися», «лише оголошення» тощо.\n\n"
"Торкніться рядка — картка з усім, що відомо: виробник, адреса (постійна чи випадкова), тип, сила, канал.\n\n"
"Телефони змінюють випадкову адресу кожні кілька хвилин для приватності — тож один телефон буває в кількох рядках.\n\n"
"«Режим» — що слухати: «Bluetooth — швидко» (рекомендовано) чи «Bluetooth — економно»; «Канал» — усі по черзі або один; «Очистити» — почати список заново; «Ще…» — пауза й технічні подробиці.",
"DECODER · BLUETOOTH — Bluetooth devices nearby: phones, watches, earbuds, tags, sensors.\n\n"
"Such devices briefly announce themselves several times a second on three channels — 37, 38, 39. The decoder catches these announcements and lists the devices.\n\n"
"In each row:\n"
"• the name the device reports itself, or its maker (for example, Apple device), or Unknown device;\n"
"• on the right — signal strength: strong, medium, weak (closer is stronger);\n"
"• a green dot on the left — heard just now (within 5 s);\n"
"• heard: N — how many times, when last, and what kind of announcement: connectable, announce only and so on.\n\n"
"Tap a row for a card with everything known: maker, address (permanent or random), type, strength, channel.\n\n"
"Phones change their random address every few minutes for privacy — so one phone may appear in several rows.\n\n"
"Mode — what to listen to: Bluetooth — fast (recommended) or Bluetooth — economy; Channel — all in turn or one; Clear — start the list anew; More… — pause and technical details."),
("TX_DEC_ZIG",
"ДЕКОДЕР · РОЗУМНИЙ ДІМ — кадри мереж Zigbee, Thread і Matter (стандарт IEEE 802.15.4): датчики, лампи, розетки, вимикачі.\n\n"
"Ці мережі працюють на каналах 11–26 (2405–2480 МГц). Декодер перебирає канали сам (по ~3 с) або слухає вибраний («Канал»).\n\n"
"У кожному рядку (найновіші — згори):\n"
"• тип кадру: передача даних, маяк мережі, підтвердження, команда;\n"
"• канал і від кого → кому («усім» — розсилка всім у мережі);\n"
"• цілісність: «ціле» — кадр прийнято без помилок, «пошкоджене» — з помилками, «обрізане» — не вмістився в знімок.\n\n"
"Торкніться рядка — картка: мережа (PAN), адреси, довжина, номер кадру.\n\n"
"Вміст кадрів розумного дому зазвичай зашифрований — видно лише службові поля. Пристрої передають рідко, тож список росте повільно.",
"DECODER · SMART HOME — frames of Zigbee, Thread and Matter networks (IEEE 802.15.4): sensors, lamps, plugs, switches.\n\n"
"These networks use channels 11–26 (2405–2480 MHz). The decoder steps through the channels by itself (~3 s each) or listens to the chosen one (Channel).\n\n"
"In each row (newest at the top):\n"
"• frame type: data, network beacon, acknowledgement, command;\n"
"• channel and from → to (everyone means a broadcast to the whole network);\n"
"• integrity: intact — received without errors, damaged — with errors, cut off — did not fit into the snapshot.\n\n"
"Tap a row for a card: network (PAN), addresses, length, frame number.\n\n"
"Smart home frame contents are usually encrypted — only service fields are visible. The devices send rarely, so the list grows slowly."),
("TX_DEC_LORA",
"ДЕКОДЕР · LORA 2,4 ГГц — сигнали LoRa на 2,4 ГГц: пульти дронів ExpressLRS, далекобійні датчики, модулі SX1280.\n\n"
"LoRa передає «чірпами» — тонами, що ковзають частотою. Декодер їх розпізнає, але вміст не розшифровує: видно лише сам сигнал.\n\n"
"У кожному рядку (найновіші — згори):\n"
"• частота сигналу;\n"
"• ширина (кГц) і SF — «швидкість»: SF5–SF7 швидко на коротку відстань, SF10–SF12 повільно, зате далеко;\n"
"• тривалість і наскільки сигнал вищий за шум.\n\n"
"Діапазон оглядається вікнами по 16 МГц (2401, 2421, 2441, 2461, 2481 МГц) — по черзі або вибране («Канал»).\n\n"
"Торкніться рядка — картка з поясненням кожного числа.",
"DECODER · LORA 2.4 GHz — LoRa signals at 2.4 GHz: ExpressLRS drone remotes, long-range sensors, SX1280 modules.\n\n"
"LoRa transmits in chirps — tones sliding in frequency. The decoder recognises them but does not decode the content: only the signal itself is seen.\n\n"
"In each row (newest at the top):\n"
"• the signal frequency;\n"
"• width (kHz) and SF — the speed: SF5–SF7 fast at short range, SF10–SF12 slow but far;\n"
"• duration and how far the signal is above the noise.\n\n"
"The band is watched in 16 MHz windows (2401, 2421, 2441, 2461, 2481 MHz) — in turn or the chosen one (Channel).\n\n"
"Tap a row for a card explaining every number."),
("TX_DEC_REMOTE",
"ПУЛЬТИ 2,4 ГГц — виявити радіопульт і розібрати його сигнал.\n\n"
"Більшість пультів керування на 2,4 ГГц (поворотні камери, підвіси-стабілізатори, реле, іграшки) зроблено на чипах nRF24L01+ чи сумісних (Si24R1, BK2425, XN297). Прилад слухає весь діапазон і показує пакети такого пульта: діапазон, частоту (канал), швидкість, адресу й код (дані). Цих повних даних досить, щоб відтворити команду на іншому пристрої.\n\n"
"Як користуватись:\n"
"• Увімкніть пульт і натискайте кнопки поруч із приладом. Прилад сам перебирає канали 2,4 ГГц і за кілька секунд покаже рядок «Пульт …» з адресою.\n"
"• Торкніться рядка — відкриється картка з повними даними: діапазон, частота, швидкість (1 Мбіт/с, 2 Мбіт/с чи 250 кбіт/с), адреса, код (байти даних), CRC.\n"
"• Кожен новий код пишеться на картку у файл RC.CSV (його видно в «Картці» й на комп'ютері) — так зручно зібрати коди всіх кнопок.\n"
"• Типово прилад шукає лише в смузі 2,4 ГГц (2400–2483 МГц) — там більшість пультів, і так ловиться найшвидше.\n"
"• Якщо пульт на іншій частоті — кнопка «Діапазон» розширює пошук на весь придатний діапазон приладу (1840–2720 МГц) або дає задати початок і кінець вручну (рядки «Початок…» / «Кінець…», клавіатура частоти). Що вужчий діапазон — то швидше прилад вертається на кожну частоту й певніше ловить коротке натискання.\n"
"• Рядок — один пульт (за адресою). У картці — останній код і скільки різних кодів було; натискайте кнопки по черзі — кожен новий код пишеться в RC.CSV. «Чули N» — скільки пакетів прийнято (справжній пульт повторює, шум — ні).\n"
"• Знайшовши пульт, прилад ще кілька знімків лишається на його каналі — рядок одразу набирає «чули» й оновлює код.\n"
"• Пульт на іншому чипі (не nRF24/XN297) розібрати не вийде, але прилад однаково покаже жовтий рядок «Невідомий передавач» — частоту, довжину пачок, частку часу в ефірі й девіацію: видно, що пульт працює і де він. Рядок з'являється, коли той самий сигнал почуто двічі (на рекламних каналах Bluetooth — тричі й з позначкою «Імовірно Bluetooth»).\n"
"• Канали перебираються по черзі: прохід парних, прохід непарних — пульт на будь-якому каналі потрапляє в центр смуги.\n\n"
"Що означають дані:\n"
"• адреса — незмінний початок пакета (її пульт і приймач знають наперед); код — дані команди (стан кнопок, напрям повороту тощо);\n"
"• ширину адреси ефір не кодує: показуємо 5 байтів (типово для nRF24), решта — код; що саме адреса, видно по сталому початку в різних пакетах;\n"
"• формат: ShockBurst — адреса й дані; Enhanced ShockBurst — ще 9-бітне поле керування (лічильник пакетів і чи чекає пульт підтвердження приймача; так типово працюють nRF24L01+ і Si24R1). Порожні пакети з тією самою адресою — підтвердження від приймача.\n\n"
"Межі: пакети з 2-байтною CRC — ShockBurst і Enhanced ShockBurst (стала чи динамічна довжина). Знімок приладу — 1 мс, тож пакет 250 кбіт/с з понад ~20 байтами даних у нього не вміщується. Пульти Bluetooth — у режимах «Bluetooth», LoRa — у «LoRa 2,4 ГГц». Прилад лише слухає й нічого не передає.",
"2.4 GHz REMOTES — detect a radio remote and read its signal.\n\n"
"Most 2.4 GHz control remotes (pan/tilt cameras, gimbals, relays, toys) use nRF24L01+ or compatible chips (Si24R1, BK2425, XN297). The device listens across the band and shows such a remote's packets: band, frequency (channel), rate, address and code (data). This full data is enough to reproduce the command on another device.\n\n"
"How to use:\n"
"• Turn the remote on and press buttons near the device. It sweeps the 2.4 GHz channels by itself and within a few seconds shows a Remote … row with the address.\n"
"• Tap the row — a card opens with the full data: band, frequency, rate (1 Mbit/s, 2 Mbit/s or 250 kbit/s), address, code (data bytes), CRC.\n"
"• Every new code is written to the card as RC.CSV (visible in Memory card and on a computer) — handy to collect the codes of all buttons.\n"
"• By default the device searches only the 2.4 GHz band (2400–2483 MHz) — where most remotes are, and it catches them fastest there.\n"
"• If the remote is on another frequency, the Range button widens the search to the device's whole usable range (1840–2720 MHz) or lets you set the start and end by hand (the Start… / End… rows, frequency keypad). The narrower the range, the faster the device returns to each frequency and the more reliably it catches a short press.\n"
"• A row is one remote (by address). The card shows the last code and how many different codes there were; press buttons one by one — each new code is written to RC.CSV. Heard N is how many packets were received (a real remote repeats, noise does not).\n"
"• Once a remote is found, the device stays on its channel for a few more snapshots — the row quickly gains heard and updates the code.\n"
"• A remote on another chip (not nRF24/XN297) cannot be decoded, but the device still shows a yellow Unknown transmitter row — frequency, burst length, share of time on air and deviation: you see that the remote works and where it is. The row appears once the same signal is heard twice (three times on Bluetooth advertising channels, marked Probably Bluetooth).\n"
"• Channels are swept in turn: a pass of even channels, then a pass of odd ones — a remote on any channel lands in the middle of the band.\n\n"
"What the data means:\n"
"• the address is the constant start of the packet (known in advance to remote and receiver); the code is the command data (button states, pan direction, etc.);\n"
"• the air does not encode the address width: we show 5 bytes (typical for nRF24), the rest is the code; the true address is the part that stays constant across packets;\n"
"• format: ShockBurst — address and data; Enhanced ShockBurst — plus a 9-bit control field (packet counter and whether the remote expects the receiver to acknowledge; the default for nRF24L01+ and Si24R1). Empty packets with the same address are acknowledgements from the receiver.\n\n"
"Limits: packets with a 2-byte CRC — ShockBurst and Enhanced ShockBurst (static or dynamic length). A device snapshot is 1 ms, so a 250 kbit/s packet with more than ~20 data bytes does not fit. Bluetooth remotes are in the Bluetooth modes, LoRa in LoRa 2.4 GHz. The device only listens and transmits nothing."),
("TX_DEV",
"РОЗУМНИЙ ДІМ — куди дістає сигнал пристрою Wi-Fi.\n\n"
"Автоматичні вимикачі, розумні розетки, перемикачі навантаження, датчики й реле на Wi-Fi (Sonoff, Tuya, Shelly, eWeLink, ESPHome…) з'єднуються з роутером. Коли пристрій «слабо добиває», він губить зв'язок або зовсім не підключається. Тут видно, як сильно пристрій чути в різних місцях — тобто куди його сигнал ще доходить і де поставити роутер чи підсилювач.\n\n"
"Як користуватись:\n"
"• Станьте біля пристрою (наприклад, біля щитка). Прилад сам слухає всі канали Wi-Fi і за кілька секунд покаже вгорі «Поруч: …» — найсильніший пристрій поруч. Торкніться цієї картки або кнопки «Стежити».\n"
"• Пристрій мовчить і не з'являється? Увімкніть чи вимкніть його в застосунку — він передасть кадри й з'явиться.\n"
"• Тепер ходіть із приладом у бік роутера (або туди, де думаєте поставити роутер чи підсилювач). Велике число — сила сигналу пристрою тут, у дБм; чим ближче до нуля, тим сильніше: −55 і вище — відмінно, до −67 — добре, до −78 — слабко (може губитись), нижче −80 — на межі: звідти пристрій уже не дістане.\n"
"• «Позначка» запам'ятовує місце (точка 1, 2, 3…) — так видно, де сигнал ще є, а де вже ні. Точки пишуться на картку (DEVSIG.CSV), їх видно в «Картці».\n"
"• «Тон» — клацання на кожен кадр пристрою; вищий тон — сильніший сигнал: можна ходити, не дивлячись на екран. Світлодіод: зелений — надійно, жовтий — може губитись, червоний — на межі, синій — пристрою зараз не чути.\n"
"• Не чути 20 с — прилад сам шукає пристрій на інших каналах (роутер міг змінити канал).\n\n"
"Що означають рядки переліку:\n"
"• назва — виробник за адресою пристрою: Espressif — зазвичай Sonoff, Shelly, ESPHome, Tasmota; також Tuya, Xiaomi, Aqara, Broadlink…; зеленим — виробники розумного дому; «…A1:B2:C3» — кінець адреси, щоб розрізнити однакові;\n"
"• «канал 6 · my_home» — канал і мережа, з якою пристрій говорить; «кадрів/хв» — як часто він передає;\n"
"• «шукає «my_home» — не підключений» — пристрій кличе свою мережу, але не з'єднаний: часто це й є «не добиває»;\n"
"• «Телефон/ноутбук» — випадкова адреса (так ховаються телефони й ноутбуки); їх не пропонуємо.\n\n"
"Межі: прилад лише слухає й нічого не передає, тож чує те, що пристрій передає сам. Bluetooth- і Zigbee-пристрої тут не показуються (Zigbee цей приймач чує лише уривками — див. «Декодер»). Сила, яку бачить прилад, приблизно така, як її чув би роутер на тому самому місці.",
"SMART HOME — where the signal of a Wi-Fi device reaches.\n\n"
"Smart breakers, smart plugs, transfer switches, sensors and relays on Wi-Fi (Sonoff, Tuya, Shelly, eWeLink, ESPHome…) talk to a router. When a device reaches poorly, it drops the link or never connects. Here you see how strongly the device is heard in different places — that is, how far its signal still gets and where to put a router or an extender.\n\n"
"How to use:\n"
"• Stand next to the device (for example, at the switchboard). The receiver listens to all Wi-Fi channels by itself and in a few seconds shows Nearby: … at the top — the strongest device close to you. Tap that card or the Follow button.\n"
"• The device stays silent and does not appear? Switch it on or off in its app — it will send frames and show up.\n"
"• Now walk with the receiver towards the router (or to where you plan to put a router or an extender). The big number is the device signal here in dBm; the closer to zero, the stronger: −55 and above — excellent, down to −67 — good, down to −78 — weak (may drop out), below −80 — at the edge: from there the device will not reach.\n"
"• Mark remembers the spot (point 1, 2, 3…) — so you see where the signal still is and where it is gone. Points are written to the card (DEVSIG.CSV) and can be viewed in Memory card.\n"
"• Tone clicks on every frame of the device; a higher tone means a stronger signal, so you can walk without looking. The LED: green — reliable, yellow — may drop out, red — at the edge, blue — the device is not heard right now.\n"
"• Not heard for 20 s — the receiver searches for the device on other channels by itself (the router may have changed channel).\n\n"
"What the list lines mean:\n"
"• the name is the maker by the device address: Espressif usually means Sonoff, Shelly, ESPHome, Tasmota; also Tuya, Xiaomi, Aqara, Broadlink…; smart home makers are green; …A1:B2:C3 is the end of the address to tell identical ones apart;\n"
"• channel 6 · my_home — the channel and the network the device talks to; frames/min — how often it transmits;\n"
"• looking for «my_home» — not connected — the device calls its network but is not connected: often exactly the poor reach;\n"
"• Phone/laptop — a random address (phones and laptops hide this way); they are not suggested.\n\n"
"Limits: the receiver only listens and transmits nothing, so it hears what the device sends by itself. Bluetooth and Zigbee devices are not shown here (this receiver hears Zigbee only in fragments — see Decoder). The strength the receiver sees is about what a router would hear at the same spot."),
]

# підказки під рядками меню (сірим): (id, uk, en)
HN = [
("H_INFO", "опис розділу простими словами", "this section in plain words"),
("H_FREQ", "набрати частоту цифрами", "type a frequency with digits"),
("H_OCC", "скільки часу кожна частота зайнята — видно постійні передавачі", "how much of the time each frequency is busy — shows constant transmitters"),
("H_PRESETS", "Wi-Fi, Bluetooth, Zigbee, пульти — без вводу частоти", "Wi-Fi, Bluetooth, Zigbee, remotes — no typing"),
("H_PS_WIFI", "канал роутера; 1, 6 і 11 не перекриваються", "router channel; 1, 6 and 11 do not overlap"),
("H_PS_BLE", "рекламний канал Bluetooth — тут видно всі пристрої поруч", "Bluetooth advertising channel — every nearby device shows here"),
("H_PS_ZIG", "канал Zigbee / Thread — розумний дім", "Zigbee / Thread channel — smart home"),
("H_PS_NRF", "типовий канал пультів nRF24 — дрони, іграшки, камери", "typical nRF24 remote channel — drones, toys, cameras"),
("H_STEP", "на скільки зсуває ◀ ▶", "how far ◀ ▶ moves"),
("H_SPAN", "ширше — більше видно, вужче — детальніше", "wider shows more, narrower shows detail"),
("H_GAIN", "авто — сам; вручну — рівень у рядку нижче", "auto by itself; manual — level in the next line"),
("H_FILTER", "«авто» підходить майже завжди", "auto suits almost always"),
("H_AVG", "сильне — спокійніше, повільніше", "heavy is calmer, slower"),
("H_PEAK", "жовті точки пам'ятають найвищий рівень", "yellow dots remember the highest level"),
("H_MARKER", "частота й рівень під позначкою", "frequency and level at the marker"),
("H_AUTOSCALE", "підібрати висоту графіка під сигнали", "fit the graph height to the signals"),
("H_PAUSE", "зупинити картинку, щоб роздивитися", "freeze the picture to look closer"),
("H_SCAN", "сам шукає, де передають, і вмикає звук", "finds transmissions and plays them"),
("H_PANO", "увесь діапазон на одному екрані", "the whole range on one screen"),
("H_HUNT", "знайти, де стоїть передавач", "find where a transmitter is"),
("H_CHAN", "зайнятість каналів Wi-Fi", "Wi-Fi channel airtime"),
("H_INTERF", "що заважає Wi-Fi", "what disturbs Wi-Fi"),
("H_SPEC", "графік сигналів і водоспад", "signal graph and waterfall"),
("H_NETS", "мережі навколо: назва, канал, сила", "networks around: name, channel, strength"),
("H_RESET_SURVEY", "почати підрахунок заново", "start counting again"),
("H_LISTEN", "звук із цієї частоти в динамік", "sound from this frequency on the speaker"),
("H_PACKETS", "прийняті повідомлення LoRa / nRF24", "received LoRa / nRF24 messages"),
("H_BAND", "діапазон для «Скан»", "band for Scan"),
("H_PRESET", "частота й швидкість LoRa", "LoRa frequency and rate"),
("H_STOP", "зупинити приймання модуля", "stop the module"),
("H_BRIGHT", "яскравість підсвітки екрана", "screen backlight"),
("H_VOLUME", "гучність динаміка", "speaker volume"),
("H_BATSAVE", "гасити екран без дотиків", "dim the screen without touches"),
("H_BATINFO", "напруга, заряд, звідки живлення", "voltage, charge, power source"),
("H_DC", "прибрати стовпчик у центрі спектра", "remove the spike in the middle"),
("H_FLIP", "якщо тримаєте пристрій догори дриґом", "if you hold the device upside down"),
("H_LANG", "мова меню", "menu language"),
("H_CAL", "якщо дотик потрапляє не туди", "if a tap lands in the wrong place"),
("H_HELP", "як користуватись пристроєм", "how to use the device"),
("H_RESETCFG", "повернути все як було спочатку", "bring everything back to the start"),
("H_VOLUP", "голосніше", "louder"),
("H_VOLDOWN", "тихіше", "quieter"),
("H_SQUELCH", "глушить шипіння без сигналу; 0 — вимкнено", "mutes hiss without a signal; 0 is off"),
("H_LSTEP", "на скільки зсуває ◀ ▶", "how far ◀ ▶ moves"),
("H_MODE", "NFM — рації; WFM — широка FM; AM; CW — морзе", "NFM walkie-talkies; WFM wide FM; AM; CW Morse"),
("H_LSCAN", "сам шукає сигнали й перемикається між ними", "finds signals and hops between them"),
("H_SCANBAND", "ISM — 2300–2483; весь — 1840–2720 МГц", "ISM 2300–2483; full 1840–2720 MHz"),
("H_SKIP", "сканер більше не зупинятиметься тут", "the scanner will not stop here again"),
("H_USB", "як підключити плату до комп'ютера", "how to connect the board to a computer"),
("H_LIMITS", "що приймач може і чого не може", "what the receiver can and cannot do"),
("H_DECMODE", "BLE у знімках чи безперервно, Zigbee, чірпи LoRa 2,4", "BLE snapshots or continuous, Zigbee, LoRa 2.4 chirps"),
("H_AFC", "підстроює частоту за прийнятими пакетами BLE", "tunes the frequency from received BLE packets"),
("H_REMOTES", "коди пультів PT2262/EV1527 через CC1101 або SX127x", "PT2262/EV1527 remote codes via CC1101 or SX127x"),
("H_CARD", "файли на microSD: знімки сигналу, екрана, журнали", "files on microSD: signal and screen snapshots, logs"),
("H_RECORD", "16 380 відліків IQ з цієї частоти → картка", "16,380 IQ samples from this frequency to the card"),
("H_SHOT", "зображення екрана → картка (PNG)", "screen image to the card (PNG)"),
("H_SERIES", "22 знімки IQ по всьому діапазону → картка", "22 IQ snapshots across the whole range to the card"),
("H_LOGCSV", "рядки звіту → INTF.CSV на картці", "report rows to INTF.CSV on the card"),
("H_DELETE", "стерти вибраний файл", "delete the selected file"),
("H_WIPE", "стерти всі файли теки EFIR (спершу спитає)", "delete every file in EFIR (asks first)"),
("H_WIPE_YES", "усі файли теки EFIR зникнуть назавжди", "every file in EFIR is gone for good"),
("H_DEL_ONE", "файл зникне з картки назавжди", "the file is gone from the card for good"),
("H_DEL_PAIR", "разом із парою: запис IQ і його опис", "together with its pair: IQ recording and description"),
("H_DV_CLEAR", "забути пристрої й мережі, слухати з нуля", "forget devices and networks, listen from scratch"),
("H_REFRESH", "перечитати картку після заміни", "re-read the card after swapping it"),
("H_SETG_SCREEN", "яскравість, гучність, мова, економія батареї", "brightness, volume, language, battery saver"),
("H_SETG_RX", "підсилення, ширина прийому, вигляд графіка", "gain, bandwidth, how the graph looks"),
("H_SETG_DEVICE", "батарея, картка, сенсор, комп'ютер, скидання", "battery, card, touch, computer, reset"),
("H_GAINLVL", "коли «Підсилення» — «вручну»", "when Gain is manual"),
("H_RESET_YES", "усе як спочатку; калібрування сенсора лишиться", "back to the start; touch calibration stays"),
("H_RESET_NO", "нічого не змінювати", "change nothing"),
("H_W_NETS", "назва, канал, сила й захист кожної мережі", "name, channel, strength, security of each"),
("H_W_CHAN", "де вільніше: порада 1, 6 чи 11", "which is freer: advice 1, 6 or 11"),
("H_W_INTERF", "джерела перешкод і на яких каналах", "interference sources and their channels"),
("H_W_HUNT", "виберіть джерело — Шукач поведе до нього", "pick a source — Hunt leads you to it"),
("H_W_SIGNAL", "де мережа ловить краще — для роутера", "where the network is best — for the router"),
("H_DM_SNAP", "повільніше, зате менше навантаження", "slower but lighter"),
("H_DM_CONT", "пакети в десятки разів швидше", "packets dozens of times faster"),
("H_DM_ZIG", "датчики, лампи, розетки розумного дому", "smart home sensors, lamps, plugs"),
("H_DM_LORA", "пульти дронів ExpressLRS, датчики LoRa", "ExpressLRS drone remotes, LoRa sensors"),
("H_DM_REMOTE", "радіопульти 2,4 ГГц: камери, підвіси, реле", "2.4 GHz remotes: cameras, gimbals, relays"),
("H_DEC_DIAG", "лічильники для перевірки приймача", "counters for checking the receiver"),
("H_DEC_CH_AUTO", "перебирати самому — так чути більше", "step through by itself — hears more"),
("H_W_MYNET", "своя мережа — на каналах і в перешкодах", "mark yours — shown on channels and interference"),
("H_W_FORGET", "не позначати жодної або вибрати іншу", "mark none or pick another one"),
("H_W_QUIET", "лише слухати, без запитів — не видає себе", "only listen, send nothing — stays unseen"),
("H_W_REPORT", "мережі, канали, перешкоди → файли CSV на картці", "networks, channels, noise → CSV on the card"),
("H_HOME", "усі розділи — плитки головного екрана", "all sections: the home screen tiles"),
("H_LM_NFM", "вузька FM: рації, радіомікрофони", "narrow FM: walkie-talkies, radio mics"),
("H_LM_AM", "амплітудна: авіазв'язок, старі системи", "amplitude: airband, older systems"),
("H_LM_WFM", "широка FM: мовлення, відеопередавачі", "wide FM: broadcast, video senders"),
("H_LM_CW", "незатухаючі коливання: азбука Морзе", "continuous wave: Morse code"),
]

# Заголовки тем: короткий — у шапці «ДОВІДКА · …», довший — у списку «Довідки».
TITLES = {
"TX_START":  ("З чого почати", "Getting started", "З чого почати", "Getting started"),
"TX_HELP":   ("Як користуватись", "How to use", "Як користуватись пристроєм", "How to use the device"),
"TX_SPEC":   ("Спектр", "Spectrum", "Спектр — сигнали поруч", "Spectrum — signals nearby"),
"TX_PANO":   ("Панорама", "Panorama", "Панорама — весь діапазон", "Panorama — the whole range"),
"TX_LISTEN": ("Слухати", "Listen", "Слухати — звук у динамік", "Listen — sound on the speaker"),
"TX_CHAN":   ("Канали Wi-Fi", "Wi-Fi channels", "Канали Wi-Fi — де вільно", "Wi-Fi channels — find a free one"),
"TX_INTERF": ("Перешкоди", "Interference", "Перешкоди — що заважає Wi-Fi", "Interference — what disturbs Wi-Fi"),
"TX_HUNT":   ("Шукач", "Hunt", "Шукач — знайти передавач", "Hunt — find a transmitter"),
"TX_DECODE": ("Декодер", "Decoder", "Декодер — цифрові пристрої", "Decoder — digital devices"),
"TX_EXT":    ("Модулі", "Modules", "Модулі — вбудований і зовнішні", "Modules — built-in and external"),
"TX_SET":    ("Налаштування", "Settings", "Налаштування", "Settings"),
"TX_CARD":   ("Картка пам'яті", "Memory card", "Картка пам'яті", "Memory card"),
"TX_CAL":    ("Калібрування", "Calibration", "Калібрування сенсора", "Touch calibration"),
"TX_USB":    ("Комп'ютер", "Computer", "Підключення до комп'ютера", "Connecting to a computer"),
"TX_LIMITS": ("Можливості", "Limits", "Що може і чого не може", "What it can and cannot do"),
"TX_WIFI":   ("Wi-Fi", "Wi-Fi", "Wi-Fi — мережі, канали, перешкоди", "Wi-Fi — networks, channels, noise"),
"TX_NETS":   ("Мережі навколо", "Networks around", "Мережі навколо", "Networks around"),
"TX_NETSIG": ("Сила сигналу", "Signal strength", "Сила сигналу моєї мережі", "Signal of my network"),
"TX_DEV":    ("Розумний дім", "Smart home", "Розумний дім — куди дістає сигнал", "Smart home — where the signal reaches"),
"TX_DEC_BLE":  ("Декодер Bluetooth", "Bluetooth decoder", "Декодер: Bluetooth", "Decoder: Bluetooth"),
"TX_DEC_ZIG":  ("Декодер Zigbee", "Zigbee decoder", "Декодер: розумний дім (Zigbee)", "Decoder: smart home (Zigbee)"),
"TX_DEC_LORA": ("LoRa 2,4 ГГц", "LoRa 2.4 GHz", "Декодер: LoRa 2,4 ГГц", "Decoder: LoRa 2.4 GHz"),
"TX_DEC_REMOTE": ("Пульти 2,4 ГГц", "2.4 GHz remotes", "Декодер: пульти 2,4 ГГц", "Decoder: 2.4 GHz remotes"),
}
# Порядок тем у «Довідці».
HELP_ORDER = ["TX_START", "TX_HELP", "TX_SPEC", "TX_PANO", "TX_LISTEN", "TX_WIFI", "TX_NETS", "TX_NETSIG", "TX_DEV", "TX_CHAN", "TX_INTERF", "TX_HUNT",
              "TX_DECODE", "TX_DEC_BLE", "TX_DEC_ZIG", "TX_DEC_LORA", "TX_DEC_REMOTE", "TX_EXT", "TX_SET", "TX_CARD", "TX_CAL", "TX_USB", "TX_LIMITS"]

assert set(TITLES) == {t[0] for t in TX}, ("заголовки тем не збігаються з TX", set(TITLES) ^ {t[0] for t in TX})
assert all(h in TITLES for h in HELP_ORDER)

def cstr(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'

with open(OUT, "w", encoding="utf-8") as o:
    o.write("/* Згенеровано tools/gen/texts.py — не правити вручну. Описи розділів простими словами (uk/en) і підказки під рядками меню. */\n#pragma once\n\n")
    o.write("typedef enum { " + ", ".join(t[0] for t in TX) + ", TX_COUNT } text_id_t;\n")
    o.write("typedef enum { H_NONE, " + ", ".join(h[0] for h in HN) + ", H_COUNT } hint_id_t;\n\n")
    for li, lang in enumerate(["uk", "en"]):
        o.write("static const char *const ui_texts_%s[TX_COUNT] = {\n" % lang)
        for t in TX: o.write("    " + cstr(t[1 + li]) + ",\n")
        o.write("};\n")
        o.write("static const char *const ui_hints_%s[H_COUNT] = {\n    \"\",\n" % lang)
        for h in HN: o.write("    " + cstr(h[1 + li]) + ",\n")
        o.write("};\n")
    for li, lang in enumerate(["uk", "en"]):
        o.write("static const char *const ui_titles_%s[TX_COUNT] = {\n" % lang)
        for t in TX: o.write("    " + cstr(TITLES[t[0]][li]) + ",\n")
        o.write("};\n")
        o.write("static const char *const ui_tlabels_%s[TX_COUNT] = {\n" % lang)
        for t in TX: o.write("    " + cstr(TITLES[t[0]][2 + li]) + ",\n")
        o.write("};\n")
    o.write("static const unsigned char ui_help_order[] = {" + ", ".join(HELP_ORDER) + "};\n")
    o.write("#define HELP_N %d\n" % len(HELP_ORDER))
    o.write("extern int ui_lang;\n")
    o.write("static inline const char *TX(text_id_t id) { return (ui_lang & 1 ? ui_texts_en : ui_texts_uk)[id]; }\n")
    o.write("static inline const char *HN(hint_id_t id) { return id ? (ui_lang & 1 ? ui_hints_en : ui_hints_uk)[id] : NULL; }\n")
    o.write("static inline const char *TXT(text_id_t id) { return (ui_lang & 1 ? ui_titles_en : ui_titles_uk)[id]; }\n")
    o.write("static inline const char *TXL(text_id_t id) { return (ui_lang & 1 ? ui_tlabels_en : ui_tlabels_uk)[id]; }\n")
print("texts.h:", os.path.getsize(OUT), "байт;", len(TX), "описів,", len(HN), "підказок")
