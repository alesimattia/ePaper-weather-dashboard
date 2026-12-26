---
name: Sensore Indoor (BME680, BME280, BMP280 o HS3003) - selezione, precisione e tipi
description: un solo #define INDOOR_SENSOR <modello> in Indoor.h include Sensor_<modello>.h e la sola libreria di quel sensore; contratto dei file Sensor_*, HAS_HUMIDITY/HAS_PRESSURE/HAS_IAQ nei consumatori, NEXT_POLL; HS3003 (libreria HS300x di Döbler, non Arduino_HS300x; begin() avvia una misura, lettura con le funzioni native: svuota, avvia, 40 ms, poi getMeasurement() o readMeasurement(); 400 kHz massimi, Modulino V0.5+ ha un altro sensore); guasto I2C silenzioso di Adafruit, controllo di range unico, ctrl_hum riletto col BME280; scadenza del campione a un periodo e mezzo; BSEC espone ogni output come float generico; risoluzione e accuratezza da datasheet, i tipi di Indoor::Sample e le riduzioni solo al display
type: reference
---

## Selezione del sensore

- `Indoor.h`: `#define INDOOR_SENSOR BME680` (attivo) sotto `#ifndef`, così test e build lo passano con
  `-DINDOOR_SENSOR=HS3003`. `#include INDOOR_HEADER(INDOOR_SENSOR)` → `Sensor_<modello>.h` nella root;
  nome senza file = errore `Sensor_X.h: No such file`. Scelta dell'utente: un file per sensore.
- L'include calcolato va bene solo per il file locale: arduino-cli trova la libreria mancante con una regex
  sulla riga `#include <...>` dell'errore di g++, quindi l'`#include` della libreria dentro `Sensor_*.h` deve
  restare letterale.
- Contratto di `Sensor_<modello>.h` (scritto in `Indoor.h` sopra l'include): libreria, `INDOOR_TAG`,
  `INDOOR_I2C_ADDR`, `Indoor::HAS_HUMIDITY/HAS_PRESSURE/HAS_IAQ`, `Indoor::NEXT_POLL` (puntatore, `nullptr`
  senza scadenza propria), `detail::BOSCH_ID` (`{}` se non Bosch), `startSensor(addr)`, `readSensor(Reading&)`,
  `sampleAccepted(const Reading&)` (solo il BME680 ci salva lo stato BSEC). Vanno definiti tutti: `if constexpr`
  fuori da un template non evita la ricerca del nome.
- Regola dell'utente: la misura la innesca solo `Indoor::poll()` in `Indoor.h`; richiesta, attesa e lettura
  specifiche stanno nella `readSensor()` del `Sensor_*.h`, usando il più possibile le funzioni native della
  libreria (niente cicli di attesa o timeout propri se la libreria li ha).
- Comune in `Indoor.h`: `Reading` (float a `NAN` se non misurati), `inRange()`, `Sample`, `begin()`, `poll()`,
  `expireIfStale()`, `shown*()`, `I2C_DEBUG`. Pin e clock (`INDOOR_SDA_PIN`, `INDOOR_SCL_PIN`,
  `INDOOR_I2C_CLOCK_HZ` 400 kHz) uguali per ogni sensore.
- I consumatori non nominano il sensore: `Weather.h` usa `if constexpr (Indoor::HAS_*)`, `Tuya.h` niente (gli 0
  sono già in `Sample`), il `.ino` assegna `hooks.msUntilSensorPoll = Indoor::NEXT_POLL`.
  `tools/layout_preview.py` NON legge il define: disegna sempre il riquadro del BME680 (umidità, IAQ, badge
  TUYA ERR), per regola dell'utente in CLAUDE.md; un cambio di sensore non rigenera le anteprime.
- Range unico in `inRange()`: T in (-40, 85] °C, RH 0..100, P 300..1100 sulle sole grandezze misurate; i
  confronti scartano il NaN; -40 °C esatti esclusi perchè sono la lettura di soli zeri dell'HS3003.
- Senza scadenza propria (tutti tranne il BME680): ciclo interno, nessun risveglio di notte, nessuna NVS, vedi
  [[scheduler_task_table]].
- Flash / DRAM statica sul 9.7" (Mac, core 3.3.13, con `Env_template.h`; l'`Env.h` vero aggiunge ~200 B di flash): BME680 1561964 / 80040, BME280 1511896 / 79400, BMP280
  1510856 / 79376, HS3003 1506360 / 79336.
- `I2C_DEBUG` 0 (acceso solo nel bring-up): coi Bosch indirizzi 0x76/0x77, chip ID 0xD0 (0x61 / 0x60 / 0x58) e
  clock massimo dal blocco `BOSCH_ID`; con l'HS3003 solo livelli delle linee e presenza.

## HS3003 (HS300x 1.0.0 di P. Döbler)

- Modulo: Arduino Modulino Thermo V0.4 o precedente (chip argentato, 0x44 fisso). Dalla V0.5 monta un GXHT30C
  (nero, 0x45, compatibile SHT3x), non supportato: servirebbe un altro `Sensor_*.h` con la libreria SHT31.
- `Arduino_HS300x` scartata: legge i bit di stato dai 2 MSB della temperatura invece che dal primo byte
  dell'umidità, quindi non riconosce un dato stale; inoltre misura una volta per grandezza.
- Clock massimo 400 kHz (datasheet Renesas); l'"1 MHz" del PDF Arduino vale per il GXHT30C. Nessuna delle due
  librerie imposta il clock.
- Protocollo: scrittura del solo indirizzo = richiesta di misura; 14 bit T+RH 33,9-34,1 ms tipici, massimo non
  dichiarato; stato 00 = mai letto, 01 = già letto. Nessun CRC, chip ID solo nei 10 ms dopo l'accensione.
- `readSensor()`: `isMeasurementReady()` a vuoto, `startMeasurement()`, `delay(40)`, poi `isMeasurementReady() ?
  getMeasurement() : readMeasurement()`. Tipico 40 ms e 3 transazioni; misura lenta o richiesta persa recuperate
  nello stesso ciclo; senza risposta ~140 ms e `NAN`, scartato da `inRange()`.
- **Trappola**: `HS300x::begin()` e la sonda di `Wire` scrivono il solo indirizzo, quindi lasciano un risultato
  mai letto; `readMeasurement()` da sola legge subito dopo la richiesta e lo prende per nuovo, a ogni ciclo quello
  di 5 minuti prima. L'attesa evita il dato vecchio (la misura nuova sovrascrive il residuo), la lettura a vuoto lo
  evita quando la misura tarda o la richiesta si perde.
- Svuotare e poi chiamare subito `readMeasurement()` è corretto da datasheet (§6.6: i bit di stato servono a
  questo) ma scartato: ~37 letture a passo di 1 ms anche a cavallo della fine misura, dove il datasheet non dice se
  la lettura consuma il dato nuovo. `Arduino_HS300x` fa lo stesso schema scelto qui (35 ms, poi controlli).
- HS300x 1.0.0 è l'unica versione pubblicata. Col core 3.3.13 la scrittura vuota è `i2c_master_probe()` (START,
  indirizzo, STOP a 100 kHz), cioè la richiesta di misura; `delay(n)` dura fra n-1 e n ms.
- Lo protegge `test/test_indoor.cpp` (HS3003 finto in `test/stub/HS300x.h`, con misura lenta e richieste perse).
- Riquadro: T riga 1, RH riga 2, righe 3-4 vuote. Datasheet: T ±0,25 °C (0-70 °C), RH ±2,5 %RH (20-80 %RH).

## BMP280 (Adafruit BMP280 3.0.0)

- Senza umidità: T in riga 1, pressione in riga 2, righe 3-4 vuote; `Sample.humidity` 0.
- Tuya riceve sempre le 5 property con 0 per le grandezze non misurate, per regola dell'utente e con qualunque
  sensore. Vedi [[tuya_module]].
- `bmp.begin(addr)` (chip ID atteso `BMP280_CHIPID` 0x58; 0x56/0x57 sono campioni) poi
  `setSampling(MODE_FORCED, X1, X1, FILTER_OFF)` in `startSensor()`.
- Nessun controllo di reset: `takeForcedMeasurement()` riscrive l'intero `ctrl_meas`
  (osrs_t, osrs_p, mode) da `_measReg` a ogni misura, e `config` a reset = filtro spento e
  t_sb 0, cioè quanto impostato. Stesso guasto I2C silenzioso di Adafruit BME280
  (`read8/read24` ignorano l'esito; su bus morto STATUS letto = 0xF3, bit 0x08 a zero,
  quindi il while di attesa esce): la lettura la scarta `inRange()`.
- Un modulo venduto come BME280 che logga chip ID 0x58 è un BMP280: va impostato `INDOOR_SENSOR BMP280`.

## BME280 con Adafruit BME280 2.3.0

- `bme.begin(addr, &Wire)` dopo `Wire.begin(SDA, SCL)`: il `Wire.begin()` interno di BusIO
  a bus avviato (core 3.3.12) fa solo `log_w` e non tocca pin nè clock. Poi
  `applySampling()`, che imposta `MODE_FORCED`, X1 su temperatura, pressione e umidità e
  `FILTER_OFF` (enum membri della classe, vanno qualificati `Adafruit_BME280::`); il
  default della libreria è normal x16 continuo.
- **Guasto I2C silenzioso**: `read8/read16/read24` ignorano l'esito di
  `write_then_read` e restituiscono il buffer non riempito (byte 0 = indirizzo del
  registro). `takeForcedMeasurement()` ritorna true a bus morto (stato letto 0xF3, bit
  0x08 a zero). La temperatura che ne esce è ~+180 °C e la scarta `inRange()`.
- **Reset del chip da sè**: la libreria Adafruit non rilegge mai il registro `ctrl_hum`
  (0xF2) e tiene la configurazione in una copia software. Un reset del sensore riporta a zero
  il sovracampionamento dell'umidità (umidità saltata), ma la libreria dà NaN sull'umidità solo
  per la propria configurazione, quindi non se ne accorge e il chip risponde con un valore
  plausibile ma falso. `readSensor()` rilegge `ctrl_hum` via Wire a ogni poll, all'indirizzo con cui
  il sensore è stato avviato: una lettura I2C fallita scarta la lettura; i bit 2..0 diversi da
  X1 (reset avvenuto) riapplicano il campionamento con `applySampling()` e scartano la lettura,
  che riparte al ciclo dopo.
- Forced X1: misura ~10 ms, nessun autoriscaldamento a 1/300 Hz, temperatura non
  compensata. Datasheet: T ±0,5 °C a 25 °C, RH ±3 %RH, P assoluta ±1 hPa e relativa
  ±0,12 hPa; risoluzione a x1: T 0,005 °C, P 2,62 Pa.
- Col ciclo interno le letture distano esattamente `CYCLE_S`: `INDOOR_SAMPLE_MAX_AGE_MS`
  (un periodo e mezzo, 450 s) tollera una lettura persa e fa scadere il campione alla seconda,
  come col BME680, il cui poll cade a un periodo più il margine.
- Rischio residuo noto: se il bit "measuring" non è ancora alto quando
  `takeForcedMeasurement()` lo legge, si leggono i dati della misura precedente (al più un
  ciclo di ritardo, mai un valore inventato).

## Il float di BSEC non dice niente sulla natura del dato

`bsec_output_t` (`bsec2/src/inc/bsec_datatypes.h`) ha **un solo campo per il
valore**, qualunque sia la grandezza:

```c
int64_t time_stamp;
float   signal;      // temperatura, umidità, pressione, IAQ, gas, CO2 eq...
uint8_t signal_dimensions;
uint8_t sensor_id;   // discrimina quale grandezza sia
uint8_t accuracy;    // 0-3, solo per i virtual sensor che la popolano
```

`bsecData` è un alias di questa struct. Quindi "nel codice è float" descrive la
firma di un'API generica, non il dato: quattro grandezze su cinque sono float
solo perchè BSEC non ha altro campo da offrire. L'unico tipo che porta
informazione è `accuracy`, dichiarato `uint8_t` e documentato come enumerazione
0..3 nella struct stessa.

## Risoluzione e accuratezza, da datasheet BME680

| Grandezza | Risoluzione di uscita | Accuratezza |
|---|---|---|
| Temperatura | 0,01 °C | ±0,5 °C a 25 °C; ±1,0 °C su 0-65 °C |
| Umidità | 0,008 %RH (rumore 0,01 %RH) | ±3 %RH fra 20 e 80 %RH a 25 °C |
| Pressione | 0,18 Pa, cioè 0,0018 hPa | relativa ±0,12 hPa |
| IAQ (BSEC) | 1 punto su scala 0-500 | la dichiara `iaqAccuracy`, non una tolleranza |

L'accuratezza **assoluta** della pressione non compare nel datasheet Bosch
consultato; fonti terze citano ±1 hPa, quindi va presa con cautela. Quella
relativa basta comunque a decidere, perchè la pressione atmosferica si legge
per tendenza.

## Quali decimali sono informazione

- **Temperatura, sì.** La risoluzione sta due ordini di grandezza sotto
  l'accuratezza assoluta, ma la ripetibilità è molto migliore di quest'ultima:
  il primo decimale non dà il valore vero con quella precisione, però rende
  visibili le variazioni reali, che in un ambiente chiuso è quello che si
  guarda.
- **Pressione, sì.** La libreria bsec2 (1.10.2610) converte la pressione grezza da Pa a
  hPa (`data.pressure *= 0.01f` in `Bsec2::run()`) prima di BSEC, quindi
  `BSEC_OUTPUT_RAW_PRESSURE` è già in hPa e `Indoor.h` non divide (dividendo per 100 il
  display e Tuya mostravano 10 mBar). I decimali in hPa sono misura e non cifre inventate; il primo sta due ordini
  sopra la risoluzione e all'ordine dell'accuratezza relativa.
- **Umidità, marginale.** Il sensore risolve il centesimo di punto percentuale
  ma il valore vero può stare tre punti più in là: fra 47,3 % e 47 % non c'è
  differenza misurabile, resta utile solo per la deriva.
- **IAQ, no.** Non è una misura fisica ma l'uscita di un classificatore, con
  scala 0-500 e risoluzione 1; l'incertezza la dichiara `iaqAccuracy`. Il float
  è un artefatto dell'API.

## I tipi di Indoor::Sample

```c
float    temperature;   // unico con decimale significativo
uint8_t  humidity;      // 0-100, arrotondata
uint16_t pressure;      // mBar, numericamente identici agli hPa
uint16_t iaq;           // 0-500
uint8_t  iaqAccuracy;   // 0-3
```

I campi ci sono con ogni sensore, a 0 se non misurati. La struct misura **20 byte**, contro i 28 che
occuperebbe con quattro float. Il guadagno di memoria è simbolico, perchè
l'istanza è una sola. I tipi interi fissano la risoluzione che serve (1 %RH, 1 mBar,
1 punto IAQ), non quella che il sensore supporta: per umidità e pressione scartano
cifre che sarebbero misura.

Due conseguenze pratiche:

- la conversione a intero avviene in `poll()` con `toRounded()`, che
  **porta il NaN a 0**, perchè `lroundf()` su NaN ha comportamento indefinito: è anche ciò che azzera
  le grandezze non misurate;
- un campione con una sola grandezza fuori range si scarta intero (log `[<TAG>] lettura fallita: T RH P`, poi
  `expireIfStale()`); l'IAQ non ha controllo;
- **1 hPa = 1 mBar**: l'unità mostrata è una scelta di etichetta, non di calcolo. Col
  BME680 il valore arriva già in hPa da bsec2; le librerie Adafruit restituiscono Pa.

**Perchè questi tipi sono i minimi.** La pressione sta in 16 bit perchè il campo di
misura del BME680 è 300-1100 hPa, cioè 800 valori a passo di 1 mBar, che non entrano in 8
bit; un `uint8_t` con offset coprirebbe solo 256 mBar attorno a un valore fisso e
dipenderebbe da altitudine e meteo. L'IAQ sta in 16 bit perchè 500 non entra in 8 (a 8 bit
darebbe passi da 2). L'umidità 0-100 e l'accuratezza 0-3 stanno in 8.

## Cosa si mostra sul display

Il campione resta ai tipi sopra, e il display lo arrotonda ulteriormente, solo nel disegno
(`Indoor::shownTemperature()`, `shownPressure()`, `shownIaq()`): temperatura 0,5 °C
(lo zero esce sempre positivo: fra -0,25 e 0 °C `roundf()` darebbe -0.0, che `%.1f` stampa
come "-0.0"), umidità intera senza riduzione, pressione 2 mBar, IAQ 10 con l'etichetta calcolata sul
valore arrotondato, perchè le soglie 50, 100, 150, 200, 250 e 350 sono multiple di 10. Lo
scopo è che le oscillazioni sotto la risoluzione utile non cambino il frame, vedi
[[frame_skip_unchanged]]. Il README ha la tabella con risoluzione massima, accuratezza,
tipo memorizzato, risoluzione memorizzata e valore mostrato per le grandezze del BME680 e
per quelle di OpenWeather.

Correlate: [[bsec_modi_campionamento]] per come BSEC viene pilotato nel tempo,
[[tuya_module]] per la mappatura di questi tipi sul device model Tuya.
