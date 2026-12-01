---
name: Sensore Indoor (BME680, BME280 o BMP280) - selezione, precisione e tipi
description: un #define in Indoor.h sceglie BME680 (BSEC), BME280 o BMP280 (Adafruit forced); cosa si spegne col BME280 e col BMP280 (umidità: campo, riga del riquadro, property Tuya) e come; guasto I2C silenzioso di Adafruit, controllo di range con pressione NaN scartata e ctrl_hum riletto a ogni poll per riconoscere un reset del chip; scadenza del campione a un periodo e mezzo; BSEC espone ogni output come float generico; risoluzione e accuratezza da datasheet, i tipi di Indoor::Sample (campi IAQ solo BME680) e le riduzioni solo al display
type: reference
---

## Selezione del sensore (Indoor.h)

- Uno e uno solo fra `INDOOR_SENSOR_BME680`, `INDOOR_SENSOR_BME280`, `INDOOR_SENSOR_BMP280`
  in testa a `Indoor.h` (attivo: BMP280, ID 0x58 a 0x76, clock max misurato 1 MHz); controllo
  `defined(A) + defined(B) + defined(C) != 1` → `#error`. Catena `#ifdef BME680` /
  `#elif defined(BME280)` / `#else` (= BMP280) in include, `detail`, `begin()`, `poll()`.
  I consumatori testano direttamente i define, nessuna macro di capacità: IAQ con
  `#ifdef INDOOR_SENSOR_BME680` (`Weather.h`, `Tuya.h`, `.ino` per l'hook), umidità con
  `INDOOR_SENSOR_BMP280` (`Weather.h`, `Tuya.h`). `tools/layout_preview.py` NON legge il
  define: disegna sempre il riquadro del BME680 (umidità, IAQ, badge TUYA ERR), per regola
  dell'utente in CLAUDE.md: le anteprime mostrano tutte le funzionalità del software, e un
  cambio di sensore non le rigenera.
- `INDOOR_I2C_ADDR` per sensore = SDO del modulo: 0x76 BMP280 (modulo in uso), 0x77 BME680 e
  BME280. Macro comuni: `INDOOR_SDA_PIN` 21, `INDOOR_SCL_PIN` 16, `INDOOR_I2C_CLOCK_HZ`
  400 kHz; tag di log `INDOOR_TAG`. `I2C_DEBUG` 0 (acceso solo nel bring-up di un sensore).
- `#include <bsec2.h>` dentro `#ifdef`: arduino-cli scopre le librerie con `g++ -E`
  (prova in `.build/includes.cache`, voci `missing_include_h`), quindi col BME280
  entra solo la libreria del sensore scelto. Misurato sul Mac (core 3.3.x, stessa
  configurazione): BMP280 1498468 B flash / 82192 B DRAM statica, BME280 1514176 / 83496,
  BME680 1564112 / 88240.
- Col BME280: campi `iaq`/`iaqAccuracy` di `Sample` assenti (uso non protetto = errore di
  compilazione); riquadro con pressione in riga 3 (con entrambi i sensori) e riga 4
  vuota (IAQ in riga 4 solo BME680); Tuya con IAQ e accuratezza a 0; nessuna NVS; niente
  `msUntilNextPoll()`, quindi l'hook `msUntilSensorPoll` non si registra e lo scheduler
  tiene il ciclo interno e non sveglia di notte, vedi [[scheduler_task_table]].
- Restano senza `#ifdef` perchè inutilizzati non costano: `shownIaq()`, `iaqLabel()`,
  `INDOOR_ICON_AIR_QUALITY`, `INDOOR_ICON_HUMIDITY` col BMP280, le costanti `BSEC_*` di
  `Timings.h` (da cui deriva `CYCLE_S`).

## BMP280 (Adafruit BMP280 3.0.0)

- `Sample` senza `humidity` (uso non protetto = errore di compilazione); dimensione 16 B
  come col BME280 (il padding assorbe il byte). Riquadro Interno: T in riga 1, pressione
  sale in riga 2 (`pressureBaseline` in `renderIndoorBox()`), righe 3-4 vuote.
- Tuya riceve le 5 property con umidità, IAQ e accuratezza a 0 (log "publish ok: T P"):
  per regola dell'utente la telemetria va su Tuya con qualunque sensore, e le grandezze non
  misurate valgono 0. Vedi [[tuya_module]].
- `bmp.begin(addr)` (chip ID atteso `BMP280_CHIPID` 0x58; 0x56/0x57 sono campioni) poi
  `setSampling(MODE_FORCED, X1, X1, FILTER_OFF)` direttamente in `begin()`.
- Nessun controllo di reset: `takeForcedMeasurement()` riscrive l'intero `ctrl_meas`
  (osrs_t, osrs_p, mode) da `_measReg` a ogni misura, e `config` a reset = filtro spento e
  t_sb 0, cioè quanto impostato. Stesso guasto I2C silenzioso di Adafruit BME280
  (`read8/read24` ignorano l'esito; su bus morto STATUS letto = 0xF3, bit 0x08 a zero,
  quindi il while di attesa esce): `poll()` usa lo stesso range −40..85 °C / 300..1100 hPa.
- Diagnostica I2C: `CHIP_ID` = `BMP280_CHIPID`, `CALIB_REG` = `BMP280_REGISTER_DIG_T1`
  (0x88), `CALIB_LEN` 24, come il BME280.
- Diagnostica `I2C_DEBUG` comune ai tre: indirizzi 0x76/0x77 e registro chip ID 0xD0
  uguali; per sensore `CHIP_ID` (0x61 / 0x60 / 0x58), `CALIB_REG`/`CALIB_LEN`
  (BME68X_COEFF1 23 B / 0x88 24 B = trim dig_T1..dig_P9 per BME280 e BMP280). Un modulo
  venduto come BME280 che logga chip ID 0x58 è un BMP280: va selezionato
  `INDOOR_SENSOR_BMP280`.

## BME280 con Adafruit BME280 2.3.0

- `bme.begin(addr, &Wire)` dopo `Wire.begin(SDA, SCL)`: il `Wire.begin()` interno di BusIO
  a bus avviato (core 3.3.12) fa solo `log_w` e non tocca pin nè clock. Poi
  `applySampling()`, che imposta `MODE_FORCED`, X1 su temperatura, pressione e umidità e
  `FILTER_OFF` (enum membri della classe, vanno qualificati `Adafruit_BME280::`); il
  default della libreria è normal x16 continuo.
- **Guasto I2C silenzioso**: `read8/read16/read24` ignorano l'esito di
  `write_then_read` e restituiscono il buffer non riempito (byte 0 = indirizzo del
  registro). `takeForcedMeasurement()` ritorna true a bus morto (stato letto 0xF3, bit
  0x08 a zero). La temperatura che ne esce è ~+180 °C: `poll()` scarta letture fuori
  da −40..85 °C o 300..1100 hPa e chiama `expireIfStale()`. La pressione si scrive come
  negazione dell'intervallo valido, così anche un NaN viene scartato (ogni confronto con NaN è
  falso). L'umidità ha lo stesso controllo (0..100 %, negazione anti-NaN): la libreria la
  limita già a 0..100 ma può restituire NaN.
- **Reset del chip da sè**: la libreria Adafruit non rilegge mai il registro `ctrl_hum`
  (0xF2) e tiene la configurazione in una copia software. Un reset del sensore riporta a zero
  il sovracampionamento dell'umidità (umidità saltata), ma la libreria dà NaN sull'umidità solo
  per la propria configurazione, quindi non se ne accorge e il chip risponde con un valore
  plausibile ma falso. `poll()` rilegge `ctrl_hum` via Wire a ogni poll, all'indirizzo con cui
  il sensore è stato avviato: una lettura I2C fallita scarta la lettura; i bit 2..0 diversi da
  X1 (reset avvenuto) riapplicano il campionamento con `applySampling()` e scartano la lettura,
  che riparte al ciclo dopo. In entrambi i casi chiama `expireIfStale()`.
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
uint16_t iaq;           // 0-500, solo con INDOOR_SENSOR_BME680
uint8_t  iaqAccuracy;   // 0-3,   solo con INDOOR_SENSOR_BME680
```

La struct misura **20 byte** col BME680 (verificato con `static_assert`), 16 col BME280, contro i 28 che
occuperebbe con quattro float. Il guadagno di memoria è simbolico, perchè
l'istanza è una sola. I tipi interi fissano la risoluzione che serve (1 %RH, 1 mBar,
1 punto IAQ), non quella che il sensore supporta: per umidità e pressione scartano
cifre che sarebbero misura.

Due conseguenze pratiche:

- la conversione a intero avviene in `applyOutputs()`, sulle uscite lette con
  `getOutputs()` dopo `run()`, e passa da un helper che
  **scarta il NaN**, perchè `lroundf()` su NaN ha comportamento indefinito e
  dentro un campo intero un valore arbitrario non è più distinguibile da una
  misura vera, mentre in un float resterebbe riconoscibile;
- `applyOutputs()` compone il campione in una copia e lo scarta intero (ritorna false,
  `poll()` chiama `expireIfStale()`, log `[BME680] lettura fallita: T RH P`) con T fuori da
  −40..85 °C, RH fuori da 0..100 % o P fuori da 300..1100 hPa, stesso range e stessa
  negazione anti-NaN (su RH e P) di BME280/BMP280; l'IAQ non ha controllo;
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
