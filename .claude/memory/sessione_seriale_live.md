---
name: Sessione seriale live con l'utente
description: procedura per seguire insieme all'utente l'esecuzione di uno sketch sulla board via seriale - flash con arduino-cli a porta libera, registra_run.py lanciato dall'utente nel suo terminale, Monitor di Claude armato prima sul nuovo log con filtro, MEAS riletti dal file, tasti inviati da Claude a porta in sola scrittura, trappole (porta condivisa, board che non si riavvia all'apertura, INVIO dopo i tasti del menu, Monitor che scade o viene soppresso)
type: feedback
---

Quando si prova uno sketch sulla board (dual_panel_finder, panel_diagnostic o altro con menu seriale),
l'utente vuole che Claude segua l'output **live** e guidi passo passo: cosa sta succedendo, quale tasto
premere, cosa guardare sul vetro, cosa rispondere alle domande, commento dei verdetti.
**Why:** run interattivi con gate e domande al vetro, misure leggibili solo mettendo insieme log e vetro
(sessione 2026-12-13 sul 12.2"). **How to apply:** i passi sotto, nell'ordine.

1. **Flash** (Claude, porta libera): `lsof /dev/cu.usbmodem5B140745561` vuoto (chiusi registra_run.py
   e Serial Monitor di VS Code), poi `arduino-cli compile --fqbn esp32:esp32:esp32 --board-options
   UploadSpeed=115200 --build-path <scratchpad>/build-<nome> -u -p /dev/cu.usbmodem5B140745561 <cartella
   sketch>`; per gli examples dalla root del submodule (libreria via symlink in
   `~/Documents/Arduino/libraries/GxEPD2_SOLUM_ESL`). Opzioni di default = NVS conservata. L'Upload di VS
   Code compila solo lo sketch di `.vscode/arduino.json` (dashboard, EraseFlash=all che azzera la NVS).
2. **Monitor armato PRIMA** che l'utente lanci lo script (timeout_ms 1800000):
   ```
   D=<cartella dei log>; touch <scratchpad>/.inizio_live
   while true; do F=$(find "$D" -maxdepth 1 -name '<prefisso>_*.txt' -newer <scratchpad>/.inizio_live 2>/dev/null | sort | tail -1); [ -n "$F" ] && break; sleep 0.5; done
   echo "== log aperto: $F"
   tail -n +1 -F "$F" 2>&1 | grep -a -E --line-buffered "VERDICT|DRV |SEEN|SUL VETRO|guarda:|risposta:|fuori range|sconosciuto|^== |^\[[0-9]+\] +[0-9]\)|invio =|un tasto per|FASE DRIVER|non dipinto|nessuna domanda|non eseguito|rst:|=== |# chiuso"
   ```
   Senza filtro, o con le righe MEAS, il Monitor viene soppresso ("output rate too high"): MEAS e
   dettagli si rileggono dal file (`grep -a MEAS <log> | tail`). Scade a 30 min: riarmare se la sessione
   continua. Ogni riavvio dello script crea un file nuovo: fermare il Monitor vecchio e riarmare. Le
   notifiche del Monitor non sono messaggi dell'utente.
3. **Script** (utente, nel proprio terminale: i tasti devono partire dalla sua tastiera e Claude non apre
   terminali interattivi). Dalla root del repo: `python3 GxEPD2_SOLUM_ESL/tools/registra_run.py
   /dev/cu.usbmodem5B140745561 -o GxEPD2_SOLUM_ESL/examples/<pannello>/<sketch>` → log
   `<cartella>_<AAAAMMGG-hhmmss>.txt` (non tracciato). Dare il comando con percorsi validi per la
   cartella in cui sta l'utente (i `../../../` dell'esempio falliscono dalla root).
4. **Durante**: una risposta breve per evento. Prima di far rispondere a una domanda sul vetro,
   controllare nel file la durata del refresh: pochi ms = frame non dipinto, si risponde `0`. Chiedere
   foto dei frame col numero del riquadro visibile; HEIC → `sips -s format jpeg`, ingrandimenti con
   `sips -c <h> <w> --cropOffset <y> <x>`.
5. **Tasti da Claude** (se l'utente non riesce o lo chiede): porta aperta in sola scrittura, lo script
   resta l'unico lettore e il log è intatto:
   `python3 -c "import os; fd=os.open('/dev/cu.usbmodem5B140745561', os.O_WRONLY|os.O_NOCTTY|os.O_NONBLOCK); os.write(fd, b'1\n'); os.close(fd)"`.
6. **Fermare lo script** solo se l'utente lo chiede: `pgrep -fl registra_run.py`, poi `kill -INT <pid>`
   (chiude il log con il totale delle righe). La board continua da sola.

**Verifiche di Claude senza lo script** (porta libera, es. dopo un flash): script Python che apre la
porta, imposta raw/115200/no HUPCL con termios sul descrittore aperto, facoltativo impulso di reset
(DTR off, RTS on 100 ms, RTS off), invia i tasti e legge fino al prompt del menu (`[un tasto per le
sonde`). Adatto alle sonde a zero refresh (es. `4`, `6`, `m`, `1` di dual_panel_finder).

**Trappole**
- Aprire la porta **non riavvia** la board: il log resta vuoto finchè non arriva un tasto (`h` ristampa
  il menu) o il reset della board. Lo script lo avvisa all'avvio.
- Tasti del menu **senza INVIO**: un INVIO tardivo chiude i sottomenu o accetta il preimpostato.
  Backspace non cancella sulla board (eco `^?`); cifre accumulate danno "fuori range".
- Le domande dei frame lanciati dal menu arrivano al gate della sonda successiva.
- Due lettori sulla stessa porta si dividono i byte: un solo programma in lettura.
- macOS: il baud va impostato con termios sul descrittore già aperto; `stty -f` prima di `open` si
  perde e la porta riapre a 9600 (0 byte o byte illeggibili). Porta `cu.` e non `tty.`.
- Pannello maneggiato per guardare il vetro: la coda può smuoversi e il chip diventare muto; verificare
  con una sonda elettrica rapida prima di proseguire.

Collegate: [[gxepd2_122c_driver]] (sketch dual_panel_finder), [[waveshare_esp32_driver_board]].
