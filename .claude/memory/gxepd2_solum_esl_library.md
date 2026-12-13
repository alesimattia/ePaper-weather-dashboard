---
name: Architettura della libreria GxEPD2_SOLUM_ESL (submodule bi-driver)
description: Come è fatto il submodule con più driver custom, ombrello di selezione GxEPD2_SOLUM.h (selezione, altezza della page, alias del display, beginBus), pinout uniforme, GxEPDImage condiviso (showImage sopra drawInvertedBitmap), GxEPDFrame (un frame intero sopra il loop paged), esito del BUSY, API opt-in del partial nell'esempio, contratto che un nuovo driver deve rispettare, come si compilano i suoi examples
type: reference
---

`A:\epd\GxEPD2_SOLUM_ESL` (branch `main`, <https://github.com/alesimattia/GxEPD2_SOLUM_ESL>,
GPL-3.0) è una **libreria Arduino a sè stante** che estende GxEPD2 con i driver dei pannelli SOLUM
recuperati da ESL. Header-only, `architectures=esp32`,
`depends=GxEPD2 (>=1.6.9),Adafruit GFX Library`. Ospita **due driver** e la struttura è pensata per
N: quello che segue è il meccanismo, non un dettaglio di uno dei due.

```
src/GxEPD2_SOLUM.h                  ombrello di selezione, unico header che gli sketch includono
src/GxEPD2_SOLUM_Pins.h             struct di pinout uniforme fra i driver
src/GxEPDImage.h                    namespace GxEPDImage + template showImage(), condiviso
src/GxEPDFrame.h                    un frame intero sopra il loop paged: GxEPDFrame::render()
src/GxEPD2_SOLUM_BusyFault.h        enum dell'esito dell'attesa del BUSY, senza dipendenze
src/GxEPD2_SOLUM_Differential.h     macchina a stati del refresh differenziale, senza I/O, vedi [[differential_refresh]]
src/GxEPD2_SOLUM_FrameCrc.h         confronto del frame con quello sul vetro, puro e condiviso
src/GxEPD2_SOLUM_097c_960x672.h     driver 9.7" SSD1677, vedi [[gxepd2_097c_driver]]
src/GxEPD2_SOLUM_122c_960x768.h     driver 12.2" SSD16xx, vedi [[gxepd2_122c_driver]]
examples/097c/panel_diagnostic/     suite del 9.7", sketch multi-file: .ino + Config/Report/
                                    Graphics/Controller/Probes*.h, tutto a SPI diretta; con
                                    PartialProbeDriver.h, le API opt-in del partial
examples/097c/differential_check/   verifica sul vetro del differenziale con il codice vero del driver
examples/097c/partial_refresh/      capacità del 9.7" a SPI diretta, senza il driver: lettura dei
                                    registri da SDA (GPIO14) e della waveform di fabbrica (0x33),
                                    varianti del partial contro il grigio residuo, pieni veloci;
                                    fasi numerate sul vetro e nel log, fonti in docs/fonti_esterne.md §8
examples/12_2c/dual_panel_finder/   unico example del 12.2": probe del silicio a SPI
                                    diretta + verifica del driver, due fasi separabili
docs/097c/, docs/122c/              materiale per pannello (foto FCC, identificazione); 12.2": un solo
                                    documento sul collegamento, docs/122c/cable_linking.md (+ .html grafico)
docs/                               alla radice quello che vale per entrambi: datasheet SSD1677,
                                    datasheet di famiglia Newton, board Waveshare, sorgenti OEPL
README.md                           libreria + driver 9.7"; README_122c.md il 12.2"
```

**Ombrello `src/GxEPD2_SOLUM.h`.** È l'idioma di `GxEPD2_display_selection_new_style.h` upstream
(dove `GxEPD2_DRIVER_CLASS` e `MAX_HEIGHT()` sono macro), portato **dentro** la libreria invece che
negli esempi. Uno sketch non nomina mai la classe concreta: definisce `SOLUM_PANEL_097C` oppure
`SOLUM_PANEL_122C` prima dell'include e costruisce `GxEPD2_3C<GxEPD2_SOLUM_DRIVER_CLASS, altezza
della page>` passando al driver una `GxEPD2_SOLUM_Pins`; il define è l'unica riga che cambia fra un
pannello e l'altro. L'ombrello include anche `GxEPDFrame.h` e `GxEPD2_SOLUM_Differential.h`.

- `SOLUM_PANEL_097C` / `SOLUM_PANEL_122C`: da definire **prima** dell'include. Zero o due danno
  `#error` (verificato: la build fallisce al preprocessore con quel messaggio).
- `GxEPD2_SOLUM_DRIVER_CLASS`: nome della classe selezionata.
- `SOLUM_MAX_HEIGHT(EPD)`: altezza della page dal budget `SOLUM_MAX_DISPLAY_BUFFER_SIZE` (default
  65536, lo stesso di upstream per ESP32, l'unica architettura della libreria), diviso 2 perchè i pannelli hanno due piani
  a 1 bpp, con cap a `EPD::HEIGHT`. Su un pannello 960 px di larghezza dà **273 righe = ~65 KB** di
  buffer: va bene per uno sketch di prova, non per un firmware che ha altro in RAM. Il consumer
  `A:\epd` non la usa e tiene `Panel::HEIGHT / 8` (~20 KB, otto page).
- `SOLUM_PAGE_HEIGHT(EPD, PAGES)`: altezza della page per un numero di pagine scelto, arrotondata
  per eccesso, così `PAGES` pagine coprono sempre il pannello. `GxEPD2_SOLUM_Display<PH>` è l'alias
  del `GxEPD2_3C` del driver selezionato, con un `static_assert`: con il refresh differenziale il
  riferimento regge al più 16 pagine (`GxEPD2_SOLUM_Differential::MAX_PAGES`), e con page più basse
  il partial non partirebbe mai, senza nessun errore. Il consumer `A:\epd` costruisce il
  `GxEPD2_3C` a mano con `Layout::PAGE_HEIGHT`, cioè otto pagine.
- `GxEPD2_SOLUM::beginBus(spi, sck, miso, mosi, cs, hz)`: apre il bus sui pin della board e
  restituisce le `SPISettings` (MSB first, modo 0, 10 MHz di default) da passare all'overload nativo
  `GxEPD2_3C::init(diag, initial, reset_ms, pulldown, spi, settings)`, che chiama `selectSPI()` prima
  di `init()`. Nessun driver apre il bus nè ne conosce i pin: li sceglie lo sketch.

**Pinout uniforme `GxEPD2_SOLUM_Pins`.** È ciò che rende un driver sostituibile con l'altro: i
pannelli non hanno lo stesso numero di segnali (il 12.2" ha due CS e due BUSY perchè ha due
controller) e senza una firma comune cambiare pannello vorrebbe dire riscrivere la riga di
costruzione del display. Campi in ordine: `cs, dc, rst, busy, cs2, busy2` (i pin del bus SPI non
stanno nella struct); `-1` significa assente e i campi non passati lo prendono dal default member
initializer (serve C++14+, il core ESP32 compila a gnu++17). Ogni driver ha un
`explicit Driver(const GxEPD2_SOLUM_Pins&)` che delega al proprio costruttore nativo leggendo i
campi che gli servono. Su questa board il CS del secondo controller del 12.2" è il GPIO 32 e non il
33, che non è portato fuori: vedi [[waveshare_esp32_driver_board]] e [[gxepd2_122c_driver]].

**Contratto di `GxEPDImage.h`.** Il namespace e il template `showImage()` sono **unici** per la
libreria, non duplicati per driver: due header driver possono stare nella stessa translation unit.
Il template è indipendente dal silicio e pretende due soli metodi pubblici da ogni driver,
`setPaged()` e `showImagePageHint()`; sul display usa solo l'API di `GxEPD2_3C` (`pageHeight()`,
`getRotation()`, `height()`, `fillRect()`, `drawInvertedBitmap()`). È un wrapper di
`drawInvertedBitmap()`: disegna prima il piano rosso e poi il nero, così dove entrambi sono accesi
vince il nero, e salta a priori le righe sopra la pagina corrente. `Paint::Opaque` (il default)
dipinge prima un `fillRect` bianco sulle stesse righe, `Paint::InkOnly` solo nero e rosso, per
un'immagine su fondo bianco: `GxEPD2_3C` riparte da un buffer bianco a ogni pagina, quindi il
bianco serve solo a coprire ciò che la stessa pagina ha disegnato sotto l'immagine. `showImage()`
compone i piani black e red e non tocca un eventuale terzo piano; le primitive del giallo
(`writeImageYellow`, `preserveYellow`, `isYellowPreserved`) sono API opzionali del singolo
driver: il 12.2" le dichiara senza corpo per compatibilità di API, il 9.7" non le dichiara.

**Un frame intero: `GxEPDFrame::render()`.** Sta in `GxEPDFrame.h`, sopra il loop paged di
`GxEPD2_3C`, e incapsula il protocollo con il driver: imposta la finestra piena, arma il
differenziale prima di `firstPage()` se chi chiama lo consente e il driver ha un riferimento, esce
dalla passata armata alla prima pagina rifiutata (le pagine dopo non cambierebbero l'esito), rifà il
frame in pieno con una seconda passata non armata e riconosce il salto del frame invariato. Lo
sketch passa solo il disegno di una pagina, che può essere chiamato due volte per pagina quando il
partial viene rifiutato, e il booleano "prova il partial". L'esito (`Outcome`) dice `Full`, `Partial`,
`Skipped` o `Refused`, se il frame era armato, la mask delle pagine rifiutate (con l'uscita
anticipata contiene la sola prima pagina rifiutata, ed è 0 quando il partial non è partito per un
altro motivo), il guasto del BUSY e la durata dell'ultimo refresh. Le API del driver che usa sono
tutte facoltative e si rilevano dal tipo con trait template e `if constexpr`: `SupportsDifferential`
(`hasDifferentialRefresh`), `SupportsSkip` (`setSkipUnchanged()` più `frameSkipped()`) e
`SupportsBusyFault` (`busyFault()` più `lastUpdateMs()`). Un driver che non le dichiara fa un
refresh pieno a ogni frame, come un driver GxEPD2 qualunque, e il ramo assente non si istanzia: il
12.2" dichiara solo il salto del frame invariato. La politica che decide se provare il partial
resta nel firmware, vedi [[differential_refresh]].

**Esito del BUSY.** `GxEPD2_SOLUM_BusyFault.h` definisce l'enum `GxEPD2_SOLUM_BusyFault` senza
dipendenze: `None`, `TooShort` (il BUSY è sceso prima della durata minima plausibile di un refresh,
quindi il controller non ha eseguito la waveform) e `Timeout` (ancora alto allo scadere
dell'attesa). Un driver che lo espone, oggi il solo 9.7", dichiara `busyFault()` e
`lastUpdateMs()`: con un guasto il refresh non convalida nè il frame nè il riferimento del
differenziale e chi legge l'esito rifà il frame in pieno. Dettaglio in [[gxepd2_097c_driver]].

**API opt-in del partial.** `drawImagePartial()` e le altre (`writeImageBlack()`, `writeImageRed()`,
`writeImageToPrevious()`, `writeScreenBufferPrevious()`, `refreshPartial()`, `setPartialLut()`) non
stanno nel driver ma nella sottoclasse `GxEPD2_SOLUM_097c_PartialProbe`, in
`examples/097c/panel_diagnostic/PartialProbeDriver.h`. `panel_diagnostic` la include per tenerla
compilata insieme al driver ma non la istanzia, perchè le sonde lavorano a SPI diretta; per usarla si
costruisce il display con la sottoclasse al posto del driver. Il firmware non le chiama. I limiti
noti di queste API e gli interventi rimandati sul driver stanno in `A:\epd\ISSUES.md`.

**API opzionale del salto del refresh.** Non è parte del contratto: un driver che riceve i piani a
pagine dal template può usare `GxEPD2_SOLUM_FrameCrc.h` ed esporre `setSkipUnchanged(bool)` e
`frameSkipped()`. `GxEPDFrame` le rileva con un trait che le chiede entrambe (come
`hasDifferentialRefresh` per il differenziale) e un driver senza l'API ignora le chiamate. Il
confronto è sulla forma `writeImage(black, color)` del template; ogni cambio del vetro deve
invalidare il frame mostrato. Vedi [[frame_skip_unchanged]].

**Salto delle righe in `showImage()`.** La page k del template copre le righe fisiche da
`_pw_y + k * pageH`, e `_pw_y` è privato di `GxEPD2_3C`: il driver lo vede solo dopo la prima page.
Per questo il salto è su un lato solo, quello che nessuna finestra può anticipare: con rotation 0
le righe prima della page, con rotation 2 quelle dopo `display.height() - pageY` (drawPixel ribalta
y); rotation 1 e 3 iterano tutto. Corretto a schermo pieno, in finestra parziale e ruotato, al
costo di circa il doppio delle righe iterate rispetto al taglio esatto, una ventina di ms.

**Regole per aggiungere un driver** (scritte anche nel README, sezione *Aggiungere un driver alla
libreria*):

1. header in `src/` che include `GxEPDImage.h` e `GxEPD2_SOLUM_Pins.h` e implementa il contratto;
2. costruttore `explicit Driver(const GxEPD2_SOLUM_Pins&)` oltre a quelli nativi. Da qui segue che
   ogni pin va guardato con `>= 0` prima di `pinMode()` / `digitalWrite()`, come fa
   `GxEPD2_EPD::init()` e `_writeCommand()` della base: `-1` è un valore legale della struct e non
   deve arrivare all'API Arduino. Ricordare anche il caso "pin valorizzato ma inutilizzabile": se
   un CS è assente il BUSY corrispondente va ignorato comunque, perchè un controller mai selezionato
   non può essere occupato e il suo pin può essere flottante (la doppia guardia in
   `_waitWhileAnyBusy` del 122c, vedi [[gxepd2_122c_driver]]);
3. bus SPI **sempre** da `_pSPIx` / `_spi_settings` della base `GxEPD2_EPD`, mai dall'oggetto `SPI`
   globale: un default proprio si imposta chiamando `selectSPI()` nel costruttore, non cablando le
   `SPISettings` nelle primitive. Altrimenti un `selectSPI()` dello sketch è silenziosamente inerte.
   **Nessun membro deve tenere riferimenti o puntatori a membri di `*this`**: `GxEPD2_3C` tiene il
   driver per valore e lo copia dal parametro del costruttore, che poi muore, quindi un riferimento
   copiato resta legato a un oggetto distrutto. Il 12.2" passa il bus alle `ScreenPart` a ogni
   chiamata per questo motivo;
   un driver con un'attesa del BUSY propria chiama `_busy_callback` come `_waitWhileBusy()` della
   base, altrimenti `setBusyCallback()` dello sketch (il light sleep del firmware) non ha effetto;
4. membro `panel`: i driver prendono in prestito un valore di `GxEPD2::Panel` upstream. **Non**
   scegliere `GDEW0154Z04` nè `GDE0213B1`: i template li trattano in modo speciale
   (`GxEPD2_3C.h:373` e `:504`, `GxEPD2_BW.h:249` in `A:\tmp\GxEPD2-master`) e il driver si
   porterebbe dietro il workaround di un altro pannello. Entrambi i driver usano
   `GDEM133Z91`, che è un pannello SSD1677 e non è nelle liste dei quirk: è un identificatore preso
   a prestito, non una dichiarazione di modello;
5. tre righe nell'ombrello: ramo `#elif`, include, `GxEPD2_SOLUM_DRIVER_CLASS`;
6. `library.properties` non si tocca: `includes=GxEPD2_SOLUM.h`, non i driver.

**Compilare gli examples del submodule.** Non li compila il build del firmware (Arduino concatena i
`.ino` solo dalla root dello sketch), e la libreria **non** va installata come libreria Arduino:
lo sketch consumer la include per path relativo e installarla creerebbe due path per lo stesso
header (vedi [[build_toolchain_arduino]]). Si compilano passando la cartella come libreria solo per
quella build:

```
C:\tmp\arduino\bin\arduino-cli.exe compile --config-file C:/tmp/arduino/arduino-cli.yaml \
  -b esp32:esp32:esp32 --library A:/epd/GxEPD2_SOLUM_ESL \
  --build-path A:/tmp/arduino-build/<nome-esempio> <cartella-sketch>
```

Il `--build-path` tiene gli intermedi su `A:\tmp\arduino-build`, come per il firmware, e rende
incrementali le build successive. Per forzare il define di selezione da riga di comando:
`--build-property "compiler.cpp.extra_flags=-DSOLUM_PANEL_122C"`, che cambia i flag e quindi
ricompila tutto il core, cioè la build lenta. **Senza** extra_flags la build di un example è
incrementale: è il modo normale di verificare una modifica alle sonde. `panel_diagnostic` occupa
più RAM di `dual_panel_finder` per i buffer delle bande e della taratura.

**Consumer.** `A:\epd` usa la libreria come submodule: i suoi `Layout_097c.h` / `Layout_122c.h`
definiscono il proprio `SOLUM_PANEL_*`, includono `GxEPD2_SOLUM_ESL/src/GxEPD2_SOLUM.h` ed
espongono `Layout::Panel`, `Layout::PAGE_HEIGHT`, `Layout::makePanel()`, vedi
[[layout_separation]]. Il `.ino` apre il bus con `beginBus()` e l'overload nativo di `init()`,
`Weather::renderFrame()` disegna con `GxEPDFrame::render()` e `drawTestBackground()` con
`showImage()` in `Paint::InkOnly`.
