---
name: Orologio di sistema e SNTP
description: Clock.h possiede fuso e sincronizzazione; due agganci, uno per proprietario della radio; risincronizzazione oraria contro la deriva dell'RC in light sleep, con misura nel log; chi dipende dall'ora assoluta e cosa succede senza
type: project
---

`Clock.h` possiede tutto quello che riguarda l'ora assoluta: il fuso POSIX e la
sincronizzazione SNTP. Quattro funzioni:

- `Clock::begin()`: `setenv("TZ", CLOCK_POSIX_TZ, 1)` + `tzset()`, nessuna
  rete, più la registrazione della callback di sincronizzazione
  (`sntp_set_time_sync_notification_cb`). Va in `setup()` prima di qualunque
  modulo che formatti orari locali;
- `Clock::valido()`: `time(nullptr) >= TIME_VALID_EPOCH_MIN`;
- `Clock::sincronizza(timeout_ms = TIME_SYNC_TIMEOUT_MS)`: no-op se l'ora è
  già valida, altrimenti `configTzTime(CLOCK_POSIX_TZ, NTP_SERVER_1,
  NTP_SERVER_2)` più attesa, con backoff `TIME_SYNC_RETRY_MS` fra due
  tentativi falliti;
- `Clock::resyncIfStale()`: con ora valida e ultima sincronizzazione più
  vecchia di `CLOCK_RESYNC_INTERVAL_MS` (1 h) chiama `sntp_restart()`, non
  bloccante. La chiama `wifiOn()` subito dopo la connessione.

## Deriva dell'orologio in light sleep

In light sleep l'ora la tiene l'RTC sull'oscillatore RC interno
(`CONFIG_RTC_CLK_SRC_INT_RC=y`; il WROOM-32E non ha cristallo da 32 kHz e la
board non ne monta uno su GPIO32/33). Senza `CONFIG_PM_ENABLE` l'IDF ricalibra l'RC a
**ogni** ingresso in light sleep (`sleep_low_power_clock_calibration()` in
`sleep_modes.c` di IDF 5.5), ma lo fa a chip caldo, subito dopo WiFi e refresh:
durante il sonno il chip si raffredda e l'RC accelera, quindi l'orologio va
avanti. Misure pubblicate: da +350 a +780 ppm su ESP32-C6 in light sleep
(esp-idf issue #19248), fino a circa 3300 ppm su ESP32 (forum esp32.com).
Stima per questo firmware: 1-12 s all'ora.

Il polling di lwIP (`CONFIG_LWIP_SNTP_UPDATE_DELAY` 3 h, ritenti da 15 a 150 s)
riesce solo se il suo timer cade in una finestra radio, e di notte la radio
resta spenta. Per questo `resyncIfStale()` forza la richiesta all'apertura della
radio. La callback misura la correzione: l'ora attesa è la base salvata alla
richiesta più il tempo trascorso secondo `millis()`, cioè l'ora di sistema prima
della correzione, e la differenza con l'ora ricevuta è la deriva accumulata dalla
sincronizzazione precedente. Il log scrive
`SNTP: correzione X ms dopo Y min (Z ppm)`: è la misura reale su questa board.
Alternative scartate: la sorgente 8,5 MHz/256 (circa 20 ppm) va scelta in
sdkconfig, che il core Arduino fornisce precompilato; la calibrazione dopo il
risveglio richiede un core con la PR esp-idf #19250, assente nel 3.3.11.

I test su host compilano `Clock.h` con lo stub `test/stub/esp_sntp.h`, che con
MSVC fornisce anche `timeval` e `gettimeofday`; `Clock.h` include `sys/time.h`
solo se esiste.

Soglie e server stanno in `Timings.h` con tutti gli altri tempi. `valido()` è
l'**unica** definizione di "ora valida" del firmware: ci poggiano lo scheduler
(`isInsideRadioHours`, `printStatus`), le fasce del riquadro di `Routefinder`, le
precondizioni dei task calendario, percorso e cinema e la guardia di `Tuya::runPublish()`.

## I due agganci, uno per proprietario della radio

È il punto che spiega perchè il modulo esiste invece di stare dentro `wifiOn()`:
**in questo firmware la radio ha due proprietari**, e la sincronizzazione non
appartiene a nessuno dei due.

- **Ciclo normale**: `wifiOn()` nel `.ino` chiama `Clock::sincronizza()` nella
  forma **bloccante**, fino a `TIME_SYNC_TIMEOUT_MS`. Lì si può attendere: i
  fetch di quel giro stanno tutti dentro quella accensione.
- **Finestra di manutenzione**: la radio è di `Maintenance`, lo scheduler gira
  in `RadioMode::MANAGED_BY_MAINTENANCE` e `wifiOn()` non viene mai chiamata. La macchina a stati
  chiama `Clock::sincronizza(0)`, **non bloccante**, nei due punti in cui
  constata di avere la rete di casa con un indirizzo: `apri(Stato::ServerSta)`
  e la risalita della STA nel ramo `ServerAp`. Bloccare lì congelerebbe web
  server e access point durante un possibile upload. L'attesa dell'ora la fa il
  passo di rete dello scheduler, a ogni giro: dalla STA vista aspetta l'ora al
  più `TIME_SYNC_TIMEOUT_MS`, lo stesso budget del ramo bloccante, poi esegue
  anche senza ora i soli task che non la richiedono.

## Perchè proprio così

- **`configTzTime` e non `configTime`**: la seconda deriva la stringa TZ dagli
  offset e **sovrascriverebbe** il fuso, perdendo il DST automatico di
  Europe/Rome e rompendo tutti i `localtime_r()` di Weather e Calendar.
  Passando `CLOCK_POSIX_TZ` a `configTzTime` si riapplica in modo idempotente
  lo stesso fuso di `begin()`.
- **Budget mai sotto i 10 s** (`TIME_SYNC_TIMEOUT_MS` 20000, l'unico per i due
  agganci): il core è compilato con `CONFIG_LWIP_SNTP_STARTUP_DELAY=y` e
  `MAXIMUM_STARTUP_DELAY=5000`, quindi la prima richiesta parte con un ritardo
  casuale fra 0 e 5 s, e se il primo pacchetto si perde il ritento di lwIP cade
  dopo circa 15 s. Un budget di 5 s scade prima che il pacchetto sia uscito,
  dando un fallimento sistematico e inspiegabile; 20 s coprono il ritardo e un
  ritento.
- **`sincronizza()` si paga una volta per boot**: `millis()` è
  `esp_timer_get_time()/1000` e `time()` poggia sulla stessa base più l'offset
  di `settimeofday`; quella base avanza in light sleep. La deriva la correggono
  `resyncIfStale()` e il polling di lwIP, quindi `sntp` **non va mai fermato**.
- **L'ora sopravvive a un riavvio software**: il core 3.3.x (verificato su 3.3.11 e 3.3.13) ha
  `CONFIG_LIBC_TIME_SYSCALL_USE_RTC_HRT`, e per ESP-IDF il timer RTC conserva l'ora
  attraverso ogni reset tranne il power-on. Dopo un OTA, un crash o un watchdog
  `valido()` è quindi vero al boot. Per questo `sincronizza()`, alla prima chiamata
  del boot con l'ora già valida, avvia comunque SNTP (`configTzTime()`) senza
  attendere: senza la prima risposta `everSynced` resterebbe falso e
  `resyncIfStale()` non correggerebbe più la deriva fino a un power cycle. Su questa
  stessa proprietà poggia la regola notturna del `setup()`: con l'ora valida fuori
  dalla fascia WiFi la finestra di manutenzione non si apre (vedi
  [[scheduler_task_table]]).
- **Soglia 1700000000, molto alta di proposito**: prima di SNTP `time()` restituisce
  l'uptime contato dal 1970, che con `TIME_VALID_EPOCH_MIN` = 1700000000 non la raggiunge
  in tempi utili, quindi un orologio non sincronizzato non diventa mai indistinguibile da
  un'ora reale. Una soglia come 100000 s verrebbe superata dopo 27,7 h di uptime.

## Chi dipende dall'ora assoluta

- `Scheduler::isInsideRadioHours()`: senza orologio la fascia è **fail-open**; il passo
  di rete valuta le precondizioni quando entra in Running, dopo l'acquisizione della
  radio, così i task che chiedono l'ora girano già nel giro della prima sincronizzazione.
- Le fasce di percorso e cinema (`Routefinder::scheduledImage()`): senza orologio il
  riquadro mostra il wallpaper e i due task restano sospesi, perchè l'istante del
  download ne decide la validità (vedi [[routefinder_morning_route]]).
- **I due task calendario**, che lo dichiarano con `preconditionsMet` = `isClockValidForCalendars()`,
  cioè `Clock::valido()`. `Calendar::detail::nowUtcEpoch()` ritorna 0 a
  orologio non valido e le query filtrerebbero da `1970-01-01T00:00:00Z`:
  ordinando per data il device riceverebbe i **primi** eventi del calendario
  invece dei prossimi, con una risposta HTTP 200 che lo scheduler
  registrerebbe come successo, chiudendo lo slot per la cadenza piena (i due fetch,
  comunque, non partono senza ora valida e tornano false). Con la
  precondizione il task resta sospeso, lo slot intatto, e diventa dovuto da sè
  appena l'ora è vera.
- `Tuya::readyToPublish()` e `Tuya::runPublish()`: TuyaLink firma un timestamp
  Unix, quindi senza ora vera il publish non parte (vedi [[tuya_module]]).

**Non può andare in stallo**: senza ora l'unico task che può diventare dovuto è il
meteo, perchè tutti gli altri chiedono l'orologio nelle precondizioni. Per non dipendere dalla configurazione, nella fase Idle lo
scheduler apre il passo di rete anche senza task dovuti quando l'ora non è valida
e da `CLOCK_RECOVERY_CYCLES` (2) cicli nessun passo ha acceso la radio
(`isClockRecoveryDue()`); Running rilegge l'ora, quindi a sincronizzazione
riuscita i task che la chiedono girano nello stesso giro. È la stessa ragione per
cui `isInsideRadioHours()` è fail-open. In manutenzione al boot il primo frame
aspetta quindi l'ora fino a `TIME_SYNC_TIMEOUT_MS` dalla STA vista anche senza
task configurati.

**Modo di fallire su una rete che blocca NTP**: l'orologio non diventa mai
valido, i due calendari, Tuya, il percorso e il cinema non girano
affatto e la lista eventi resta ai placeholder. È voluto: è meglio di
appuntamenti vecchi presentati come prossimi. Il meteo resta operativo,
perchè `wifiOn()` ignora il ritorno della sincronizzazione e la connessione
riesce lo stesso. Il costo è il budget `TIME_SYNC_TIMEOUT_MS` speso a ogni
passo di rete, perchè il backoff `TIME_SYNC_RETRY_MS` (60 s) è minore del ciclo.

## Perchè il salto d'ora non rompe niente

Nessun modulo usa `time()` per misurare intervalli: le cadenze girano su
`millis()` con sottrazione signed, nello `Scheduler` e dentro `Indoor.h`, e i
consumer sopra leggono l'ora solo come data e ora del giorno. È la premessa che
rende sicuro sincronizzare a metà vita del dispositivo.

La data sul pannello: `Weather::detail::renderFrame()` passa a
`Calendar::draw()` l'ora di sistema quando `Clock::valido()`, così il calendario
non dipende dalla riuscita del meteo; senza orologio l'epoch del campo `dt`
dell'ultimo meteo; senza nessuno dei due 0, e il riquadro del mese mostra "--"
invece di "Gennaio 1970". `recordHistory()` usa il `dt` di OpenWeather.

## How to apply

Se serve un'ora reale in un modulo nuovo, non aggiungere una seconda
sincronizzazione e non riscrivere il confronto con la soglia: chiamare
`Clock::valido()`. Se il flusso è un task, la precondizione va nell'hook
`preconditionsMet()` della sua riga di tabella, che è il modo in cui il difetto è stato
reso inesprimibile; una guardia dentro l'esecuzione resta come difesa, non
come meccanismo. Non chiamare `configTime()` da nessuna parte, per il motivo
sul TZ spiegato sopra.

Correlate: [[scheduler_task_table]], [[maintenance_window]], [[tuya_module]],
[[timings_nvs_config]], [[timing_chain]].
