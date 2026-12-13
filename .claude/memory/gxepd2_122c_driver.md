---
name: Driver custom GxEPD2_SOLUM_122c_960x768 (pannello SOLUM 12.2")
description: Il 12.2" nel submodule - misure di dual_panel_finder (coda LUNGA = master = righe 384..767 dritta, 0x11=0x03 obbligatorio, TB da G679, MUX 384 e ritorno a capo a 680 righe, pattern 0x46/0x47 inefficaci, Mode 2 OTP vuoto, tempi per banco di temperatura, fase driver verificata con barra rossa, polarità bit=1 bianco, deep sleep 0x01/0x03/0x11, sonda W eseguita: banchi OTP decodificati con stima = misura), topologia APERTA H1 cascade / H2 con coda corta a BUSY flottante, foto della scheda del tag in docs/122c/my_panel (connettore nudo con tutte le piste verso il lato booster: indizio forte di cascade), documento unico sul collegamento docs/122c/cable_linking.md (più .html grafico), ramo cascade sul modello dualssd, partial a LUT custom portato dal 9.7", esemplare EL122R2CRN (R2, RTL8762ESL, code FPC-7717/FPC-7716), sequenza di fabbrica R2 dal 5.85" e pin dal 9.7" R2 di atc1441, dump della flash via UART mai fatto, semantica del bit 7 (RAM sì, sistema no), evidenze FCC/OEPL, flusso di banco con registra_run.py e log seguito live
type: reference
---

Driver del **SOLUM 12.2"**, esemplare `EL122R2CRN` R2 su RTL8762ESL (768w × 960h nativi, pilotato
960w × 768h, BWR, due code FFC). File `GxEPD2_SOLUM_ESL/src/GxEPD2_SOLUM_122c_960x768.h`; libreria e contratto in
[[gxepd2_solum_esl_library]]. Doc: `README_122c.md` (driver), **`docs/122c/cable_linking.md` =
guida UNICA e corta al reverse engineering del collegamento della coda corta**: §1 punto di partenza,
§2 incognite → misura che le risolve, §3 misura A sulla scheda del tag (pin 1, tabelle A e B), §4
misura B a diodo sulle due code, §5 cattura logica, §6 tabella di decisione, §7 prove elettriche di
conferma (`t` stati 2-4), §8 esito. `docs/122c/cable_linking.html` = schema grafico del cablaggio
(pin della board, varianti, protezioni, messa in servizio), tenuto per scelta dell'utente. Fonti in
`docs/122c/web_sources/`. Preferenza dell'utente: un solo documento sull'argomento, mirato a cosa
misurare e come decidere, niente contesto generico (identità del pannello, misure del controller,
firmware): la §8 di README_122c e le §4 e §7 di `docs/fonti_esterne.md` rimandano lì. L'elenco esteso
delle evidenze della cascade (citazione SSD1683 §6.12, HAL nRF, dualssd, GDEY0579, pin table SSD1677,
confronto 12.48") non è più nei documenti: resta nella sezione Topologia qui sotto e nella storia git.
Strumento: `examples/12_2c/dual_panel_finder/`. Log delle sessioni: `dual_panel_finder_<data>.txt`
scritti da `tools/registra_run.py` nella cartella dell'esempio, non tracciati da git (2026-12-13:
`…205135.txt` riferimento coda lunga, `…214536.txt` fase driver, polarità, righello, sonno). Le misure
qui sotto restano la traccia stabile.

## Misure (dual_panel_finder, coda LUNGA sul connettore della Waveshare)

- **Mappatura**: la coda LUNGA (CS 15, BUSY 25) dipinge la metà BASSA, dritta, gate 0 alla
  giunzione e gate 383 sul bordo fisico dal lato della coda. Nel driver: master = coda lunga =
  righe **384..767**, specchiatura (false,false); slave = coda corta = righe 0..383, default
  (true,true) DEDOTTO (COF ruotato 180°), non misurato. Dispatch: `M` riceve `y - PART_HEIGHT`,
  `S` riceve `y`.
- **Coda CORTA** nello stesso connettore: BUSY **flottante** (segue il pull), nessuna risposta a
  SWRESET/pattern/power on, nemmeno in 3 fili o con reset 2..50 ms. Esclude "chip indipendente
  alimentato" (avrebbe BUSY pilotato).
- **`0x11 = 0x03` obbligatorio** dopo SWRESET: le candidate senza 0x11 (MINIMAL, 1330c,
  1160_T91, per-CS) fanno il refresh ma il vetro non cambia. Datasheet dice POR 0x03; l'init di
  fabbrica (`docs/openepaperlink/oepl_display_driver_unissd.c`) usa `0x11=0x02` con
  `0x44={BF 03 00 00}` e `0x4E=959` → [inferenza] l'OTP lo porta a X decrescente al reset.
- **X decrescente in hardware**: finestra da dichiarare XSA > XEA (959→0) e cursore a 959; D83
  §8.2 mostra che ribalta anche i bit nel byte → potrebbe sostituire `_reverseBits` per lo slave.
  NON provato: la sonda `e` dichiarava la finestra crescente (fasce X- vuote = errore dello
  sketch, non del silicio).
- **TB=1** (Reserved su D77) funziona come D83 "scan from G299 to G0": parte da G679, quindi con
  MUX 384 solo ~88 righe (G296..G383) cadono su gate fisiche. Usabile solo con MUX 680 + righe RAM
  296..679; non toglie lo specchio X.
- **MUX**: con 384 o 679 si vedono 384 righe; a MUX 767 con finestra 0..766 le righe oltre 679
  ricadono in cima (ritorno a capo dell'indirizzo RAM, 680 righe). MUX = `PART_HEIGHT-1` = 383.
- **Polarità**: 0x24 bit=1 bianco (sonda 8, rimisurata 2026-12-13: fascia 0xFF bianca); `0x21 = 08 00`
  INVERTE il BW, quindi 0x21 a due byte accettato (fabbrica lo usa e compensa nei dati).
  Tre colori: bande 3 e 4 stesso rosso. Mai scrivere 0x21=08 nel driver.
- **`0x46`/`0x47` NON riempiono la RAM visualizzata** (BUSY 1-6 ms, contro ~15 ms sul 9.7" dove
  funzionano): [inferenza] codici 111 non validi su questo die (D83: 111 = NA). Fondi solo col
  push SPI. La riga `DRV _writeScreenBuffer per pattern` del riepilogo dello sketch è sbagliata.
- **Die ≠ 9.7"**: TB funziona, pattern 111 no, secondo byte di 0x21 accettato, ma LUT in formato
  D77 (105 byte, frame rate a 50 Hz). Ciò che è misurato sul 9.7" va riverificato qui.
- **Aliasing bit 7** (sonda 2, con 0x21 B[4]=0): 0x92/0x94/0x95 eseguiti dal master come
  0x12/0x14/0x15 (stessi BUSY), 0xC6/0xC7 no. Con B[4]=1 non misurato. Sonda `b` non ha
  osservato la banda del master.
- **Tempi (BUSY)**: pieno 0xF7 18,35 s a ambiente (driver `_Update_Full` 18,34 s); banchi forzati
  0x1A: 0 °C 54,8 s, 20 °C 24,3 s, 40 °C 17,8 s, 70 °C 17,8 s (oltre il range resta l'ultimo
  banco). Power on 0xC0 82 ms, power off 0xC3 221 ms, SWRESET 2 ms, load LUT dall'OTP 1-5 ms.
- **Mode 2 OTP vuoto**: 0xFC dopo reset = 86 ms, non dipinge ma lampeggia e sbiadisce il rosso;
  0xFC dopo un F7 riesegue la waveform Mode 1 rimasta caricata (18,2 s). 0xC7/0xCF con LUT vuota
  = 221 ms (solo power off). La finestra non confina il refresh (trappola nera); passate su
  finestra costano come un pieno.
- **Partial LUT custom** (LUT_PARTIAL_1160 = byte del 9.7"): 28 frame in 638 ms = stesso modello
  del 9.7" (20 ms × frame + 83 ms); 200 frame 4047 ms.
- **Deep sleep** (sonda `u`, 2026-12-13): 0x01, 0x03 e 0x11 addormentano tutti (0x01 = Mode 1 del
  D83: indizio di die non Rev 1.0); con 0x03 un refresh intero ignorato per 26 s. Ritenzione riletta da
  SDA dopo ~50 ms di sonno = "ritenuta" per tutti e tre: NON conclusivo (SRAM che non ha ancora perso i
  dati); la sonda ora dorme cfg.sleepMs (20 s) prima della rilettura, esito da misurare.
- **Deep sleep** `0x10=0x03` (osservazione precedente): ignora un refresh intero, RAM persa (pixel casuali), reset+init lo
  svegliano. `0x10=0x11` accettato (BUSY alto), ritenzione RAM non misurata.
- **Clock**: metà del frame scritta a 20 MHz uscita pulita; driver a 10 MHz (guadagno ~36 ms).
- **ARTEFATTO**: nelle sessioni 1-3 del log ogni durata `22=..` ha **+800 ms** (vecchia
  `waitRefresh` contava la finestra di attesa del secondo fronte). `waitRefresh` ora somma i soli
  tratti col BUSY alto (confrontabile col driver, che si ferma alla discesa); timeout =
  BUSY_STILL_HIGH. Le durate di `waitBusy` non erano toccate.
- Rifiuto isolato di `0x22=F7` con l'init SOLUM (schermata 3), mai ripetuto in ~25 passate: non
  spiegato.
- **Sonda `W` eseguita** (2026-12-13, coda lunga): lettura da SDA = GPIO14 in modo
  `sda_cs_basso_campione_alto`, scostamento 8 bit (byte dummy di 0x27), registri senza dummy. Status 0x2F
  0x01 (chip ID 1, stabile), user ID 0x2E `44 03 14 00 22 00 00 06 9B 85`, opzioni OTP 0x2D `00 50 00…`,
  temperatura 0x1B 21 °C dopo load 0xB1 (senza load = 0x7FF finto). 0x33 rilegge la LUT del registro con
  le tensioni (byte 106..108). Waveform di fabbrica: **6 banchi distinti fra 0 e 40 °C**; banco 18-20 °C
  1215 frame, stima 24383 ms, VSH1 15,0 V, VSH2 5,2 V, VSL -15 V, VGH 17; banco 22-30 °C 914 frame, stima
  18363 ms, VSH2 6,0 V. Stima del banco ambiente 18363 contro pieno misurato 18342-18346 ms: decodifica
  validata. Decodifica = porting ridotto di `examples/097c/partial_refresh/Waveform.h`.
- **Durata dei pattern 0x46/0x47 dipende dall'init**: 5 ms con MINIMAL e OEPL, 0-1 ms con SOLUM, 1330c,
  1160_T91 (causa non isolata; i pattern non riempiono comunque la RAM).
- **Contatto della coda lunga fragile**: maneggiando il pannello il chip diventa muto (ogni BUSY "mai
  salito", anche dopo reset) e la fase driver dà un refresh di "1 ms"; reinfilare la coda in J1 lo
  ripristina. Verifica rapida: sonda `4` (SWRESET 2 ms, CRC alza il BUSY).

## Topologia: APERTA

- **H1 coda corta = slave in cascade** (M/S# a VSS): oscillatore e booster spenti, CL + rail +
  VDD + VCOM dal master (D83 §6.12), BUSY_N lasciato aperto (SSD2677) → BUSY flottante e silenzio,
  come misurato. Coerente col tag di fabbrica: un CS, un BUSY, una sola sezione analogica, secondo
  connettore nudo alimentato da piste del primo (foto della scheda dell'esemplare in
  `docs/122c/my_panel/`, vedi sotto). L'obiezione
  "cascade = 800 sources × 300 gates" descrive l'uso tipico, NON vieta lo split sulle gate (ogni
  chip 960 source × 384 gate della propria metà): l'esclusione che stava qui era sbagliata.
- **H2**: piedinatura/alimentazione della coda corta diverse (code a 21 pin, connettore da 24).
- **Discrimina il multimetro** a pannello staccato: M/S# coda corta → VSS (H1) o VDDIO; continuità
  CL e rail fra le code. Poi: H1 → un CS, ponte CL+rail, `ADDRESSING_CASCADE`; H2 → secondo
  breakout con CS_S=GPIO32, BUSY_S=GPIO22 (pull-down interno), `ADDRESSING_DUAL_CS`.
- **Retro del tag** (foto Core in `docs/122c/fcc/fcc_2AFWN-EL122H5CRC_internal_photos.pdf`: le
  immagini sono strisce 4032×252, solo il render di pagina con pymupdf le ordina; i render non sono
  salvati nel repo): 16-18 piste dirette dal connettore col booster a quello nudo; le foto della
  scheda dell'esemplare (`my_panel/`) mostrano lo stesso schema. Torna con le 9 linee slave←master
  dell'SSD1680 (CL, VDD, VDDIO, VGH, VGL, VSH1, VSH2, VSL, VCOM) + VCI/VSS + bus. H1 rafforzata; il
  contatto CL resta ignoto.
- **Foto FCC nel repo**: l'utente ha tolto quelle che non corrispondono al suo esemplare (11.6",
  Newton PRO EL122H6W4A, PCB del Core). Restano `fcc/122_pannello_fronte.jpg`,
  `fcc/122_pannello_retro.jpg` e `fcc/fcc_2AFWN-EL122H5CRC_internal_photos.pdf`; per la scheda vale
  `my_panel/`, che `cable_linking.md` §3.3 descrive e `docs/fonti_esterne.md` linka al posto
  delle foto rimosse.
- **Coda corta = FFC diverso** da `FPC-7717` (sagoma propria): pinout da mappare, non ereditare.
- **Waveshare J1 flottanti** (netlist): 1, 4, 19 senza net, 6/7 solo su R5/R6 non montate → unici
  posti possibili per CL e M/S# sul FFC. 24 − 21 contatti misurati = 3 assenti: [inferenza] 2 dei 5
  flottanti esistono sul FFC.
- **SSD1680** (`docs/122c/web_sources/solomon_SSD1680_datasheet.pdf`): VDDIO nella lista cascade, cap VDD
  solo sul master, BUSY slave aperto (verbatim nel pin table).
- **Semantica opcode in cascade**, sul 5.79" GDEY0579 (2×SSD1683), entrambi con B[4]=0 durante le
  scritture: GxEPD2 `579c::_writeFromImage` scrive slave PRIMA del master (serve slave che ignora i
  nudi in RAM); Tesserae `ssd1683_dual.c` (banco 2026-10-20) ed Elecrow `EPD_Display` master PRIMA
  (serve master che ignora |0x80). Il commento Tesserae "opcodes reach both chips" non è dimostrato
  dal suo ordine. [inferenza] modello SSD1683 coerente: nudo = solo master, |0x80 = solo slave.
  **Il nostro master (sonda 2, B[4]=0, log righe 155-181)**: esegue 0x92/0x94/0x95 come sistema, ma
  SCARTA 0xC6/0xC7 (nudi alzano il BUSY) → [inferenza] bit 7 = indirizzo per i comandi di RAM e
  finestra, i comandi di sistema li eseguono entrambi i chip. Mai mandare sistema |0x80 (0x92, 0xA2,
  0xA0, 0x90). Comandi di finestra |0x80 (0x91/C4/C5/CE/CF/A4/A6) non misurabili col BUSY: li
  verifica la prima immagine col ponte. P1 (`p`→13: A 0x00, due byte, B 0x10, "nell'init", poi `2`)
  dice solo se con B[4]=1 cambia la riga 0x92; non più bloccante. Ignorare il VERDICT stampato
  ("estende le sorgenti", formulazione superata).
- **Cablaggio**: CS condiviso, ordine di fabbrica R2 (nudi al master prima, |0x80 allo slave dopo);
  CS separato su GPIO32 solo come ripiego se lo slave accetta le scritture nude in RAM (il paging di
  GxEPD2_3C scrive lo slave, righe 0..383, prima del master). La sonda `b` abbassa i due CS insieme
  (`csBoth`). `_InitDisplay` in cascade manda 0x91 prima di 0x21 e nessun 0x81. Cablaggio del ponte:
  `docs/122c/cable_linking.html` (schema) e `cable_linking.md` §6-§7.
- **Firmware di produzione** (`Layout_122c.h`, root): `PIN_CS_S 32`, `PIN_BUSY_S 22` (il driver gli
  attiva `INPUT_PULLDOWN`), `SECOND_CONTROLLER_CASCADE` (oggi false): a true `makePanel()` passa
  `cs2`/`busy2` a -1 e chiama `setAddressingMode(ADDRESSING_CASCADE)` prima di `init()`. Bus a
  10 MHz e reset da 2 ms in `initDisplay()` del `.ino`, comuni ai due pannelli. Variante 12.2"
  compilata (1,56 MB, 82% dello slot) da una copia con `DISPLAY_VARIANT_122C`.
- **Esemplare = EL122R2CRN** (etichetta del guscio, MFD 2023-05-25), NON EL122H6W4A: piattaforma
  SOLUM R2, MCU **RTL8762ESL** (confermato dall'utente), quarzo 40 MHz, PCB `HZ-K150HF` 2249. **La
  scheda tag originale c'è.** Code: lunga `FPC-7717` (segni "1"/"24" alla punta), corta **`FPC-7716`**
  (piazzole TEST1..TEST7, 24 contatti tutti con pista, flex a due strati con aree di rame).
- **Foto della scheda del tag** in `docs/122c/my_panel/solum_driver_board1.png` (lato rame, specchiato)
  e `solum_driver_board2.png` (lato componenti). PCB a L `HZ-K150HF zhejiang ZSL-3 271E02GL10932B0`,
  2249. Lato componenti: MCU QFN con quarzo a sinistra, matrice 3×3 di piazzole dorate (debug
  UART/SWD) accanto a un connettore bianco, due fili smaltati rossi su due piazzole sotto un piccolo IC
  vicino all'angolo interno ([inferenza] bobina NFC). Gamba destra: in alto il **connettore nudo**
  (coda corta), nessun componente vicino, ~24 piste a ventaglio che scendono e passano in via al lato
  rame (fascio diagonale di ~11 piste più linee verticali) fino alla zona del connettore in basso; in
  basso il **connettore con booster** (coda lunga): induttanza, SOT-23 (MOSFET), due diodi SOD,
  condensatori dei rail. Segno rosso all'estremità destra di entrambi i connettori e triangolo in
  serigrafia vicino all'estremità destra del nudo (pin 1? da verificare). Lato rame: piazzole di test
  dorate scoperte, 5 vicino all'estremità del connettore nudo e ~8 vicino al booster, altre lungo le
  linee dell'MCU: punti sicuri per la mappa in continuità. Tutte le piste del nudo vanno verso il lato
  booster: H1 (cascade) rafforzata, mappa pad per pad ancora da fare.
- **Mappa del tag** (`cable_linking.md` §3, tabelle A e B da compilare): per ogni pad del connettore nudo, il pad del
  connettore booster in continuità, massa/3,3 V, pin MCU, strap in Ω nei due versi; linee MCU (quanti
  CS e BUSY); criteri cascade (rail sugli stessi numeri, CL fra i pad 1/4/6/7, M/S# a massa, CS comune)
  contro due CS. Misura con prolunghe FFC dello stesso tipo e breakout, mai sui piedini da 0,5 mm. `Layout_122c.h` (root, produzione) nel commento di testa dice ancora
  "Newton PRO 12.2"": da correggere solo su richiesta.
- **Parente stretto: atc1441/ATC_RTL_BLE_OEPL** (`docs/122c/web_sources/atc1441_rtl8762esl_epd_585_r2.c`):
  5.85" `ELO58R2CRN` R2 a due SSD su RTL8762ESL, SPI in bit-bang, sequenza "from sniff" del firmware
  SOLUM: EPD_PWR alto, BS basso, 0x18=80, 0x22=B1+0x20, 0x1B=1A, 0x10=01, reset, 0x12, 0x11=02 nudo
  poi 0x91=03, finestre nude poi C4/C5/CE/CF, 0x3C=01, dati 24/26 poi A4/A6, 0x20; sonno 0x10=01 +
  EPD_PWR basso. Un CS, **nessun 0x21, nessun 0x01**.
- **Dump del firmware del tag via UART: MAI fatto**, nessuno strumento nel repo (niente sketch ponte,
  niente cartella per il dump). Piazzole a 9 del tag (TX DL VCC / SWDIO SWCLK / Test RX RST GND) e
  procedura `rtl8762_loader.py flash-read` in sola lettura vengono da fonti NON salvate in
  `web_sources`: da riverificare prima dell'uso. Se si fa: MAI flash-write/erase prima della copia,
  e il `.bin` (firmware SOLUM) fuori dal repo pubblico. Utile per init e pilotaggio della seconda
  coda; la LUT probabilmente non c'è (le sequenze R2 note caricano dall'OTP, nessun 0x32).
- **9.7" R2 `EL097R2CRN`** (PR #3 di ATC_RTL_BLE_OEPL, `docs/122c/web_sources/atc1441_README_EL097R2CRN.md`):
  pin EPD RST P0_0, DC P0_1, CS P0_2, CLK P0_4, EPD_PWR P0_5, MOSI/SDIO P0_6, BS P3_2, BUSY P3_3 →
  [inferenza] stessi sul 12.2" R2; init "from the decrypted original
  firmware" con indirizzi delle funzioni (il firmware R2 si dumpa, decifra, disassembla): 0x46/0x47=F7,
  0x0C=AE C7 C3 C0 80, 0x01=9F 02 00, 0x11=02 + 0x44=BF 03 00 00 (X decrescente), 0x45=00 00 9F 02,
  0x3C=01, 0x18=80, 0x22=F7, 0x4E=BF 03; niente 0x10 a fine refresh.
- **Firmware pubblici**: OEPL ha il tipo `0x2D` "M3 12.2"" 960×768 (e `0xD4` "GFSK10 12.2"") solo lato
  AP; nRF52811, EFR32xG22, fork CN e OpenDisplay usano `dualssd` solo per 792×272. Un utente cita
  un "M3 12.2" di atc1441" funzionante, codice non pubblico. Copie e provenienza in
  `docs/122c/web_sources/` (alcuni repo senza licenza: solo consultazione).
- **Firmware di fabbrica**: nessun dump pubblico (il teardown Newton M3 di jirkabalhar.cz non lo
  pubblica); quel nRF52811 non aveva APPROTECT → dump SWD possibile solo avendo il tag 12.2".
- **Coda lunga**: 24 posizioni di contatto a passo costante, 21-22 piste nel flex (foto FCC del
  retro del pannello); spiega i "21 contatti". SSD2677: in cascade condivide anche TSDA/TSCL e SYNC.

## Stato del driver

| Voce | Valore |
|---|---|
| dispatch | M `y - PART_HEIGHT`, S `y`; `ScreenPart::writeImagePart` ritorna bool |
| `_InitDisplay` | UNA passata nuda: 0x12, attesa BUSY + `delay(10)` (D77 Fig. 9-1, come GxEPD2_1160_T91), 0x0C `AE C7 C3 C0 80`, 0x01 MUX 383, 0x3C=01, 0x18=80, 0x11=03; in cascade solo `0x11\|0x80 = 03` allo slave e `0x21 = 00 10`; `_using_partial_mode=false` |
| cascade | modello `dualssd.cpp` / `GxEPD2_579c_GDEY0579Z93`: comandi comuni nudi (0x12, 0x21, 0x3C, 0x20, 0x10), a `\|0x80` solo 0x11/0x44/0x45/0x4E/0x4F/0x24/0x26; MAI 0x92 (aliasing = SWRESET del master) |
| `full_refresh_time` / `busy_timeout` | 60000 ms (ripiego senza BUSY) / 120 s |
| `partial_refresh_time` | 2000 ms |
| `hasFastPartialUpdate` / `hasPartialUpdate` | false / true; `refresh(x,y,w,h)` = pieno |
| partial | API del 9.7": `writeScreenBufferPrevious`, `writeImageToPrevious` (override), `refreshPartial(...)`, `drawImagePartial(Part)`, `setPartialLut`; `GxEPD2_SOLUM_122c_lut_partial[110]` copia del 9.7" (header 9.7" in produzione non toccato); `_Init_Part` 0x3C=C0 + 0x32 105 B + 0x04 3 B in broadcast; `_Update_Part` gancio + `_PowerOn` + 0x22=CC + 0x20; `_previous_in_color_ram`, `_cleanColorIfPrevious` in `_Update_Full`/`setPaged`/scritture d'accent, `_cleanAccentIfDirty` lo azzera; piani SOLO via push SPI |
| `_Update_Full` | pulizia 0x26 se frame precedente, 0x3C=01 broadcast, `_using_partial_mode=false`, gancio, 0xF7 |
| `hibernate` | 0x10=0x03, riarma `_initial_write`, azzera i flag |
| gancio avanzamento | in `_Update_Full` e `_Update_Part` |
| salto frame invariato | `writeImage(black, color)` nella forma del template accumula un CRC concatenato dei due piani, `refresh(false)` non lancia `_Update_Full` se coincide con l'ultimo frame refreshato, `_Update_Full` invalida il frame mostrato; nessun controllo di BUSY, un refresh fallito non è rilevato; niente differenziale, ma ogni frame riscrive tutto, quindi nessuno stato da riparare ([[frame_skip_unchanged]]) |
| clock | 10 MHz dai costruttori, `selectSPI()` dello sketch lo sostituisce |

Il template chiama `writeImageToPrevious` solo in `nextPageBW()` (non usato): override sicuro.
`_waitWhileAnyBusy` ignora lo slave se manca `cs2` o `busy2` (GPIO35 input-only senza pull: non
togliere la doppia guardia) e sempre in cascade. Pin/init/reset/BUSY dalla base GxEPD2_EPD, senza
copie ([[feedback_native_methods]]); bus da `_pSPIx`/`_spi_settings` passato alle ScreenPart in una
`Bus` temporanea (GxEPD2_3C copia il driver).

**Fase driver verificata a banco** (2026-12-13, sola coda lunga): pieno 18342-18346 ms; tile degli
angoli bassi e mezzo tile della giunzione dritti nella metà bassa, split esatto alla riga 384; banda
slave non pilotata col residuo dell'immagine SOLUM; badge a `PART_HEIGHT+8`; **barra rossa visibile**
(`writeImageRed` → 0x26 funziona; la barra va scritta dopo i `writeImage` a un piano, che azzerano 0x26
se sporco, e sta fra x 64 e W-64 per non coprire la tacca dei tile). Ancora da verificare: partial
(quadrato nero ~0,64 s poi bianco, barra rossa intatta, cornice che non si scurisce; in sonda `l`
variante T64 si è scurita con 0x3C=C0).
Punto aperto nel driver (segnalato, non toccato): `writeScreenBuffer(black, color)` azzera
`_color_dirty` anche con color≠0, mentre il 097c segna il piano come Accent.

## Identità e contesto

- **Esemplare del progetto: `EL122R2CRN`** (R2, RTL8762ESL, campo colore R = BWR, vedi sopra). Le
  pratiche FCC documentano lo stesso pannello su altre schede: Newton **PRO** `2AFWN-EL122H6W4A`
  (tag `PRO_12.2_Nordic_TAG_R02`, nRF52811, vetro `Newton PRO 12.2" BWR normal`), Newton
  **Core/M3** `2AFWN-EL122H5CRC` (vetro `M3 12.2" NEWTON BWR Normal`), `2AFWN-EL122R2WRN`. Le
  serigrafie "Newton PRO/M3 ... BWR normal" vengono da quelle foto, non dal vetro dell'esemplare.
  Code: lunga `FPC-7717`, corta `FPC-7716`. 190.1×237.6 mm, pitch 0.2475 mm, esercizio 0..40 °C.
- Codice modello `EL <taglia><gen><scocca><colore><tag>`: il `4` di `EL122H6W4A` è designazione di
  LINEA (tutta la PRO è `...W4A`); l'esemplare ha `R` = BWR, coerente con la sonda 9.
- Due controller perchè 768 gate > 680 del chip (9.7" 672 e 11.6" 640 stanno in uno, una coda).
  Code da bordi lunghi opposti, ognuna col proprio COF. SSD16xx, non UC8179 (800×600 non copre).
- OEPL non ha il 12.2"; `dualssd` solo per 792×272 (split sulle source). SSD2677 = fratello 4 colori
  con command set UC, da non confondere (datasheet in `docs/`).
- 12.48" GDEY1248Z51 (UC8179): 4 CS, 4 BUSY, 2 boost per controller indipendenti; il tag 12.2" ha 1
  CS e 1 boost → argomento per H1. Modello architetturale `GxEPD2_1248c` (ScreenPart).
- Board: Waveshare ESP32 Driver V3, CS_S su GPIO32 (33 non portato fuori), BUSY_S su GPIO22 (firmware, sketch, documenti)
  ([[waveshare_esp32_driver_board]]). Datasheet: D77 = `docs/SSD1677_Rev1.0_2018-11_*.pdf`
  (pagina fisica = stampata − 1), D83 = `docs/SSD1683_Rev1.0_2021-01_*.pdf`; `pdftotext` c'è.

## Sketch dual_panel_finder

SPI diretta, una coda alla volta; `.ino` + Config/Report/Graphics/Controller/ProbesElettriche/
ProbesFrame/ProbesWaveform/ProbesLettura/ProbesDriver. 24 sonde (bit 0..23, `S_TUTTE` =
0x00FFFFFF); `T` esegue quelle della maschera (`sondaAttiva` a uint32_t), `t` la procedura guidata
per fasi di cablaggio, che ignora la maschera. Tasti: minuscole e cifre tutte occupate; maiuscole
in uso `W` (sonda), `T`, `B`. Una maschera salvata in NVS (namespace `dpf122`) da una versione
senza `W` la lascia deselezionata in `T`: riattivarla da `n` o `z`. Sonde elettriche (zero
refresh): `1` `2` `3` `4` `5` `6` `W`, puntabili sul secondo connettore (CS 32, BUSY 22 in
INPUT_PULLDOWN, come `Layout_122c.h`). Fasi di `t`: 1 = `4 1 2 6 W` + fase driver
`r`; 2 (sola logica, bus sul secondo connettore) = `4 1 6 W` + strap. Log: `tools/registra_run.py`
imposta raw/115200/no HUPCL via termios sul descrittore già aperto; bug da non ripetere: `stty -f`
prima di `os.open` su macOS si perde alla chiusura di stty, la porta riapre a 9600 (0 byte o byte
illeggibili). Lo script fa eco locale dei tasti (backspace mostrato `^?`: la board non cancella) e
all'avvio avvisa che aprire la porta NON riavvia la board: senza un tasto il log resta vuoto, `h`
ristampa il menu. Flash dell'esempio dal Mac (porta libera, script chiuso): `arduino-cli compile
--fqbn esp32:esp32:esp32 --board-options UploadSpeed=115200 -u -p /dev/cu.usbmodem5B140745561
examples/12_2c/dual_panel_finder` dalla root del submodule (libreria via symlink in
~/Documents/Arduino/libraries; opzioni di default = NVS conservata; l'Upload VS Code flasha lo sketch
di arduino.json, con EraseFlash=all che azzera la NVS `dpf122`).
- Sessioni di banco seguite live insieme all'utente: procedura, comandi e trappole in
  [[sessione_seriale_live]].
- Fondi/azzeramenti dei piani nelle sonde a frame e waveform: `riempiPiano()` (push SPI, stessi argomenti
  di `patternFill`, bit 7 del parametro → 0xFF/0x00); `patternFill` resta solo come prova di vita elettrica.
- Sicurezza: `logicOnly()` = bus sul 2o connettore e cablaggio non ponte (`secondoControllerAlimentabile()`
  = CASCADE o DUAL_CS), quindi vale anche con cablaggio non dichiarato; la fase driver pilota CS 32 solo a
  ponte dichiarato; guardie anche in sonde `a` (C3) e `u`. `waveformGuard` ragiona in volt (VSH non monotona).
- Fase driver: durata dal ritorno del gate; refresh < 5000 ms → frame annullato, nessuna domanda
  (caso reale: coda smossa, refresh "1 ms"); domanda D_META anche da menu; MEAS "FASE DRIVER ...".
- Sentinelle: -1 mai salito, -2 refresh non eseguito, -3 ancora alto, -4 non misurato (sola logica),
  stampate a parole (`testoEsitoNegativo`). Registro misure 255, frame ad anello, `annotaVisto` per frame.
- Sonda `6`: criterio = SWRESET dopo l'impulso (il reset HW non alza mai il BUSY su questo die). Misurato
  coda lunga: impulso da 2 ms basta, SWRESET 2 ms. Sonda `m`: CRC dopo la scrittura del MUX (0x01 non si
  legge): vivo a 384/679/767/non scritto. Sonda `1`: temperatura dopo load 0xB1 = 20,5 C (prima 0x7FF finto).
- Sonda `u`: prova 0x01/0x03/0x11, ritenzione RAM misurata rileggendo da SDA un testo noto dopo
  cfg.sleepMs di sonno (min 5 s) e il risveglio (CAND_MINIMAL), con controllo reset+SWRESET senza sonno;
  DRV `_initial_write` dalla misura.
- Sonda `e` e finestre RAM: `scriviFinestraVerso()` dichiara finestra e cursore dall'estremo alto
  sugli assi che decrementano (X da 959 a 0, come il 9.7"); `setRamWindow` segue `entryModeCorrente`.
- Sonda `0` letta il 2026-12-13: righello fino a 320 a MUX 384 e 679; a 767 le righe 680..766 ricadono
  sulle prime 87 gate (640 tagliato, 704 con barra rossa, poi 64..320).
- Sonda `7`: domanda specchiatura solo se l'ultimo frame ha dipinto, con "0 = non l'ho guardata".
  `derivaPartial` usa solo i frame delle sonde leva (a, d, l, o, q).
