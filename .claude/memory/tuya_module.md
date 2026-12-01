---
name: Modulo Tuya (TuyaLink su MQTT)
description: Tuya.h pubblica il sensore Indoor con qualunque sensore, sempre 5 property con 0 per quelle che il sensore non misura (IAQ/acc col BME280, anche RH col BMP280), su TuyaLink con un client MQTT minimale su esp-tls; INVARIANTE dell'offline: connessione aperta dopo il PUBACK, mai DISCONNECT nè PINGREQ, keepalive 1200, rilascio solo a radio spenta in ogni punto che la spegne (wifiOff e Maintenance::chiudi); conferma del cloud solo nei primi publish dopo il boot; formato accettato, device model, catena TLS, Device Logs, task dello scheduler, badge TUYA ERR
type: project
---

`Tuya.h` (header-only, namespace `Tuya` + `Tuya::detail`) pubblica le cinque
grandezze di `Indoor::sample()` sul cloud Tuya via **TuyaLink**. `buildPayload()` ha un
solo formato a 5 property: locali `humidity` (0 con `INDOOR_SENSOR_BMP280`), `iaq` e
`iaqAccuracy` (0 senza `INDOOR_SENSOR_BME680`); il log "publish ok" resta per sensore e
stampa solo le grandezze misurate. Test `test_tuya` con `-DINDOOR_SENSOR_BME280` e
`-DINDOOR_SENSOR_BMP280`, suite intera: lo stub di `Sample` tiene tutti i campi con valori non
nulli, quindi il confronto del payload prova che escono gli 0. REGOLE DELL'UTENTE: i dati vanno
a Tuya con qualunque sensore collegato (mai disattivare la telemetria per un sensore con meno
grandezze) e le grandezze che il sensore non misura si inviano con valore 0, mai omesse. Il canale MQTT
che Tuya offre per hardware non suo. Il dispositivo si associa all'app Android
Smart Life scansionando il QR code generato dalla console; il firmware non fa
nessun pairing.

API: `begin()`, `readyToPublish()` (pura), `runPublish()`, `releaseSession()`,
`hasFailed()`. Una sessione MQTT per messaggio: connect, publish QoS 1, PUBACK;
la connessione resta poi aperta fino a `releaseSession()`.

## Posto nell'architettura

Il modulo non possiede nessun tempo: è una riga della tabella dei task del
`.ino` (vedi [[scheduler_task_table]]), con gli adattatori `runTuyaPublish`,
`tuyaReady` e `onTuyaOutcome`. Conseguenze da tenere a mente:

- `readyToPublish()` è l'hook `preconditionsMet()`: credenziali presenti (riconosciute
  con `Net::isCredentialSet()`, lo stesso criterio degli altri produttori),
  campione BSEC valido **e orologio sincronizzato**. Il campione scade al
  secondo campione perso (vedi [[bsec_modi_campionamento]]), quindi con il
  sensore guasto Tuya si sospende invece di ripubblicare un valore vecchio. Falso
  sospende il task e lo esclude dal calcolo del prossimo risveglio, e soprattutto
  **non consuma lo slot**: con un solo tentativo per cadenza, uno slot speso senza
  poter pubblicare sarebbe perso fino alla cadenza piena. La condizione
  sull'orologio conta al boot, dove la finestra di manutenzione non chiama
  `wifiOn()` e quindi non sincronizza: senza quella guardia il primo giro
  segnalerebbe un guasto Tuya che è solo un'ora non ancora pronta, pagandolo con
  due refresh pieni.
- **`maxAttempts` a 0**, unico task del firmware: un tentativo per slot
  comunque vada. I modi di fallimento di Tuya sono permanenti sulla scala dei
  minuti (credenziali, region, device model) e ogni ritento costerebbe un altro
  handshake TLS senza cambiare l'esito.
- **Segue il sensore**: nel ciclo dello scheduler il publish viene dopo il passo
  del sensore, quindi pubblica il campione appena letto. Fuori dalla fascia WiFi non
  si pubblica mai: di notte la radio resta spenta e nell'app resta l'ultimo dato
  della sera.
- Radio giù non alza il guasto: lo scheduler registra `SKIPPED` senza chiamare
  `runPublish()`, quindi lo slot resta intatto e il badge non compare.
- **I due punti che spengono la radio chiamano `Tuya::releaseSession()` subito dopo
  `WiFi.mode(WIFI_OFF)`**: `wifiOff()` del `.ino`, l'unico con cui lo scheduler
  spegne la radio, che copre anche la guardia "radio ancora accesa" prima del light
  sleep, e `Maintenance::chiudi()` alla fine della finestra di manutenzione.

Cadenza in `Timings.h` come `tuya_min`, quindi modificabile da `/config` con
persistenza NVS. **Il pavimento è `BSEC_PERIODO_ULP_S / 60`**, cioè 5 min:
sotto, la cache di Indoor non ha un campione nuovo da dare e si ripubblica lo
stesso. **Il tetto è 25 minuti** (`TUYA_PUBLISH_MIN_CEIL`, il massimo del campo
anche da `/config`): ricavato dallo stesso vincolo dello static_assert sul default,
cioè un publish ogni meno di 1,5 volte il keepalive, perchè oltre il dispositivo
risulta offline fra un publish e il successivo.
`TUYA_CONNECT_TIMEOUT_MS` / `TUYA_PUBACK_TIMEOUT_MS` / `TUYA_ACK_TIMEOUT_MS` /
`TUYA_KEEPALIVE_S` stanno in `Timings.h`; in `Tuya.h` restano solo i valori che
non sono tempi (URI del broker, identifier dei DP, `TUYA_REQUEST_ACK`).
`TUYA_PUBACK_TIMEOUT_MS` vale anche come attesa del resto di un pacchetto
iniziato.

L'ora valida la dice `Clock::valido()`, non una copia locale della soglia: il
modulo include `Clock.h` e non `Scheduler.h`, perchè la dipendenza fra moduli e
scheduler va in un verso solo.

## Stato online: la connessione non si chiude con la radio accesa

**Tuya segna offline il dispositivo nell'istante in cui la connessione si chiude**,
e l'app Smart Life nasconde i valori di un dispositivo offline dietro un overlay.
Misurato nei Device Logs della console (eu.platform.tuya.com, Device Logs del
device, con evento, motivo e payload di ogni report):

| Chiusura | Evento nei log |
|---|---|
| DISCONNECT MQTT | `Offline`, motivo `client_disconnect`, subito |
| chiusura TCP subito dopo il publish, senza DISCONNECT | `Offline`, motivo `client_closed`, circa 0,5 s |
| connessione aperta e muta per 8 minuti, keepalive 1200 | nessun `Offline`, app senza overlay |

La chiusura TCP dopo gli 8 minuti di silenzio non ha generato nessun evento: la
ragione non è chiarita. Un dispositivo che mantiene la connessione aperta e muta
resta online per **1,5 volte il keepalive dall'ultimo traffico** (keepalive
ammesso 30..1200 s). Una nuova connessione con lo stesso client id sostituisce
la precedente.

Conseguenze di design:

- Dopo il PUBACK `runPublish()` **lascia la connessione aperta**, senza PINGREQ e con
  keepalive 1200 dichiarato nel CONNECT; su ogni fallimento la chiude subito (il
  dispositivo non ha pubblicato comunque).
- `releaseSession()` la rilascia **a radio già spenta**, quando nessun FIN può uscire:
  il broker vede solo silenzio e il dispositivo resta online fino al publish
  successivo (30 minuti con 1200 s). Prima di ogni light sleep la connessione è già
  rilasciata.
- Dentro la finestra di manutenzione, dove la radio non si spegne mai, una
  connessione rimasta aperta si chiude all'inizio del `runPublish()` successivo; alla
  chiusura della finestra la rilascia `Maintenance::chiudi()`, a radio già spenta.
- **Costo**: una sessione TLS (circa 42-47 KB di heap: due buffer mbedTLS da 16,7 KB
  più contesto e catena del broker) resta occupata fino allo
  spegnimento della radio; per questo Tuya è l'ultimo task. Il log
  `[Tuya] connessione tenuta aperta ... heap libero` lo riporta a ogni publish.
- Nella finestra di manutenzione la radio non si spegne, e la sessione del ciclo
  precedente sarebbe aperta durante il download di percorso o cinema:
  `downloadImageToStore()` la chiude con `releaseSession()` prima del suo TLS. Il FIN
  esce, ma il `runPublish()` del ciclo la chiuderebbe comunque poco dopo.
- Di notte, fuori dalla fascia WiFi, il dispositivo risulta offline dopo 30 minuti:
  atteso.
- **Non verificato (solo sul dispositivo)**: che lo spegnimento della radio non faccia
  uscire un FIN o un RST dallo stack lwIP (distruzione dell'interfaccia con socket
  aperti). Nel core `WiFi.disconnect(true, false)` ferma il WiFi (`esp_wifi_stop()`)
  prima di distruggere i netif, quindi un abort del PCB parte a radio già ferma. Si
  controlla nei Device Logs: dopo ogni `Online` non deve comparire un `Offline` con
  motivo `client_closed`, nemmeno dopo la chiusura della finestra di manutenzione.

### Invariante da non rompere

La correzione dell'offline regge su quattro regole, e violarne una riporta il
dispositivo Offline nell'app (`client_disconnect` o `client_closed` nei Device Logs):

- la connessione non si chiude mai con la radio accesa;
- nessun DISCONNECT e nessun PINGREQ, keepalive 1200 dichiarato nel CONNECT;
- Tuya resta l'ultimo task della tabella;
- ogni punto che spegne la radio esegue `WiFi.disconnect(true, false)`,
  `WiFi.mode(WIFI_OFF)` e solo dopo `Tuya::releaseSession()`: oggi `wifiOff()` del
  `.ino` e `Maintenance::chiudi()`. Un punto nuovo che spegne la radio deve fare lo
  stesso, perchè il rilascio prima dello spegnimento fa uscire il FIN.

Il rilascio in `chiudi()` serve perchè una sessione aperta nella finestra e
sopravvissuta allo spegnimento verrebbe chiusa dal `runPublish()` successivo con la
radio di nuovo accesa: se lo stack non avesse già abortito il PCB alla distruzione
del netif, il FIN uscirebbe proprio allora. L'unica chiusura a radio accesa ammessa è
quella di `downloadImageToStore()` dentro la finestra, che libera heap al TLS del
download. Le HTTPS di `Net.h` (meteo, calendari, immagini) usano `WiFiClientSecure` e
non condividono niente con la sessione esp-tls di Tuya: cambiarne la configurazione
TLS, verifica o ripresa delle sessioni, non la tocca.

Un rischio analogo viene dalla conferma del cloud: un `report_response` arrivato dopo
l'attesa, cioè a radio spenta, viene ritrasmesso dal broker sulla connessione muta, e
alla riaccensione lo stack risponde RST al segmento di un PCB che non esiste più, che
Tuya registra come `Offline client_closed` prima del nuovo CONNECT (plausibile, non
misurato). Per questo la conferma si chiede solo dopo il boot, vedi sotto.
- `esp_tls_conn_destroy()` non invia nessun close_notify (`libesp-tls.a` non riferisce
  `mbedtls_ssl_close_notify`): è solo il FIN TCP.

**Perchè il client non è esp-mqtt**: la connessione deve restare aperta senza un task
che la serva, e `esp_mqtt_client_stop()` invia un DISCONNECT quando il client è
connesso (lo stato `MQTT_STATE_CONNECTED` lo decide, nessuna API pubblica lo evita;
`esp_mqtt_abort_connection` è statica). Chiudere il trasporto dall'event handler
lascerebbe il task a leggere un socket chiuso (`FD_SET(-1)` nel `select` del
transport). Il core è IDF 5.5.5, esp-mqtt in `0e9ec17`.

## Protocollo TuyaLink, formule verificate

Confermate dalla doc Tuya, dal componente ESPHome `hzkincony/esphome-tuya-iot`, dall'SDK
ufficiale `tuya/tuya-iot-core-sdk` (`src/tuyalink_core.c`) e dal broker reale
(CONNACK 0 e `report_response` con `code` 0).

```
broker    mqtts://m1.tuyaeu.com:8883        (EU centrale; us / ueaz.us / weaz.eu / cn / in)
clientId  tuyalink_{deviceId}
username  {deviceId}|signMethod=hmacSha256,timestamp={ts10},secureMode=1,accessType=1
password  hex_lower(HMAC_SHA256(key=deviceSecret,
                    msg="deviceId={deviceId},timestamp={ts10},secureMode=1,accessType=1"))
topic     tylink/{deviceId}/thing/property/report
risposta  tylink/{deviceId}/thing/property/report_response
modello   tylink/{deviceId}/thing/model/get  ->  .../model/get_response
```

Vincoli che non si vedono dal codice:

- **MQTT 3.1.1 obbligatorio**: 3.1 e 5 rifiutati. QoS 0 e 1, QoS 2 non supportato.
- CONNECT con flag `0xC2` (username, password, sessione pulita).
- `ts10` in **secondi, 10 cifre**, e deve essere **identico** in username e nella
  stringa firmata: due `time(nullptr)` separati sbagliano a cavallo del secondo,
  producendo un fallimento intermittente.
- Ordine e presenza dei campi `secureMode=1,accessType=1` sono parte della firma:
  non riordinabili.
- Serve una licenza per device (authorization code gratuiti in sviluppo).

Il **device model** si legge dal dispositivo con `thing/model/get` e payload
`{"msgId":..,"time":..,"data":{"format":"complete"}}`: la risposta porta, per ogni
property, `code`, `abilityId`, `accessMode` e `typeSpec` (tipo, min, max, step, scale).
È il modo di verificare identifier e tipi senza passare dalla console.

## Payload e device model

```json
{"msgId":"7","time":1757246400,"data":{"temp_value":{"value":234},"hum_value":{"value":47},"press_value":{"value":1013},"iaq_value":{"value":48},"iaq_acc":{"value":2}},"sys":{"ack":1}}
```

- **`data` vuole oggetti con `value`**, non il valore piatto (il componente ESPHome
  scrive la forma piatta: non conforme, e il fallimento è silenzioso).
- **Il `time` per property è omesso e il cloud accetta lo stesso** (`code` 0): la doc lo
  marca "Required" e l'SDK lo manda, ma il messaggio senza passa; passano anche le forme
  con `time` per property in secondi e in millisecondi. Il `time` di messaggio vale per
  tutte le property e accetta 10 o 13 cifre; il firmware usa i secondi.
- **`msgId` è una stringa di max 32 caratteri**; l'SDK usa un contatore incrementale.
- L'SDK pubblica in QoS 0. Il modulo usa QoS 1: il PUBACK è l'unico segnale di
  consegna disponibile prima di tornare a dormire.
- Il `time` del messaggio è l'epoch del campione (`millis() - lastUpdateMs`), non l'istante
  del publish: il campione si legge prima della radio e dei fetch che precedono Tuya,
  e se l'interrogazione del ciclo non ne ha portato uno nuovo è quello di un ciclo prima.

**Device model della console** (letto con `thing/model/get`): tutte le property sono
`ro`. Gli identifier coincidono con i `TUYA_DP_*`.

| Campo di Sample | Tipo C | Identifier | Tipo nel modello | Range |
|---|---|---|---|---|
| `temperature` | `float` | `temp_value` | `value`, scale 1, step 1 | **-2500..6000** (= -25,0..60,0 °C, vedi sotto) |
| `humidity` | `uint8_t` | `hum_value` | `value`, scale 0, step 1 | 0..100 % |
| `pressure` | `uint16_t` | `press_value` | `value`, scale 0, step 1 | 0..1500 mBar |
| `iaq` | `uint16_t` | `iaq_value` | `value`, scale 0, step 1 | 0..500 |
| `iaqAccuracy` | `uint8_t` | `iaq_acc` | `value`, scale 0, step 1 | 0..5 |

**Niente property Float**: con `temp_value` Float il cloud accetta il report (`code` 0) ma
l'app non mostra il DP (verificato: le quattro Value comparivano, la temperatura no). Il
catalogo dei tipi della console elenca nove tipi senza Float (value, string, date, boolean,
enum, raw, struct, array, fault) e l'SDK dell'app TuyaLink mappa sui DP solo value, string,
date, bool, enum, bitmap, array, struct. Quindi `temp_value` è Value con scale 1 e il
firmware manda i decimi interi (`toTenths()` in `Tuya.h`: 23,4 °C -> 234, NaN -> 0). La
scale va tenuta a 1 sulla temperatura e a 0 sulle altre quattro: una scale diversa scala il
valore nell'app senza che niente segnali l'errore.

**Limiti di una Value con scale > 0 moltiplicati per 10^scale una volta in più** (misurato
con `thing/model/get` e report con sys.ack): il cloud controlla il valore ricevuto
contro min/max divisi per 10^scale, ma lo mostra diviso per 10^scale. Con `temp_value`
-250..600 scale 1: 236 rifiutato (2006, `data value illegal`, `partialFailure`: le altre
property passano), 23.8 accettato ma mostrato 2.38 °C. Con -2500..6000 scale 1: 236
accettato e mostrato 23.60 °C. Quindi in console min/max = intervallo in decimi x 10.

## Il fallimento silenzioso, e come si diagnostica

**Il PUBACK conferma la consegna MQTT, non l'accettazione dei datapoint.** Con un
identifier fuori dal modello (2003), un valore fuori dai limiti o una scale non
combaciante il publish risulta riuscito e i valori non compaiono nell'app.

Il `report_response` **non arriva di default**: richiede `"sys":{"ack":1}`. Il modulo lo
implementa sotto `TUYA_REQUEST_ACK` (default 0 in `Tuya.h`; il `.ino` lo tiene a 1): a 1
la conferma si chiede solo nei primi `TUYA_ACK_BOOT_PUBLISHES` (3) publish dopo ogni
boot, contati in RAM, che bastano a vedere un device model disallineato senza esporre
ogni ciclo al rischio della risposta tardiva descritto nell'invariante. In quei publish
aggiunge il campo, sottoscrive il topic di risposta attendendo il SUBACK prima di
pubblicare (controllato su packet id e return code 0x80: un rifiuto si logga e non
blocca la telemetria), e logga il `code`, cercato nel corpo intero prima del
troncamento per il log, o il corpo in caso di rifiuto. A 0 non la chiede mai. Codici: 0 ok, 1003
formato dati, 1004 device inesistente, 2002 modello non definito, 2003 property non
definita, 2006 verifica dati fallita. Un rifiuto **non alza il badge**: l'esito di
`runPublish()` resta quello del PUBACK.

Strumenti di diagnosi: i **Device Logs** della console mostrano ogni report (payload,
risultato, valori per property) e gli eventi Online/Offline con il motivo; "Online
Debugging" e "Device Debugging" funzionano solo con il device online, quindi con
sessioni brevi non servono. Senza dispositivo si prova tutto dal PC con un client MQTT
minimale su `ssl` (connect, model/get, publish con sys.ack): il device model e il
`report_response` sono la verità.

## TLS: la catena del broker e il bundle del core

La catena presentata da `m1.tuyaeu.com:8883` cambia: sono state osservate catene
DigiCert (RapidSSL) e GoDaddy. La corrente è leaf `*.tuyaeu.com` → GoDaddy TLS
Intermediate CA DV R1v1 → GoDaddy TLS Root CA R1 → Go Daddy Root Certificate Authority G2
(autofirmata), con verifica piena riuscita. Il SAN wildcard copre `m1.tuyaeu.com`, quindi
**non serve `skip_cert_common_name_check`**.

Il bundle del core (`libmbedtls.a`, `esp_crt_bundle_attach`, 112 root CA) contiene Go
Daddy Root G2, DigiCert Global Root G2 e Starfield Root G2: per questo il modulo usa il
bundle e non un PEM, che andrebbe rifatto a ogni rotazione di CA. La verifica va fatta
perchè su questa connessione transita l'HMAC del DeviceSecret; le HTTPS di `Net.h` usano
lo stesso bundle, ma da `WiFiClientSecure` e solo dove portano segreti.

## Cosa offre il core, e i gotcha di esp-tls

Zero librerie da installare, tutto in `esp32-libs/<versione del core>`: `esp-tls` per il trasporto,
`mbedtls/md.h` per l'HMAC (`mbedtls_md_hmac()` one-shot), `lwip/sockets.h` per `select()`.

- `esp_tls_conn_new_sync()` ritorna 1 o -1; su -1 l'handle va comunque distrutto con
  `esp_tls_conn_destroy()`, e il motivo si legge con `esp_tls_get_error_handle()`.
- `cfg.timeout_ms` limita la connessione; i timeout di lettura li fa il modulo con
  `select()` sul socket (`esp_tls_get_conn_sockfd()`), dopo aver controllato
  `esp_tls_get_bytes_avail()`: i byte già decifrati da mbedtls non si vedono dal socket.
- `esp_tls_conn_read/write` ritornano `ESP_TLS_ERR_SSL_WANT_READ/WRITE` da riprovare;
  0 in lettura è connessione chiusa.
- L'handshake gira nello stack del task Arduino, come quello dei `WiFiClientSecure`
  degli altri moduli, e costa circa 42-47 KB di heap per sessione
  (`CONFIG_MBEDTLS_SSL_MAX_CONTENT_LEN=16384` per due buffer da 16,7 KB, asymmetric non
  attivo, `CONFIG_MBEDTLS_SSL_KEEP_PEER_CERTIFICATE` che tiene la catena). esp-tls in
  questo core non ha la ripresa delle sessioni (`CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS`
  spento): ogni CONNECT fa l'handshake completo.
- Un pacchetto in ingresso più grande del buffer di ricezione (384 byte) si legge e si
  scarta, per restare allineati ai pacchetti successivi; il resto di un pacchetto
  iniziato che non arriva fa considerare persa la sessione.

## Decisioni di design non ovvie

1. **`failedLast` pessimista**: alzato prima di qualunque operazione fallibile e
   azzerato **solo** dal PUBACK, così ogni uscita anticipata lascia il guasto
   segnalato anche se in futuro si aggiunge un `return` in mezzo alla sequenza.
   Non è la politica dello slot, che è dello scheduler: è solo lo stato del badge.
2. **`snprintf` e non ArduinoJson** per il payload: schema fisso noto a compile
   time, niente da parsare, e un `JsonDocument` allocherebbe nel momento di
   massima pressione di heap. Il campo `sys` è concatenato al format come macro,
   così la composizione resta un unico `snprintf` senza rami.
3. **Posizione in tabella: ultima**, dopo percorso e cinema. Con la connessione tenuta
   aperta fino allo spegnimento della radio, in qualunque altra posizione la sessione
   TLS inattiva starebbe accanto all'immagine in RAM (66-81 KB) e alla sessione del
   download. La generazione dell'immagine lato render.com la coprono preparazione, meteo e calendari.
4. **Guardia difensiva su `s.valid` dentro `runPublish()`**, benchè `readyToPublish()` la
   copra già: pubblicare senza campione manderebbe cinque zeri al cloud,
   indistinguibili nell'app da una misura vera.
5. **Buffer statici** (trasmissione da 512 byte con intestazione scritta a ritroso, corpo
   di ricezione da 384): niente stack nè heap per i pacchetti, e un pacchetto parte con
   una sola scrittura.

## Badge TUYA ERR sul pannello

`Weather::detail::drawIndoorTuyaBadge()` disegna `TUYA ERR` in FONT_SMALL rosso,
seduto sul bordo inferiore del riquadro Interno e allineato al suo margine destro
(con la striscia bianca che interrompe il bordo), quando `Tuya::hasFailed()`. **Tuya
non comanda il refresh**: il badge si legge al momento del disegno, e il frame si
disegna comunque a ogni ciclo della fascia WiFi, quindi compare o sparisce nel frame
del ciclo in cui è cambiato l'esito.

Perchè sul bordo inferiore, misurato dalle tabelle GFXglyph: sul bordo superiore
il titolo "Interno" in FONT_TITLE occupa 80 px e il badge in FONT_SMALL 100,
contro i 168 utili del riquadro largo 200. Accanto al titolo entrerebbe solo in
Picopixel, che sul vetro è alto circa 1 mm e il firmware non usa.

## Test su host

`test/test_tuya.cpp` compila il `Tuya.h` vero contro un `esp-tls` finto che fa da broker
scriptabile (`test/stub/esp_tls.h`) e un HMAC-SHA256 indipendente
(`test/stub/mbedtls/md.h`, vettore RFC 4231), due volte: con `TUYA_REQUEST_ACK` a 1 e a 0.
Controlla il contenuto di CONNECT, SUBSCRIBE e PUBLISH, che non partano mai DISCONNECT
nè PINGREQ, che la connessione resti aperta dopo il PUBACK e si rilasci senza scrivere
byte, la chiusura su ogni fallimento, i timeout con broker muto, le letture frammentate
e i pacchetti oltre il buffer; la conferma del cloud solo nei primi publish dopo il
boot nei due modi di `TUYA_REQUEST_ACK`, il SUBACK rifiutato o con id estraneo, e il
`code` oltre il troncamento del log. Il test dichiara da sè le guardie di `Env.h`, `Indoor.h`
e `Net.h`, che veri tirerebbero dentro credenziali, BSEC e `WiFiClientSecure`. Rete, TLS
e comportamento dello stack lwip allo spegnimento della radio non sono coperti.

## How to apply

Al bring-up, in quest'ordine: log seriale (`publish ok`, poi `il cloud ha accettato`),
poi i **Device Logs** della console per verificare i valori e che dopo ogni `Online` non
segua un `Offline` con motivo `client_closed`, poi l'app (dispositivo online, nessun
overlay, valori visibili).

Su un errore di connessione, `connect_return_code` 0x04/0x05 punta a credenziali, firma
o timestamp; un errore di trasporto punta a CA, DNS o **region del broker diversa da
quella dell'account Smart Life**, che dà un errore indistinguibile da credenziali
sbagliate.

Correlate: [[scheduler_task_table]] per la tabella dei task e i suoi hook,
[[timings_nvs_config]] per pavimenti e vincoli incrociati delle cadenze,
[[clock_sntp]] per la dipendenza dall'ora assoluta, [[fetch_flag_ordering]] per
l'ordering dei flag.
