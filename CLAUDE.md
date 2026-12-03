# ePaper weather dashboard


## Hardware utilizzato

**1. Windows (PC-197).** Uso previsto: scrittura del codice; test, build ed esecuzione solo come verifica, non come ambiente di sviluppo. Vincoli, tutti inderogabili:
- L'unica posizione in cui è consentito installare qualsiasi componente (software, dipendenze, runtime, SDK, toolchain, database, servizi) è `A:\tmp\sandbox`. Un'operazione che richieda un'installazione altrove è **non consentita**: va fermata e chiesto all'utente.
- Ciò che si installa lì dev'essere portable/standalone: non deve installare nè registrare componenti in Windows, nè toccare il registro di sistema o altre configurazioni permanenti.
- I file prodotti da test e compilazioni restano in `A:\app` o `A:\tmp\`.
- Ciò che sta in `A:\tmp\` non va eliminato, a meno che sia del tutto temporaneo.

**2. macOS.** Dispositivo principale di sviluppo: sono consentiti installare dipendenze, toolchain e runtime, compilare, eseguire in locale, fare debug ed eseguire test di sviluppo.


## Il dispositivo

Firmware Arduino/ESP32 (`ePaper-weather-dashboard.ino`) che disegna una dashboard su un pannello e-paper a colori: meteo (OpenWeather One Call 3.0), calendari Outlook e Google, sensore ambientale BME680 via BSEC, BME280 oppure BMP280 (senza umidità), scelto con un `#define` in `Indoor.h` (pubblicato anche su Tuya via MQTT con qualunque sensore, sempre con tutte le grandezze e 0 per quelle che il sensore non misura) e un riquadro in alto a sinistra che mostra il percorso del mattino servito da routefinder, la programmazione cinema della sera servita dalla webapp, entrambi scaricati in un buffer in RAM (`CinemaStore.h`) nelle rispettive fasce, con un ultimo download del cinema al primo ciclo dopo la fine della sua fascia (task `cinefine`, che sveglia render.com nell'ultimo ciclo della fascia), e altrove un wallpaper, che dopo la fascia cinema e fino alla fine della fascia WiFi `wallpaperCarousel()` alterna a ogni frame con l'ultimo cinema scaricato: quello predefinito compilato nel firmware (`wallpaper/img_great_wave.h`), che arriva con l'upload nativo, oppure quello caricato da `/wallpaper` nella partizione `wallpaper` della flash (`WallpaperStore.h`), che ha la precedenza.

Il dispositivo vive a **cicli del sensore**: ogni ~301 s, la scadenza BSEC del BME680, si sveglia e fa nell'ordine sensore, fetch dovuti (una sola accensione della radio) e un frame. Le cadenze sono multipli del ciclo e si contano in cicli, quindi ogni frame mostra i dati appena prodotti; fuori dalla fascia WiFi resta solo il sensore, il minimo per non far perdere a BSEC l'accuratezza (tollera il 6,25% di scarto, guida Bosch AN011), e il Bluetooth è sempre disattivo. Col BME280 e col BMP280, che non hanno una scadenza propria e non registrano l'hook `msUntilSensorPoll`, il ciclo è interno della stessa durata, il sensore si legge solo nei cicli della fascia e di notte non ci sono risvegli. Tempi e cadenze: `Timings.h` (default, pavimenti, passo `step` di ogni campo, override in NVS), `Scheduler.h` (ciclo, hook di radio, sensore e frame; tabella dei soli task di rete nel `.ino`; sleep fino alla scadenza esatta del sensore, senza pavimento). Un frame è un **refresh pieno** da ~24 s oppure, quando il piano rosso non è cambiato rispetto al vetro, un **partial B/N** da ~0,64 s: il driver confronta il CRC32 del piano rosso di ogni pagina del loop paged con quello dell'ultimo frame pieno, e se il rosso è cambiato il frame si rifà in pieno (interruttore `DISPLAY_PARTIAL_REFRESH` nel `.ino`, **oggi a 0**: ogni frame che cambia è un refresh pieno, il meccanismo resta nel codice; politica in `PartialRefresh.h` e `Timings.h`, meccanismo nella sezione REFRESH DIFFERENZIALE del driver). Per questo gli elementi che cambiano a ogni ciclo (temperatura Interno, temperatura del meteo corrente, previsione del grafico) sono in nero. Prima del light sleep il pannello va in **deep sleep** con `display.hibernate()`, che gli fa perdere la RAM: al risveglio il driver rifà init e ripulisce i due piani da sè. Con un riferimento valido del differenziale resta invece in Sleep e conserva le RAM, e ogni frame pieno riparte comunque da reset e init.

I `.h` e il `.ino` nella root di `A:\epd` sono **firmware in produzione**: non modificarli se non richiesto esplicitamente. La mappa dei produttori di dati del display (task, adattatori, disegnatori) è nel `README.md`, sezione "Moduli applicativi".

Memoria persistente: `A:\epd\.claude\memory\` (indice `MEMORY.md`), **non** sotto `C:\Users\...\.claude\projects\`. Contiene il dettaglio di tutto ciò che qui è riassunto: leggere l'indice a inizio lavoro.


## Board di bring-up: Waveshare E-Paper ESP32 Driver Board V3

Modulo **ESP32-WROOM-32E**, quindi **senza PSRAM**. Schematico in `A:\epd\GxEPD2_SOLUM_ESL\docs\E-Paper_ESP32_Driver_Board_V3.pdf`; il manuale utente non contiene pinout.

| Segnale | GPIO | | Segnale | GPIO |
|---|---|---|---|---|
| BUSY | 25 | | CLK (SCK) | 13 |
| RST | 26 | | DIN (MOSI) | 14 |
| D/C | 27 | | MISO (dummy) | 12 |
| CS | 15 | | | |

Punti non ovvi, tutti verificati (dettaglio in `waveshare_esp32_driver_board.md`):

- **La board scambia SCK e MOSI rispetto al default HSPI**: il remap è un obbligo, e sta tutto in una chiamata del `.ino`: l'overload nativo `display.init(..., hspi, settings)` di `GxEPD2_3C`, che fa `selectSPI()` prima di `init()`, con il bus aperto da `GxEPD2_SOLUM::beginBus(hspi, 13, 12, 14, 15, hz)`. Non esiste una macro che lo abiliti; è codice **board-level** e non va nei `Layout_*.h`. Nessun driver della libreria apre il bus o ne conosce i pin, per nessun pannello.
- **MISO = GPIO12 è un dummy**: sul FPC a 24 pin non esiste SDO. Ogni comando di lettura del controller (`0x1B`, `0x27`, `0x2E`, `0x2F`) non torna niente, e ogni diagnostica che ci conti misura rumore. GPIO12 è anche un pin di strapping (MTDI).
- **GPIO33 non è portato fuori**: per questo il CS del secondo controller del 12.2" sta su **GPIO32** (`PIN_CS_S` in `Layout_122c.h` e documenti del submodule). Per un altro CS resta libero il 4; 34/35 sono input-only (solo BUSY); da evitare 0/2/12 (strapping); 21/16 sono il cablaggio consigliato del sensore Indoor (SDA/SCL, `INDOOR_SDA_PIN`/`INDOOR_SCL_PIN`), spostabile su altri pin. Tabella completa dei pin nel `README.md`, sezione "Pin della Waveshare ESP32 Driver Board".
- **Nessun socket microSD**: il commento "HSPI for EPD (and VSPI for SD)" degli esempi upstream descrive un pattern, non questo hardware.


## Pannelli e-paper usati

Sono **etichette elettroniche SOLUM (ESL) recuperate** e ripilotate, senza datasheet del controller dal produttore. Le dimensioni si scrivono `NwxMh` = N px in larghezza × M px in altezza, post-rotazione. Il campo colore del codice modello (`R` = BWR, `4` = BWRY) **non è un dato per unità**: il film montato lo dice solo l'etichetta serigrafata sul vetro. Dettaglio e misure in `gxepd2_097c_driver.md`, `gxepd2_122c_driver.md`, `ssd1677_command_set.md`.

**SOLUM 9.7"** (`EL097R2CRN`): 672×960 nativi, usato come **960w × 672h**. Controller **SSD1677**, un solo COF. **Tre colori, il quarto non esiste** (misurato: con `(0x26, 0x24)` = `(0,0)` nero, `(0,1)` bianco, `(1,x)` rosso; VSH1 = nero, VSH2 = rosso, punto di lavoro del nero 15 V). Sotto un pixel di accent il piano BW è indifferente.

**SOLUM 12.2"** (`EL122R2CRN`, generazione R2, scheda tag su Realtek RTL8762ESL; lo stesso pannello delle linee Newton PRO `EL122H6W4A` e Core): 768×960 nativi, usato come **960w × 768h**. Due controller SSD16xx da 960×384, uno per coda FFC, divisi per righe (l'SSD1677 ha 680 gate, il pannello 768): BUSY attivo alto, banda slave specchiata nel data path. Il driver pilota una sola banda: **la seconda coda FFC non risponde**. Tre colori come il 9.7": nessuno dei due pannelli ha il giallo, quindi il firmware chiede al server cinema due piani per entrambi.

Vincoli comuni, misurati:
- **Read-back inesistente** (vedi board) e **nessuna waveform di Mode 2 in OTP**: il refresh differenziale del silicio non è una scorciatoia.
- **Il partial esiste** (639 ms contro 24 s) con waveform propria via `0x32` e tensioni POR via `0x04` (un waveform setting è di 110 byte e `0x32` ne scrive 105). Sotto quella LUT `0x26` cambia significato in `(precedente, nuovo)`, quindi un frame partial è **senza rosso**: le API opt-in (`drawImagePartial()` e le altre) vivono fuori dal template e stanno nell'esempio `examples/097c/panel_diagnostic`, non nel driver, mentre il refresh differenziale lo usa dentro il loop paged solo quando il rosso è invariato. Aggiunge inchiostro bene e lo toglie male (limite del film, non della LUT): 28 frame sono il punto in cui il nero satura, la durata è 20 ms × frame + 83 ms. Le aree mai pilotate non sbiadiscono, quindi un refresh pieno serve solo ad azzerare il pavimento di grigio dell'area di lavoro, uno ogni 5-10 passate.
- **Il refresh d'area non esiste**: la finestra RAM non confina la zona ridipinta, `refresh(x, y, w, h)` fa un refresh pieno. A confinare è la LUT, non la geometria (sotto la waveform del partial `LUT0` e `LUT3` sono a zero, quindi i pixel il cui bit non cambia fra le due RAM non vengono pilotati), ed è comunque inutile per la velocità: 168, 48 e 24 righe misurano tutte 24,65 s, e restringere la finestra guadagna solo sul push SPI, lo 0,6% del ciclo.
- **Leve che non accorciano il refresh pieno**: i banchi di waveform per temperatura (34 set WS0..WS33, uno per range TR0..TR33, forzabili con `0x18 = 0x48` e `0x1A`) danno al meglio ~1 s, misurati 22963 ms a 40 °C e 22961 a 70 °C contro 24007 a 20 °C, mentre verso il freddo la waveform si allunga fino a 59067 ms a 0 °C. Il MUX di `0x01` non è una leva: 24010 / 24031 / 24033 ms a MUX 671 / 335 / 167, e il datasheet lo limita a 300..680.
- Per scrivere testo e forme in partial fuori dal loop paged (solo nell'esempio `panel_diagnostic`) si disegna su una `GFXcanvas1` e si passa il buffer a `drawImagePartial(..., invert = true, pgm = false)`, con `x` e `w` multipli di 8. I punti aperti di quelle API e di alcune sequenze del driver sono in `ISSUES.md`.
- **Da non usare su un tre colori** (misurato sul vetro): il bit SM nel terzo byte di `0x01` dimezza il pilotaggio (nero grigio a righe alternate) e il `{40 00}` di `0x21` prima del refresh pieno fa sparire l'accent. Alzare VSH1 sopra i 15 V è l'unica leva che può danneggiare il film in modo permanente, quindi si resta ai valori POR.


## Librerie

**`A:\tmp\GxEPD2-master`**: clone **gitignorato** di ZinggJM/GxEPD2 al tag 1.6.9, **di sola lettura**, per consultare i sorgenti. Non modificarlo e non trattarlo come codice del progetto. Sta fuori dal progetto perchè arduino-cli copia l'intero albero dello sketch a ogni build (arduino-cli segue le junction e copierebbe il clone comunque). Per consultarlo c'è `epd.code-workspace`, multi-root con due vincoli:
- **la prima radice deve restare il progetto** (`"."`): Claude Code identifica il progetto dalla prima cartella, e così chat e memorie si ritrovano come aprendo la cartella;
- **i percorsi sono relativi al file di workspace**: su macOS il clone deve stare in una cartella `tmp` accanto al repo, altrimenti VS Code segna la radice come non disponibile e basta correggere quella riga.

Alla toolchain **non** arriva il clone: `C:\tmp\arduino\user\libraries\GxEPD2` è una **copia potata** (senza `src\bitmaps\`, con il solo `src\GxEPD2_EPD.cpp`) che rigenera `C:\tmp\arduino\rigenera-libreria-gxepd2.ps1` e va rifatta dopo ogni aggiornamento del clone. Il pannello lo pilota il driver del submodule, da GxEPD2 arrivano solo header, quindi la potatura accorcia la build. Gli header dei driver restano perchè `GxEPD2_3C.h` li include sotto `__has_include`.

**`A:\epd\GxEPD2_SOLUM_ESL`**: submodule (branch `main`, GPL-3.0), libreria Arduino a sè stante, header-only, che estende GxEPD2 con i driver dei pannelli SOLUM. Le modifiche ai driver si committano nel **suo** repo e nel padre si aggiorna il puntatore; `A:\epd` va clonato con `--recursive`. **Non va installata come libreria Arduino**: lo sketch la include per path relativo e un'installazione creerebbe due path per lo stesso header. Gli examples si compilano a parte con `--library` solo per quella build.

Struttura di `src/`: `GxEPD2_SOLUM.h` (ombrello, con `beginBus()`, `SOLUM_PAGE_HEIGHT()` e l'alias `GxEPD2_SOLUM_Display<PH>`), `GxEPD2_SOLUM_Pins.h` (pinout uniforme), `GxEPDImage.h` (`showImage()` condiviso), `GxEPDFrame.h` (un frame intero con `render()`: differenziale, uscita anticipata, rifacimento pieno, salto del frame invariato), `GxEPD2_SOLUM_BusyFault.h`, `GxEPD2_SOLUM_097c_960x672.h` e `GxEPD2_SOLUM_122c_960x768.h` (driver). Meccanismi da conoscere prima di toccarla:
- **Ombrello**: uno sketch non nomina mai la classe concreta; definisce `SOLUM_PANEL_097C` **oppure** `SOLUM_PANEL_122C` prima dell'include (zero o due danno `#error`) e usa la macro `GxEPD2_SOLUM_DRIVER_CLASS`.
- **`GxEPD2_SOLUM_Pins`**: `-1` = pin assente. Ogni pin va guardato con `>= 0` prima di `pinMode()`/`digitalWrite()`.
- **Contratto di `GxEPDImage.h`**: pretende da ogni driver `setPaged()` e `showImagePageHint()` e dal display l'API di `GxEPD2_3C` (`drawInvertedBitmap()`, `fillRect()`); `showImage()` è un wrapper di `drawInvertedBitmap()`, compone i due piani black e red (prima il rosso, poi il nero sopra), dipinge il bianco solo con `Paint::Opaque` e ignora un eventuale terzo piano. Le primitive del terzo piano (`writeImageYellow`, `preserveYellow`, `isYellowPreserved`) sono API opzionali del singolo driver.
- **Bus SPI sempre da `_pSPIx` / `_spi_settings`** della base `GxEPD2_EPD`, mai dall'oggetto `SPI` globale: un default proprio si imposta con `selectSPI()` nel costruttore, altrimenti un `selectSPI()` dello sketch resta silenziosamente inerte.
- **API opzionali rilevate per tipo** da `GxEPDFrame.h`: differenziale (`hasDifferentialRefresh` e i metodi `*DifferentialFrame`), salto (`setSkipUnchanged()`, `frameSkipped()`), guasti del BUSY (`busyFault()`, `lastUpdateMs()`). Un driver che non le dichiara fa un refresh pieno a ogni frame. Il driver non scrive mai su `Serial`: gli esiti passano da accessor e li logga il firmware.

**`A:\epd\webapp`**: submodule (`cinema-programmation-feed`), scraper Python + renderer che serve al firmware l'immagine cinema già ditherata, in formato raw packed header-less. Ha una propria memoria in `webapp\.claude\memory\`.

**`A:\epd\routefinder`**: submodule (`RouteFinder`, branch `main`), servizio FastAPI su render.com che disegna il percorso più veloce col traffico (Google Routes API + Maps Static API) nello stesso formato della webapp; il firmware lo mostra nel riquadro in alto a sinistra nella fascia percorso (`Routefinder.h`). `dithering.py`, `arduino_format.py` e `cache.py` sono copie della webapp da tenere allineate. Il venv sta **solo** in `routefinder\.venv` (gitignored), non in `A:\tmp\sandbox`. Logo e attribuzione Google non si coprono nè si tolgono: lo impongono i termini di Google Maps Platform.


## Architettura del firmware: separazione layout/logica

Un solo codice applicativo, due pannelli:

- **`Layout.h`** è un dispatcher: include `Layout_097c.h` o `Layout_122c.h` secondo `#define DISPLAY_VARIANT_097C` / `DISPLAY_VARIANT_122C` in testa al `.ino`, ed emette `#error` se nessuno o entrambi sono definiti.
- **`Layout_097c.h` / `Layout_122c.h`** definiscono nel namespace `Layout` solo il pannello (`Panel`, `PAGE_HEIGHT`, `makePanel()`, pin, `ROTATION`, `SCREEN_W/H` presi dal driver); poi includono **`Layout_common.h`**, che ne deriva token, font e tutte le coordinate, compresa l'altezza del riquadro di percorso, cinema e wallpaper (`CINEMA_*`), che arriva fino al banner. Sono gli **unici** file che includono la libreria dei driver e che contengono valori pixel.
- I moduli (`Weather.h`, `Calendar.h`, `Indoor.h`, `Graphics.h`, `icons.h`, `Maintenance.h` e il `.ino`) referenziano tutto via `Layout::*`.
- Le icone meteo stanno in **`icons_weather.h`**, generato da `tools/weather_icons.py` a partire da `icons/weather/` (icone base, `icons.json` con colori e tabella codice OpenWeather → icona ed etichetta): non si modifica a mano. Le icone piccole restano in `icons.h`.
- Le anteprime del layout (`preview.svg`, che il README mostra su GitHub, `preview_<pannello>.html` per vedere il frame in un browser, `docs/layout_<pannello>.png`) sono generate da `tools/layout_preview.py` con gli stessi algoritmi di disegno del firmware: non si modificano a mano e non si eliminano, si rigenerano dopo ogni modifica di coordinate, font, icone o disegno dei moduli. **Il riquadro Interno delle anteprime è sempre quello del BME680**, la variante più completa (umidità, IAQ e badge Tuya), qualunque sensore selezioni `Indoor.h`: le anteprime documentano tutte le funzionalità del software, non la configurazione del momento. Il generatore non legge il define del sensore e non va reso dipendente da esso, e cambiare sensore non è un motivo per rigenerarle.

Vincoli da non violare:

- `Weather.h`, `Calendar.h`, `Graphics.h` dichiarano `extern GxEPD2_3C<Layout::Panel, Layout::PAGE_HEIGHT> display;`: **devono usare `Layout::PAGE_HEIGHT`, non ricalcolare `Panel::HEIGHT / 8`**. Sono argomenti template: un valore diverso produce un tipo diverso e il **link fallisce**.
- `PAGE_HEIGHT = Panel::HEIGHT / 8` è deliberato: `SOLUM_MAX_HEIGHT()` spenderebbe ~65 KB di buffer, mentre la RAM serve anche al resto del firmware.
- Modifiche di coordinate e font: **solo** in `Layout_common.h`, mai hardcoded nei moduli. Le baseline del banner sono `BANNER_Y + offset` e `BANNER_Y` deriva da `SCREEN_H`, così lo scaling 097c→122c si propaga da sè.
- Nessun `static_assert` sulla misura delle immagini del riquadro: quelle scaricate e caricate non sono nel firmware, e il wallpaper predefinito (610w × 440h) ha già la larghezza `CINEMA_W` di entrambi i pannelli. Download e upload del wallpaper rifiutano ogni lunghezza diversa da `CINEMA_TOTAL_SZ`, e `drawTestBackground()` taglia comunque le righe all'altezza `CINEMA_H`. Gli `static_assert` di `Layout_common.h` coprono solo aree non positive e blocchi meteo più stretti della loro icona.
- Il rendering è a pagine con culling: `Weather::renderFrame()` imposta con `Graphics::beginPage()` la fascia della pagina, e riquadri, righe e wallpaper si saltano o si tagliano con `Graphics::intersectsPage()` / `clipToPage()`. Nessuno sbiancamento: il template parte da un buffer bianco a ogni pagina, quindi un elemento nuovo deve stare dentro il riquadro del suo modulo, o il culling lo taglierebbe.
- Nei `Layout_*.h` **non** stanno le cadenze (`*_FETCH_MIN`, compreso `CINEMA_FETCH_MIN`, `OTA_WINDOW_MIN`, `WIFI_ACTIVE_HOUR_*`, `SOURCE_OVERRIDE_MS`): sono timing e vivono in `Timings.h`, mentre l'orchestrazione sta in `Scheduler.h` e nella tabella dei task del `.ino`.
- **Per aggiungere un terzo pannello**: driver nella libreria (rispettando il contratto), nuovo `Layout_<nome>.h` con gli stessi simboli di pannello, `#define LAYOUT_PANEL_SELECTED` e include di `Layout_common.h`, ramo `#elif` nel dispatcher e `#define DISPLAY_VARIANT_<NOME>` nel `.ino`. Nè i moduli nè la riga di costruzione del display si toccano.


## Heap durante il TLS: il vincolo che rompe la rete

L'heap è il limite più stretto del firmware: con i piani dell'immagine allocati dal boot (67.760 B sul 9.7"), un handshake completo verificato verso OpenWeather (catena di 4 certificati, RSA 4096) scende a **~9,8 KB liberi** con la finestra di manutenzione aperta e a ~15,7 KB fuori (misurati col BMP280; il BME680 ha 680 B in meno). Quando si esaurisce, OWM, OAuth Google e download del percorso falliscono con `X509 - Allocation of memory failed`, `PK verify failed with error 0x4290` / `0x10`, `Certificate matched but signature verification failed` o `json parse error: NoMemory`: **sono heap esaurito, non certificati sbagliati**.

- Prima di aggiungere memoria statica o in heap permanente (buffer, cache, array, `PAGE_HEIGHT`, piani), misurare sulla board il `heap minimo` della riga `tls` dell'handshake OWM nel ciclo 1 (`LOG_LEVEL 2`), **con la build BME680**, la più pesante: BSEC tiene 680 B statici in più degli altri sensori.
- Fuori dalla DRAM, nella RTC slow memory (7.656 B, ne restano ~256), stanno la cache delle sessioni TLS (`RTC_DATA_ATTR` in `Net.h`, 4.096 B) e l'istanza BSEC (`RTC_NOINIT_ATTR` in `Indoor.h`, 3.272 B, passata con `bsec.allocateMemory()`): alzare `TLS_SESSION_SLOTS`/`TLS_SESSION_BYTES` sfora la RTC e non compila. Configurazione e stato di BSEC passano dall'API C di Bosch con un work buffer temporaneo (`detail::withWorkBuffer()`), non dai metodi di `Bsec2`, che userebbero un buffer statico da 4 KB. L'heap libero prima della connessione non è il margine: i buffer mbedTLS (2 x 16,7 KB) li alloca `mbedtls_ssl_setup()` già nella `connect()` in plain start e restano fino a `http.end()`, e l'handshake ci aggiunge catena del server, verifica RSA e scambio di chiavi.
- Mai un'altra sessione TLS aperta durante un handshake verificato (Tuya ultima in tabella e rilasciata prima dei download), allocazioni grandi (`JsonDocument`, `String`) solo dopo l'handshake, catena del server liberata subito dopo (`Net::TlsClient::releasePeerChain()`).
- Cache delle sessioni: solo sessioni con ticket, uno slot per coppia (host, verifica); un produttore nuovo con ticket vuole uno slot in più.

Misure, firme degli errori e procedura di diagnosi nella memoria `timing_chain.md`, sezione "Heap e TLS".


## Build su questa macchina

Comando unico: **`A:\tmp\arduino\build.ps1`** (`-Clean`, `-Dettagli`), su `A:` perchè contiene i dati del progetto. Board, opzioni della board e build property li legge da `.vscode/arduino.json`, la configurazione con cui il Mac compila il firmware della board (FQBN `esp32:esp32:esp32` più la stringa `configuration`): le opzioni stanno solo lì, e lo script compila lo stesso firmware che va sulla board. La tabella delle partizioni è `partitions.csv` nella root, che il core preferisce allo schema a menu: due slot OTA da 1856 KB, la partizione `wallpaper` (due slot da 21 settori del wallpaper, `WallpaperStore.h`, caricato da `/wallpaper`) e la coredump. Lo schema a menu è `PartitionScheme=custom` (in `.vscode/arduino.json` e nell'IDE), che non porta una tabella propria ma ha un limite di 16 MB: il controllo di dimensione si riporta agli slot, 1900544 byte, con `upload.maximum_size` in `buildPreferences` di `.vscode/arduino.json`, che `build.ps1` passa come `--build-property` e senza il quale si ferma, mentre l'Arduino IDE 2 non ha un override e di fatto non controlla la dimensione. Dopo una modifica della tabella il primo flash va fatto via seriale, perchè un OTA non la riscrive. `huge_app` ha un solo slot e produrrebbe un firmware che non può aggiornarsi da `/update`. **Da qui non si flasha**: nessun binario viene esportato, è solo compilazione di verifica e l'upload avviene da un altro PC.

- L'installazione Arduino (core esp32 3.3.13, `arduino-cli` 1.6.0) sta tutta in `C:\tmp\arduino`, deroga autorizzata al vincolo "tutto su `A:\tmp\sandbox`" perchè il core non entra nello spazio libero di `A:`. Su `A:` restano solo gli output delle build, in `A:\tmp\arduino-build\<sketch>`: gli script passano tutti `--build-path`, e per gli examples del submodule si passa a mano `--build-path A:\tmp\arduino-build\<nome-esempio>`. Quella cartella serve alla compilazione incrementale e non va svuotata.
- `arduino-cli` ha il config **non** nel percorso di default: passare sempre `--config-file C:/tmp/arduino/arduino-cli.yaml`.
- Il core esp32 è installato con un **index filtrato** (`C:\tmp\arduino\setup\package_esp32_min_index.json`, generato da `pkg_esp32.json` nella stessa cartella con `filtra-index-esp32.py`, che fissa il filtro e riceve le versioni da tenere): cambiando versione si rigenera con lo script, e si installa sempre con la versione esplicita, mai con `core upgrade`. Accanto c'è l'index filtrato del core esp8266, usato da `A:\obd`.
- Lo sketch è una **junction, non una copia** (Arduino pretende che la cartella si chiami come il `.ino`): `A:\tmp\arduino\sketch\ePaper-weather-dashboard` → `A:\epd`, su `A:` perchè il nome rivela il progetto; `C:\tmp\arduino\sketch` è a sua volta una giunzione verso `A:\tmp\arduino\sketch`. La libreria `GxEPD2` invece è una copia potata, vedi la sezione Librerie.
- **`Env.h` è gitignored ed è obbligatorio per compilare**: `build.ps1` copia `Env_template.h` se manca, quindi il firmware compila ma in campo non funziona finchè non ci sono credenziali vere.
- Gli **examples del submodule non li compila questo build**: Arduino concatena i `.ino` solo dalla root dello sketch.


## Convenzioni di codice

- Lingua di commenti e documentazione: **italiano**. Commento multi riga in stile javadoc `/** */`, singola riga con `//`.
- Non tradurre dall'inglese i nomi di funzioni e variabili.
- Non usare `@since`, `@modified` nè altri riferimenti storici.
- Il logging passa dalle macro `LOG`/`LOGV` di `Log.h`.
- Privilegia soluzioni native o già presenti nelle librerie in uso (GxEPD2, Adafruit GFX, core ESP32) al codice custom, per ridurre complessità, manutenzione e duplicazione.
- Sopra ogni metodo o funzione nuova una breve descrizione, con i riferimenti alle classi che la usano se sono esterne al file; modificando un metodo esistente, il commento va riallineato allo stato attuale.
- Le memorie riflettono lo stato finale del codice, non l'avanzamento: niente "da fare", date di modifica, "aggiornato", "rimosso" e simili.
