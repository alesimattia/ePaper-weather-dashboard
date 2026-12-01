#include <SPI.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <driver/gpio.h>

/**
 * Necessario per Adafruit_GFX per disegnare testo e linee
 * Costo: ~15 KB di flash in piu'
 */
#define ENABLE_GxEPD2_GFX 1
/**
 * Il bus HSPI non lo abilita nessuna macro: GxEPD2 e i driver del submodule
 * prendono il bus dall'oggetto passato a selectSPI(), e non leggono simboli di
 * configurazione. Il remap sta quindi tutto in initDisplay(), in una chiamata:
 * l'overload nativo di display.init() che riceve bus e impostazioni, con il bus
 * aperto da GxEPD2_SOLUM::beginBus(hspi, 13, 12, 14, 15, ...).
 *
 * Ed è obbligatorio, non stilistico: la Waveshare E-Paper ESP32 Driver Board
 * scambia SCK e MOSI rispetto al default HSPI (SCK sul 13, MOSI sul 14), e il
 * 12 è un MISO fittizio perchè sul FPC a 24 pin del pannello la linea dati di
 * ritorno non esiste. È codice board-specific, quindi vive qui e non nei
 * Layout_*.h, che descrivono il pannello.
 */

/**
 * Selezione del pannello display: scommenta UNA SOLA delle due varianti
 * per scegliere driver, coordinate del layout e font.
 *   - DISPLAY_VARIANT_097C -> Layout_097c.h (SOLUM 9.7" 960w x 672h BWR)
 *   - DISPLAY_VARIANT_122C -> Layout_122c.h (SOLUM 12.2" 960w x 768h BWR)
 *
 * I due Layout_*.h definiscono lo stesso namespace `Layout` con gli stessi
 * simboli (Panel, pin, font, coord), quindi la logica applicativa nei
 * moduli (Weather/Calendar/Graphics/icons) non cambia. Il define va prima
 * di #include "Layout.h" o di qualunque header che lo includa transitivamente.
 */
#define DISPLAY_VARIANT_097C
//#define DISPLAY_VARIANT_122C

/**
 * REFRESH DIFFERENZIALE B/N. 1 = un frame è un partial da ~0,64 s quando il
 * piano rosso non è cambiato rispetto a quello sul vetro, altrimenti un refresh
 * pieno da ~24 s; 0 = ogni frame è un refresh pieno, come prima.
 *
 * Il driver 097c sa fare un partial in bianco e nero, ma un frame partial non
 * può nè aggiungere nè togliere rosso: il rosso già sul vetro resta fermo,
 * perchè la waveform non pilota i pixel il cui bit è uguale nelle due RAM
 * (misurato, sezione PARTIAL del driver). Per questo il firmware disegna il
 * frame come sempre e il driver, che riceve i due piani una pagina alla volta,
 * confronta il piano rosso con quello dell'ultimo frame pieno: se è identico
 * parte il partial, altrimenti il pannello non si tocca e il frame si rifà in
 * pieno (GxEPDFrame::render() della libreria). Il meccanismo sta nella sezione REFRESH
 * DIFFERENZIALE del driver, la politica (catena massima di partial, soglia di
 * temperatura, distanza massima dall'ultimo frame) in PartialRefresh.h e
 * Timings.h.
 *
 * Gli elementi che cambiano a ogni ciclo, come la temperatura del riquadro
 * Interno, sono in nero perchè un testo rosso che si sposta impedirebbe il
 * partial. Le API opt-in del vecchio partial, che lavorano fuori dal
 * template, non stanno nel driver di produzione ma nell'esempio
 * examples/097c/panel_diagnostic della libreria.
 *
 * Prima di abilitarlo su un pannello nuovo conviene provare l'esempio
 * GxEPD2_SOLUM_ESL/examples/097c/differential_check, che verifica sul vetro le
 * assunzioni mai misurate (orientamento delle RAM, power off fra due passate,
 * sonno di minuti). A 0 il driver non calcola nessun CRC e il percorso di
 * scrittura resta quello di prima.
 */
#define DISPLAY_PARTIAL_REFRESH 0 //ghosting on solum 9.7" panel :'(

/**
 * SALTO DEL REFRESH A FRAME INVARIATO. 1 = se il frame è identico a quello
 * già sul vetro il driver non lancia nessun refresh, né partial né pieno; 0 = ogni
 * frame va al pannello, come prima.
 *
 * Il confronto sta nel driver, nello stesso passaggio paged che manda i piani
 * al controller: un CRC32 concatenato per piano, nero e colore, contro quello
 * dell'ultimo frame effettivamente mandato al vetro. Confronta l'uscita del
 * disegno e non i dati che l'hanno prodotta, quindi nessun ingresso del disegno
 * si può dimenticare, e non costa un disegno in più. Vale per ogni driver che
 * lo dichiara, con o senza il differenziale, e per questo è indipendente da
 * DISPLAY_PARTIAL_REFRESH. Ogni frame saltato non occupa il pannello e non fa
 * crescere la catena dei partial. I valori del riquadro Interno si mostrano
 * arrotondati (Indoor::shown*()) proprio perchè le oscillazioni sotto la
 * risoluzione utile non cambino il frame.
 */
#define DISPLAY_SKIP_UNCHANGED 1

/**
 * HTTPS dei produttori di rete (Net.h). TLS_VERIFY a 1 verifica il certificato
 * dove passano segreti, con il bundle CA del core; a 0 tutto torna insecure,
 * come uscita di emergenza. TLS_SESSION_RESUME a 1 riprende le sessioni con i
 * ticket e salta l'handshake completo, la parte di calcolo della radio accesa;
 * a 0 ogni connessione fa l'handshake completo, per confrontare i tempi.
 */
#define TLS_VERIFY 1
#define TLS_SESSION_RESUME 1

/**
 * Frequenza della CPU durante il passo di rete, fra wifiOn() e wifiOff(): gli
 * handshake TLS sono calcolo a radio accesa, e finire prima spegne prima la
 * radio. Fuori dal passo di rete resta quella della configurazione della board.
 */
#define NETWORK_CPU_MHZ 240

/**
 * Verbosita' dei log seriali (Log.h). 0 = nessun log, 1 = operativi,
 * 2 = 1 + dettaglio per elemento. Va dichiarata qui, prima degli include
 * dei moduli, cosi' che il fallback #ifndef di Log.h la raccolga.
 */
#define LOG_LEVEL 2

/**
 * Conferma applicativa del cloud Tuya, da alzare durante il bring-up e da
 * riabbassare a regime: il PUBACK dice che il broker ha ricevuto il messaggio,
 * non che il cloud ne abbia accettato il contenuto. Costo e meccanismo sono
 * documentati in Tuya.h, dove il valore ha anche il suo default.
 */
#define TUYA_REQUEST_ACK 1

// ---------------------------------------------------------------------------
// Cadenze, timeout e pavimenti stanno tutti in Timings.h, che va incluso PRIMA
// dei moduli perche' i loro #ifndef li raccolgano. Le cadenze sono anche
// modificabili a runtime dalla pagina di configurazione, con persistenza NVS:
// vedi Timings::begin(), chiamata per prima in setup().
// ---------------------------------------------------------------------------
#include "Timings.h"

/**
 * Origine del server cinema, unico punto in cui compare il dominio: l'URL
 * dell'immagine, che serve anche alla preparazione, lo compone
 * buildCinemaUrl() dalle misure del layout, e la sonda usa <origine>/health.
 * Non e' un tempo, quindi non sta in Timings.h; il timeout delle richieste
 * abbandonate invece si' (CINEMA_PREWARM_TIMEOUT_MS).
 */
#define CINEMA_ORIGIN      "https://cinema-epd.onrender.com"

/** Origine del servizio routefinder (submodule omonimo), con lo stesso ruolo
 *  di CINEMA_ORIGIN: l'URL dell'immagine lo compone buildRouteUrl(). */
#define ROUTEFINDER_ORIGIN      "https://routefinder-epd.onrender.com"

/**
 * Un server render.com del free tier: l'ultimo contatto e l'ultima sveglia
 * decidono se serve la sonda, se il download si rinvia e se mandare la
 * preparazione (vedi wakeOrPrepare()). Gli istanti sono quelli di invio delle
 * richieste, così l'età calcolata non è mai minore dell'inattività che misura
 * render. Sta prima di ogni funzione del file perchè il preprocessore di
 * Arduino ne genera i prototipi in quel punto, e quelli che lo nominano non
 * compilerebbero.
 */
struct RenderServer
{
	const char *flow;
	const char *healthUrl;   // sonda e sveglia: aperto, senza lavoro nè API a pagamento a monte
	bool contacted;          // falso finchè il server non ha risposto, o dopo RENDER_SPINDOWN_MS
	uint32_t lastContactMs;  // millis() all'invio dell'ultima richiesta che ha avuto risposta
	bool woken;              // sveglia senza risposta registrata, falso dopo RENDER_SPINDOWN_MS
	uint32_t wokenMs;        // millis() all'invio della sveglia
};

static RenderServer g_cinema_server = {"cinema", CINEMA_ORIGIN "/health", false, 0, false, 0};
static RenderServer g_route_server = {"route", ROUTEFINDER_ORIGIN "/health", false, 0, false, 0};

#include <GxEPD2_3C.h>
#include "Layout.h"   // dispatcher: include Layout_097c.h o Layout_122c.h in base al #define DISPLAY_VARIANT_*

// Wallpaper predefinito in PROGMEM, mostrato finchè la partizione non ne ha uno caricato da /wallpaper
#include "wallpaper/img_great_wave.h" //img_great_wave_desc

/** Weather.h contiene logica, fetch OpenWeather One Call 3.0, cache,
 * rendering banner. Il .ino si limita ad accendere/spegnere il WiFi
 * al momento giusto e a chiamare Weather::render() per aggiornare il
 * display.
 *
 * include transitivamente Calendar.h e Indoor.h
 * => basta questo piu' Maintenance.h per avere tutte le API dei moduli */
#include "Weather.h"
#include "Maintenance.h"
// Telemetria del sensore Indoor verso il cloud Tuya (TuyaLink su MQTT). Non disegna nulla:
// il pannello la interroga solo per il badge di guasto del riquadro Indoor.
#include "Tuya.h"
#include "Env.h"
#include "Log.h"
#include "Clock.h"
#include "Net.h"
#include "Scheduler.h"
#include "CinemaStore.h"
#include "WallpaperStore.h"
#include "Routefinder.h"

SPIClass hspi(HSPI);

/**
 * Bluetooth permanentemente disattivo. Il firmware non lo usa, e queste due
 * funzioni, che il core dichiara sovrascrivibili (esp32-hal-bt.h), fanno sì che
 * initArduino() rilasci comunque la memoria del controller BT, ~36 KB: il
 * rilascio è irreversibile fino al riavvio, quindi il controller non può più
 * partire, anche se un domani una libreria BT entrasse nel link.
 */
extern "C" bool btClassicInUse(void) { return false; }
extern "C" bool bleInUse(void) { return false; }

/**
 * Istanza del display. Tipo del pannello (Layout::Panel), altezza della page
 * (Layout::PAGE_HEIGHT) e costruzione del driver (Layout::makePanel) arrivano
 * dal Layout selezionato: i costruttori dei driver hanno arità diversa fra
 * un pannello e l'altro e la factory tiene questa riga indipendente dal
 * pannello montato. Aggiungere un terzo display non tocca il .ino.
 *
 * I pin HSPI del bus (SCK/MISO/MOSI/SS = 13/12/14/15) restano qui perchè sono
 * board-specific (Waveshare ESP32 Driver Board), non display-specific.
 */
GxEPD2_3C<Layout::Panel, Layout::PAGE_HEIGHT> display(Layout::makePanel());

/**
 * Sorveglianza di hasFastPartialUpdate, che resta false con il differenziale
 * acceso o spento.
 *
 * GxEPD2_3C consulta il flag in un solo punto (GxEPD2_3C.h:355), in modalità
 * finestra parziale, e fa ripetere l'intero loop paged dopo il refresh,
 * riscrivendo i due piani senza rinfrescare e senza riallineare 0x26: lavoro
 * buttato. Il differenziale non lo usa, perchè passa da refresh(false) del loop
 * a finestra piena. L'assert resta come tripwire: vederlo a true vorrebbe dire
 * che qualcuno ha creduto che quel flag abiliti il partial.
 */
static_assert(!Layout::Panel::hasFastPartialUpdate,
			  "Il driver dichiara hasFastPartialUpdate = true, ma il partial di questo driver non passa da quel flag: "
			  "ripete il loop paged senza rinfrescare, lavoro buttato. Il refresh differenziale si abilita con "
			  "DISPLAY_PARTIAL_REFRESH. Rimettere false nel driver.");

/**
 * Attesa del BUSY del pannello in light sleep invece che a CPU accesa: un
 * refresh pieno dura ~24 s, ed è la voce più costosa del ciclo dopo la radio.
 * GxEPD2 la chiama in _waitWhileBusy() finchè il BUSY resta attivo e ricontrolla
 * il pin dopo ogni chiamata; il suo timeout resta valido perchè micros() avanza
 * anche durante il light sleep.
 *
 * Il risveglio è il BUSY che torna basso, con un timer di sicurezza. A radio
 * accesa, cioè nella finestra di manutenzione, resta l'attesa attiva: il light
 * sleep staccherebbe access point e web server.
 */
static void waitBusyAsleep(const void*)
{
	// Ogni fetta dell'attesa è progresso del refresh, anche con l'attesa attiva
	// della finestra di manutenzione: il watchdog del loop non deve scattare.
	esp_task_wdt_reset();
	if (WiFi.getMode() != WIFI_OFF || Layout::BUSY_WAKE_PIN < 0)
	{
		delay(1);
		return;
	}
	const gpio_num_t busyPin = (gpio_num_t)Layout::BUSY_WAKE_PIN;
	gpio_wakeup_enable(busyPin, GPIO_INTR_LOW_LEVEL);
	esp_sleep_enable_gpio_wakeup();
	esp_sleep_enable_timer_wakeup((uint64_t)DISPLAY_BUSY_SLEEP_SLICE_MS * 1000ULL);
	Serial.flush();
	esp_light_sleep_start();
	// La sorgente GPIO va tolta: lasciata attiva, con il BUSY basso
	// risveglierebbe subito ogni light sleep dello scheduler.
	esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
	gpio_wakeup_disable(busyPin);
}

/**
 * Inizializza il bus HSPI e il display in orientamento landscape fisso.
 * Chiamato una sola volta in setup().
 *
 * Contratto d'uso del driver per tutto il firmware, e qui è il posto giusto
 * perchè è dove si scelgono bus e modalità. Solo full-window: init() la imposta
 * e GxEPDFrame::render() la richiama a ogni frame come difesa, perchè in
 * partial-window il template chiamerebbe refresh(x, y, w, h), che sul driver
 * 097c fa comunque un refresh pieno. Il partial passa invece dal refresh
 * differenziale del loop paged a finestra piena, acceso qui sotto e guidato da
 * GxEPDFrame::render(). Le API opt-in del vecchio partial stanno nell'esempio
 * panel_diagnostic della libreria, non nel driver. Il resto lo gestisce il
 * driver da sè: init dei due piani alla prima scrittura, ricarica della
 * waveform dall'OTP a ogni refresh pieno, e ripulitura della RAM al risveglio
 * da hibernate(), che con un riferimento valido non manda il controller in
 * deep sleep.
 */
void initDisplay()
{
	// Overload nativo di GxEPD2_3C: selectSPI() prima di init(). SCK, MISO, MOSI e
	// SS sono quelli della board (HSPI con SCK e MOSI scambiati); 10 MHz è il
	// massimo raccomandato per i pannelli SSD1677 sul suo cablaggio.
	display.init(115200, true, 2, false, hspi, GxEPD2_SOLUM::beginBus(hspi, 13, 12, 14, 15, 10000000));
	display.epd2.setBusyCallback(waitBusyAsleep);
	display.setRotation(Layout::ROTATION);
	// Un driver senza il differenziale ignora la chiamata: resta sul refresh pieno.
	PartialRefresh::setEnabled(display.epd2, DISPLAY_PARTIAL_REFRESH != 0);
	// Indipendente dal differenziale; un driver senza l'API ignora la chiamata.
	PartialRefresh::setSkipUnchanged(display.epd2, DISPLAY_SKIP_UNCHANGED != 0);
}

// ===========================================================================
// Riquadro in alto a sinistra: percorso, cinema o wallpaper
//
// L'immagine occupa Layout::CINEMA_W x Layout::CINEMA_H a partire da
// (Layout::CINEMA_X, Layout::CINEMA_Y) e occupa la colonna sinistra dentro i
// margini fino al banner, con la scheda del calendario a destra. Le misure le
// deriva Layout_common.h. Convenzione: NwxMh = N px larghezza x M px altezza.
//
// Percorso e cinema si scaricano nelle loro fasce (Routefinder::scheduledImage)
// in un buffer in RAM, CinemaStore, che non consuma la flash e che un riavvio
// svuota, e il cinema un'ultima volta al primo ciclo dopo la fine della sua
// fascia (task cinefine); il wallpaper sta nella partizione in flash,
// WallpaperStore, e si carica dalla manutenzione. Fuori dalle fasce, o con
// l'immagine programmata assente o non più valida, il riquadro mostra
// wallpaperCarousel(): il wallpaper, alternato a ogni frame con il cinema di
// stasera dopo il suo ultimo download.
// ===========================================================================

/**
 * Le dimensioni dell'area sono in Layout::CINEMA_W (larghezza X) / CINEMA_H
 * (altezza Y) / CINEMA_STRIDE / CINEMA_PLANE_SZ / CINEMA_TOTAL_SZ, e gli URL
 * dei server si compongono da quelle: cambiare display regola da solo sia la
 * query string sia la misura dell'immagine attesa.
 *
 * GxEPDImage::showImage() non clippa e disegna dalla width/height del
 * Descriptor: drawTestBackground() taglia le righe all'altezza CINEMA_H.
 * Le immagini scaricate e il wallpaper caricato hanno sempre la misura esatta,
 * perchè download e upload rifiutano ogni altra lunghezza.
 */

static_assert(Layout::CINEMA_PLANES == 2,
			  "Layout::CINEMA_PLANES: il descrittore e l'URL del cinema prevedono black e red");

/**
 * Valore del parametro colors dell'endpoint /cinema/arduino per un numero di
 * piani: un piano solo e' bianco e nero, due sono black e red.
 */
static constexpr const char *cinemaColorsParam(uint8_t planes)
{
	return planes <= 1 ? "bw" : "bwr";
}

/**
 * Compone l'URL dell'immagine cinema dalle misure del layout, così larghezza,
 * altezza e piani chiesti al server non possono divergere dal buffer. Serve al
 * download e alla preparazione (wakeOrPrepare()).
 * @return false se l'URL non entra in `size`: un troncamento manderebbe al
 *         server un'altra misura.
 */
static bool buildCinemaUrl(char *url, size_t size)
{
	const int length = snprintf(url, size,
		CINEMA_ORIGIN "/cinema/arduino?width=%d&height=%d&colors=%s&dither=floyd",
		(int)Layout::CINEMA_W, (int)Layout::CINEMA_H, cinemaColorsParam(Layout::CINEMA_PLANES));
	if (length < 0 || length >= (int)size)
	{
		LOG("cinema", "URL troncato (%d caratteri)", length);
		return false;
	}
	return true;
}

/**
 * Compone l'URL del percorso con partenza e arrivo di Routefinder e
 * la misura del riquadro. Serve al download: il percorso non ha preparazione.
 * @return false se l'URL non entra in `size`.
 */
static bool buildRouteUrl(char *url, size_t size)
{
	const int length = Routefinder::buildUrl(url, size, ROUTEFINDER_ORIGIN,
		(uint16_t)Layout::CINEMA_W, (uint16_t)Layout::CINEMA_H, cinemaColorsParam(Layout::CINEMA_PLANES));
	if (length < 0 || length >= (int)size)
	{
		LOG("route", "URL troncato (%d caratteri)", length);
		return false;
	}
	return true;
}

/**
 * Vero se il server ha risposto da meno di RENDER_SPINDOWN_MS. Il flag si
 * azzera al primo controllo oltre la soglia: senza, dopo 24,8 giorni senza
 * contatti il confronto signed su millis() si invertirebbe.
 */
static bool isServerAwake(RenderServer &server)
{
	if (!server.contacted) return false;
	if ((int32_t)(millis() - server.lastContactMs) >= (int32_t)RENDER_SPINDOWN_MS)
	{
		server.contacted = false;
		return false;
	}
	return true;
}

/** Vero se la risposta viene dall'app: un 5xx può essere del proxy di
 *  render.com durante un deploy o l'avvio, e non prova che l'istanza sia su. */
static bool isAppResponse(int code)
{
	return code > 0 && code < 500;
}

/**
 * Registra una risposta HTTP del server, cioè la prova che l'istanza è su.
 * @param sentMs millis() all'invio della richiesta, così l'età del contatto non
 *        è mai minore dell'inattività che misura render.
 */
static void noteServerContact(RenderServer &server, uint32_t sentMs)
{
	server.contacted = true;
	server.lastContactMs = sentMs;
}

/** Vero se una sveglia senza risposta è registrata da meno di
 *  RENDER_SPINDOWN_MS; oltre, il flag si azzera come quello del contatto. */
static bool hasWakeRecord(RenderServer &server)
{
	if (!server.woken) return false;
	if ((int32_t)(millis() - server.wokenMs) >= (int32_t)RENDER_SPINDOWN_MS)
	{
		server.woken = false;
		return false;
	}
	return true;
}

/** Vero se il server è stato svegliato da meno di RENDER_SPINUP_MS: l'istanza
 *  è ancora in avvio. */
static bool isServerStarting(RenderServer &server)
{
	return hasWakeRecord(server) && millis() - server.wokenMs < RENDER_SPINUP_MS;
}

/** Vero se il server è stato svegliato da almeno RENDER_SPINUP_MS: l'istanza
 *  è su anche se non ha ancora risposto. */
static bool isServerStarted(RenderServer &server)
{
	return hasWakeRecord(server) && millis() - server.wokenMs >= RENDER_SPINUP_MS;
}

/** Registra la sveglia di un server. Una sveglia ancora valida non si riscrive,
 *  così l'avvio si conta sempre dalla prima. */
static void noteServerWake(RenderServer &server, uint32_t sentMs)
{
	if (hasWakeRecord(server)) return;
	server.woken = true;
	server.wokenMs = sentMs;
}

/**
 * Manda una GET a un server render.com e ne abbandona la risposta dopo
 * CINEMA_PREWARM_TIMEOUT_MS. La usa wakeOrPrepare() per la sonda e per la
 * preparazione.
 *
 * Su TLS il fire-and-forget puro non esiste: la richiesta arriva al router di
 * render solo a handshake completo, quindi la connessione va portata su per
 * intero, con il tetto comune TLS_HANDSHAKE_TIMEOUT_S. Quello che si abbandona
 * è la RISPOSTA: con setTimeout() breve la GET ritorna appena scaduta l'attesa
 * degli header, ed end() chiude il socket.
 * Sonda e preparazione non portano segreti, quindi il certificato non si
 * verifica.
 * @param what "sonda" o "preparazione", per il log.
 * @return il codice HTTP; HTTPC_ERROR_READ_TIMEOUT (-11) se la richiesta è
 *         partita senza risposta, un altro negativo se non è partita.
 */
static int prewarmServer(RenderServer &server, const char *what, const char *url)
{
	Net::TlsClient client;
	HTTPClient http;
	http.setTimeout(CINEMA_PREWARM_TIMEOUT_MS);
	if (!Net::beginHttps(http, client, url, false))
	{
		LOG("img", "%s %s: http.begin fallita", server.flow, what);
		return HTTPC_ERROR_CONNECTION_REFUSED;
	}
	const uint32_t t0 = millis();
	const int code = http.GET();
	if (code < 0 && code != HTTPC_ERROR_READ_TIMEOUT) Net::logTlsFailure(server.flow, client, code);
	http.end();
	LOG("img", "%s %s -> %d in %lu ms, heap libero %lu", server.flow, what, code,
		(unsigned long)(millis() - t0), (unsigned long)ESP.getFreeHeap());
	return code;
}

/**
 * Sonda, sveglia e preparazione di un server render.com del free tier, come
 * onRoundStart() dei task di cinema e percorso: gira prima di tutti i run(),
 * così meteo e calendari coprono il tempo della generazione.
 *
 * Il free tier spegne il servizio dopo 15 min senza traffico, lo riavvia alla
 * prima richiesta in circa un minuto e ne perde il file system, cache comprese
 * (render.com/docs/free). Una richiesta abbandonata durante l'avvio sveglia
 * l'istanza ma non arriva all'app, e l'immagine non si prepara: sveglia e
 * download stanno quindi in due cicli diversi, e nessuna attesa HTTP copre lo
 * spin-up.
 *
 *   - server con un contatto recente: niente, il download lo trova su;
 *   - server senza contatto recente: sonda su /health, che a istanza su
 *     risponde in pochi decimi di secondo. Con 200 il server è sveglio e si
 *     prepara subito; con -11 o con un altro codice la richiesta è arrivata a
 *     render, che si avvia, e il download si rinvia (isDownloadDeferred());
 *     un errore prima dell'invio non dice niente del server;
 *   - server svegliato a un ciclo precedente: preparazione, se chi chiama
 *     passa l'URL dell'immagine.
 *
 * La preparazione chiede l'URL vero dell'immagine e ne abbandona la risposta:
 * a istanza su la richiesta arriva all'app, che finisce di generare l'immagine
 * anche dopo la disconnessione, e il download la trova pronta. L'URL
 * dell'immagine non fa da sonda perchè a cache vuota la generazione supera
 * l'attesa della risposta anche a istanza su. Sul percorso la preparazione non
 * costa una chiamata in più alla Routes API: routefinder tiene il calcolo in
 * cache per 60 s, ma un download che arrivasse dopo, con meteo e calendari
 * lenti nello stesso passo, la farebbe pagare due volte: per questo il
 * percorso, che si genera in pochi secondi dentro l'attesa del download, fa
 * solo la sonda e passa imageUrl nullo.
 */
static void wakeOrPrepare(RenderServer &server, const char *imageUrl)
{
	if (isServerAwake(server))
	{
		LOGV("img", "%s: contatto da meno di %lu min, nessuna sonda",
			 server.flow, (unsigned long)(RENDER_SPINDOWN_MS / 60000UL));
		return;
	}
	if (isServerStarting(server)) return;
	if (!isServerStarted(server))
	{
		const uint32_t probeMs = millis();
		const int code = prewarmServer(server, "sonda", server.healthUrl);
		if (code != HTTP_CODE_OK)
		{
			if (code > 0 || code == HTTPC_ERROR_READ_TIMEOUT) noteServerWake(server, probeMs);
			return;
		}
		noteServerContact(server, probeMs);
	}
	if (imageUrl == nullptr) return;
	const uint32_t prepareMs = millis();
	if (isAppResponse(prewarmServer(server, "preparazione", imageUrl))) noteServerContact(server, prepareMs);
}

/**
 * Vero se il download va rinviato al ciclo successivo: il server non ha
 * risposto ed è stato svegliato da meno di RENDER_SPINUP_MS, quindi l'istanza
 * è ancora in avvio. Lo usano runCinemaFetch() e runRouteFetch().
 */
static bool isDownloadDeferred(RenderServer &server)
{
	return !isServerAwake(server) && isServerStarting(server);
}

static void prewarmCinemaServer()
{
	char url[160];
	if (buildCinemaUrl(url, sizeof(url))) wakeOrPrepare(g_cinema_server, url);
}

/** Solo sonda e sveglia: vedi wakeOrPrepare() per il perchè della preparazione assente. */
static void prewarmRouteServer()
{
	wakeOrPrepare(g_route_server, nullptr);
}

/** Riga di log di un download fallito, con la durata e la memoria: è la
 *  diagnostica che separa un cold start lento da una rete giù o da un heap
 *  esaurito. */
static void logDownloadFailure(const char *flow, const char *what, long value, uint32_t t0)
{
	LOG("img", "%s: %s %ld dopo %lu ms, heap libero %lu, blocco max %lu", flow, what, value,
		(unsigned long)(millis() - t0), (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getMaxAllocHeap());
}

/**
 * Scarica un'immagine nel formato di /cinema/arduino nel buffer in RAM di
 * CinemaStore; la usano cinema e percorso, che hanno la stessa misura
 * Layout::CINEMA_*. Cadenza e ritenti sono dello scheduler; qui si scarica e
 * basta, con la radio già connessa.
 *
 * I piani si allocano prima della GET, senza invalidare l'immagine: con
 * l'heap che non li contiene il server non genera un'immagine che non si
 * potrebbe ricevere. Il buffer si apre solo dopo status 200 e Content-Length
 * giusto, quindi un errore prima del corpo lascia valida l'immagine
 * precedente; un corpo interrotto la perde, e il riquadro mostra il wallpaper
 * fino al ritento. Ogni risposta dell'app, anche un errore sotto il 500, conta
 * come contatto con il server: è ciò che evita la sonda al ciclo successivo.
 * Il certificato si verifica quando la richiesta porta il token.
 * @param server server render.com da cui si scarica, per la sonda condizionata.
 * @param token valore dell'header X-Routefinder-Token, nullptr se non serve.
 * @param timeoutMs dello stesso tipo del parametro di HTTPClient::setTimeout(),
 *        così nessuna conversione lungo la catena può troncarlo.
 * @return true se l'immagine è stata scaricata per intero.
 */
static bool downloadImageToStore(RenderServer &server, const char *url, const char *token,
								 uint16_t timeoutMs, CinemaStore::Kind kind)
{
	const char *flow = server.flow;
	LOG("img", "%s fetching %s", flow, url);
	// La sessione Tuya rimasta aperta nella finestra di manutenzione, dove la
	// radio non si spegne mai, occuperebbe un'altra sessione TLS accanto a
	// questa e all'immagine: si chiude qui, il prossimo publish la riapre.
	Tuya::releaseSession();

	// Client esplicito, dichiarato prima di HTTPClient perchè il distruttore di
	// http lo usa: con begin(url) il core ne creerebbe uno interno, senza modo
	// di limitarne l'handshake. I server rispondono con Content-Length anche in
	// HTTP/1.0, quindi il controllo sulla dimensione resta valido.
	Net::TlsClient client;
	HTTPClient http;
	// Attesa della generazione dell'immagine a istanza già su: lo spin-up non si
	// attende mai qui (isDownloadDeferred()). Vale anche come attesa massima
	// senza dati durante il corpo.
	http.setTimeout(timeoutMs);
	const uint32_t t0 = millis();
	if (!CinemaStore::ensureAllocated())
	{
		logDownloadFailure(flow, "buffer non allocabile, byte", (long)Layout::CINEMA_TOTAL_SZ, t0);
		return false;
	}
	if (!Net::beginHttps(http, client, url, token != nullptr))
	{
		LOG("img", "%s: HTTP begin fallita", flow);
		return false;
	}
	if (token != nullptr) http.addHeader("X-Routefinder-Token", token);
	int code = http.GET();
	esp_task_wdt_reset();
	if (isAppResponse(code)) noteServerContact(server, t0);
	if (code != 200)
	{
		logDownloadFailure(flow, "HTTP status", code, t0);
		Net::logTlsFailure(flow, client, code);
		http.end();
		return false;
	}
	int size = http.getSize();
	if (size != (int)Layout::CINEMA_TOTAL_SZ)
	{
		logDownloadFailure(flow, "Content-Length", size, t0);
		http.end();
		return false;
	}
	if (!CinemaStore::beginWrite(kind))
	{
		logDownloadFailure(flow, "buffer non allocabile, byte", (long)Layout::CINEMA_TOTAL_SZ, t0);
		http.end();
		return false;
	}

	// Net::readBodyInto() attende le pause fra i blocchi del corpo e si ferma solo
	// a connessione chiusa, su errore TLS, dopo timeoutMs senza dati o alla
	// scadenza totale del corpo.
	const uint32_t received = Net::readBodyInto(http, Layout::CINEMA_TOTAL_SZ,
		[](const uint8_t *data, size_t length) { return CinemaStore::writeChunk(data, length); });
	if (received != Layout::CINEMA_TOTAL_SZ)
	{
		logDownloadFailure(flow, "corpo interrotto al byte", (long)received, t0);
		http.end();
		CinemaStore::abortWrite();
		return false;
	}
	http.end();

	// L'istante del download decide se l'immagine è ancora mostrabile; i task
	// che scaricano girano solo con l'orologio valido.
	if (!CinemaStore::commitWrite((uint32_t)time(nullptr)))
	{
		LOG("img", "%s: immagine incompleta, scartata", flow);
		return false;
	}
	LOG("img", "%s: download completato in %lu ms, heap libero %lu", flow,
		(unsigned long)(millis() - t0), (unsigned long)ESP.getFreeHeap());
	return true;
}

/**
 * Adattatori fra l'API dei moduli e il vocabolario dello scheduler.
 * Restano nel .ino perche' la tabella nomina anche cinema e percorso, che
 * sono fatti di statici di questo file.
 */
static Scheduler::Outcome runWeatherFetch()
{
	return Weather::runFetch() ? Scheduler::Outcome::OK : Scheduler::Outcome::FAILED;
}

/** Corrente senza previsioni non basta a disegnare il banner: lo scheduler
 *  ritenta invece di attendere la cadenza piena. */
static bool isWeatherIncomplete() { return !Weather::datiCompleti(); }

static Scheduler::Outcome runGoogleCalendarFetch()
{
	return Calendar::Google::runFetch() ? Scheduler::Outcome::OK : Scheduler::Outcome::FAILED;
}

static Scheduler::Outcome runOutlookCalendarFetch()
{
	return Calendar::Outlook::runFetch() ? Scheduler::Outcome::OK : Scheduler::Outcome::FAILED;
}

/**
 * Precondizione dei due fetch calendario: senza orologio le query partono da
 * 1970-01-01 e, ordinando per data, riportano i PRIMI eventi del calendario
 * invece dei prossimi. Una risposta cosi' e' HTTP 200, quindi lo scheduler la
 * registrerebbe come successo e chiuderebbe lo slot per la cadenza piena.
 * Meglio non partire: il task resta sospeso e diventa dovuto da se' appena
 * l'ora e' vera.
 */
static bool isClockValidForCalendars() { return Clock::valido(); }

/**
 * Precondizioni sulle credenziali di Env.h: un produttore con i valori del
 * template resta sospeso invece di spendere un handshake per un rifiuto certo
 * a ogni slot, e non accende la radio per sè. Gli altri proseguono come sempre.
 */
static bool weatherReady() { return Weather::isConfigured(); }
static bool googleReady() { return isClockValidForCalendars() && Calendar::Google::isConfigured(); }
static bool outlookReady() { return isClockValidForCalendars() && Calendar::Outlook::isConfigured(); }

/**
 * Precondizione dell'ultimo download del cinema della sera (task cinefine): in
 * automatico, con l'orologio valido, fuori dalla fascia percorso e senza un
 * cinema scaricato dopo la fine della fascia cinema, dall'ultimo ciclo della
 * fascia, quello dopo il quale il prossimo ciclo parte alla fine o oltre, fino a
 * una cadenza cinema dopo la fine. Il passaggio a vero nell'ultimo ciclo apre lo
 * slot: lì prewarmCinemaServer() sveglia render.com, che dopo mezz'ora senza
 * richieste dorme, e runCinemaFetch() rinvia, così al primo ciclo dopo la fine
 * il server è su e il download parte subito. Dopo quel download resta falsa fino
 * all'ultimo ciclo della fascia del giorno dopo.
 * Usato anche da runCinemaFetch() e da wallpaperCarousel(), per cui vera vuol
 * dire ultimo download della sera ancora in sospeso.
 */
static bool cinemaFinalReady()
{
	if (!Clock::valido() || Routefinder::activeSource() != Routefinder::Source::Auto ||
		Routefinder::scheduledImage() == Routefinder::ShownImage::Route)
		return false;
	const Routefinder::Settings &s = Routefinder::get();
	const uint32_t endEpoch =
		Routefinder::cinemaWindowStartEpoch() + (uint32_t)(s.cinemaEndMin - s.cinemaStartMin) * 60U;
	const uint32_t now = (uint32_t)time(nullptr);
	const uint32_t nextCycle = now + (Scheduler::msUntilNextCycle() + 999U) / 1000U;
	return nextCycle >= endEpoch && now < endEpoch + Timings::get().cinemaMin * 60U &&
		   CinemaStore::downloadedAt() < endEpoch;
}

static Scheduler::Outcome runCinemaFetch()
{
	// Ultimo ciclo della fascia con l'ultimo download in sospeso: niente download,
	// che parte al primo ciclo dopo la fine, ma il server deve essere su fino ad
	// allora. onRoundStart() lo ha già svegliato se dormiva; un contatto che
	// scadrebbe prima del ciclo dopo, con un ciclo di margine, non basta e il
	// server si sonda di nuovo.
	if (cinemaFinalReady() && Routefinder::scheduledImage() == Routefinder::ShownImage::Cinema)
	{
		if (isServerAwake(g_cinema_server) &&
			millis() - g_cinema_server.lastContactMs >= RENDER_SPINDOWN_MS - 2UL * CYCLE_S * 1000UL)
		{
			g_cinema_server.contacted = false;
			prewarmCinemaServer();
		}
		return Scheduler::Outcome::DEFERRED;
	}
	if (isDownloadDeferred(g_cinema_server)) return Scheduler::Outcome::DEFERRED;
	char url[160];
	if (!buildCinemaUrl(url, sizeof(url))) return Scheduler::Outcome::FAILED;
	return downloadImageToStore(g_cinema_server, url, nullptr, CINEMA_HTTP_TIMEOUT_MS, CinemaStore::Kind::Cinema)
		? Scheduler::Outcome::OK : Scheduler::Outcome::FAILED;
}

/**
 * Il cinema si scarica solo quando è l'immagine programmata del riquadro, cioè
 * nella sua fascia o durante una sua forzatura, e con l'orologio valido, perchè
 * l'istante del download ne decide la validità. Il passaggio a vero apre uno
 * slot nuovo nello scheduler, quindi il primo download parte al primo ciclo
 * della fascia. L'ultimo download della sera è del task cinefine
 * (cinemaFinalReady()).
 */
static bool cinemaReady()
{
	return Routefinder::scheduledImage() == Routefinder::ShownImage::Cinema && Clock::valido();
}

static Scheduler::Outcome runRouteFetch()
{
	if (isDownloadDeferred(g_route_server)) return Scheduler::Outcome::DEFERRED;
	char url[256];
	if (!buildRouteUrl(url, sizeof(url))) return Scheduler::Outcome::FAILED;
	return downloadImageToStore(g_route_server, url, ROUTEFINDER_TOKEN, ROUTE_HTTP_TIMEOUT_MS, CinemaStore::Kind::Route)
		? Scheduler::Outcome::OK : Scheduler::Outcome::FAILED;
}

/**
 * Il percorso si scarica solo quando è l'immagine programmata, cioè nella
 * fascia percorso o durante una sua forzatura di un'ora: routefinder non riceve
 * mai richieste fuori da lì. Servono poi l'orologio, perchè l'istante del
 * download decide se l'immagine è ancora mostrabile, e arrivo e token configurati.
 */
static bool routeReady()
{
	return Routefinder::scheduledImage() == Routefinder::ShownImage::Route && Clock::valido() &&
		   Routefinder::hasDestination() && Net::isCredentialSet(ROUTEFINDER_TOKEN);
}

/** Contenuto del buffer in RAM nel vocabolario di Routefinder. */
static Routefinder::ShownImage storedImage()
{
	if (!CinemaStore::isValid()) return Routefinder::ShownImage::Wallpaper;
	return CinemaStore::kind() == CinemaStore::Kind::Route ? Routefinder::ShownImage::Route
														   : Routefinder::ShownImage::Cinema;
}

static Scheduler::Outcome runTuyaPublish()
{
	return Tuya::runPublish() ? Scheduler::Outcome::OK : Scheduler::Outcome::FAILED;
}

/** Senza credenziali, senza un campione del sensore o senza orologio non c'e'
 *  niente da pubblicare: il task resta sospeso, non accende la radio e non
 *  brucia il suo unico tentativo per cadenza. */
static bool tuyaReady() { return Tuya::readyToPublish(); }

/**
 * Tutti i flussi di rete del dispositivo. L'ordine delle righe è l'ordine di
 * esecuzione dentro il passo di rete del ciclo, che viene dopo il sensore e
 * prima del frame, e non è arbitrario:
 *
 *   - percorso e cinema dopo meteo e calendari: i loro onRoundStart()
 *     (wakeOrPrepare()) mandano all'inizio del passo la sonda o, per il
 *     cinema, la preparazione dell'immagine, e il tempo di rete degli altri
 *     copre la generazione lato server. Con il server ancora in avvio il download si
 *     rinvia al ciclo dopo (Outcome::DEFERRED), quindi lo spin-up di
 *     render.com non si attende mai dentro il passo. Non girano mai nello
 *     stesso ciclo, perchè le loro fasce non si sovrappongono e l'ultimo
 *     download del cinema dopo la sua fascia parte solo fuori da tutte e due;
 *   - cinefine è l'ultimo download del cinema della sera, su una riga propria
 *     perchè il suo slot si apre nell'ultimo ciclo della fascia, dove sveglia
 *     soltanto il server, e scarica al primo ciclo dopo la fine; cinema e
 *     cinefine condividono server, download e buffer;
 *   - la telemetria Tuya per ultima: la sua sessione TLS resta aperta fino allo
 *     spegnimento della radio, e aperta prima del download occuperebbe l'heap
 *     accanto all'immagine in RAM e alla sessione del download.
 *
 * Le cadenze sono multipli del ciclo (Timings.h, campo `step`): meteo e
 * calendari a 10 minuti cadono un ciclo sì e uno no, Tuya e percorso a ogni
 * ciclo, il cinema ogni 30 minuti e cinefine una volta al giorno. Nessun task
 * chiede ridisegni: il frame si disegna a ogni ciclo della fascia WiFi e legge
 * da sè i dati, badge di Tuya compreso.
 *
 * Tuya è l'unico task con maxAttempts a 0, cioè un tentativo per slot comunque
 * vada: i suoi modi di fallimento sono permanenti sulla scala dei minuti
 * (credenziali, region, device model) e ogni ritento costerebbe un altro
 * handshake TLS senza cambiare l'esito.
 */
static Scheduler::Task TASK_TABLE[] = {
	{"meteo", &Timings::Valori::owmMin, FETCH_MAX_TENTATIVI,
	 runWeatherFetch, weatherReady, isWeatherIncomplete, nullptr},

	{"google", &Timings::Valori::googleMin, FETCH_MAX_TENTATIVI,
	 runGoogleCalendarFetch, googleReady, nullptr, nullptr},

	{"outlook", &Timings::Valori::outlookMin, FETCH_MAX_TENTATIVI,
	 runOutlookCalendarFetch, outlookReady, nullptr, nullptr},

	{"route", &Timings::Valori::routeMin, FETCH_MAX_TENTATIVI,
	 runRouteFetch, routeReady, nullptr, prewarmRouteServer},

	{"cinema", &Timings::Valori::cinemaMin, FETCH_MAX_TENTATIVI,
	 runCinemaFetch, cinemaReady, nullptr, prewarmCinemaServer},

	{"cinefine", &Timings::Valori::cinemaMin, FETCH_MAX_TENTATIVI,
	 runCinemaFetch, cinemaFinalReady, nullptr, prewarmCinemaServer},

	{"tuya", &Timings::Valori::tuyaMin, 0,
	 runTuyaPublish, tuyaReady, nullptr, nullptr},
};

static constexpr uint8_t TASK_COUNT = sizeof(TASK_TABLE) / sizeof(TASK_TABLE[0]);

/**
 * Carosello del riquadro fuori dalle fasce: a ogni frame mostra la successiva
 * delle immagini disponibili, nell'ordine della lista, e riparte dalla prima
 * disponibile quando cambia l'insieme delle disponibili, così un'immagine appena
 * arrivata in testa alla lista si vede subito. Con una sola immagine disponibile
 * è il wallpaper fisso. Oggi le immagini sono il cinema di stasera, dopo
 * l'ultimo download della sera e finchè vale, cioè fino a mezzanotte, che la
 * fascia WiFi non supera, e il wallpaper caricato nella partizione o, senza, quello
 * predefinito del firmware (img_great_wave_desc). Per aggiungere un'immagine
 * basta una riga nella lista, con nullptr quando non è disponibile; deve avere
 * del rosso diverso dalle altre, perchè due immagini con lo stesso rosso si
 * scambierebbero con il partial B/N, che toglie male l'inchiostro.
 * Sceglie una volta per frame, al cambio di Scheduler::currentCycle(), che il
 * frame non fa avanzare, e fino al ciclo dopo restituisce la stessa immagine:
 * GxEPDFrame::render() può chiamare drawTestBackground() per due passate dello
 * stesso frame, e fra le due un confine di minuto cambierebbe le disponibili.
 * Usato da drawTestBackground().
 */
static const GxEPDImage::Descriptor &wallpaperCarousel()
{
	static GxEPDImage::Descriptor cinema = {
		GxEPDImage::FORMAT_BWR_1BPP, Layout::CINEMA_W, Layout::CINEMA_H, nullptr, nullptr, nullptr,
	};
	static const GxEPDImage::Descriptor *current = &img_great_wave_desc;
	static uint32_t frameCycle = 0;
	static uint32_t lastMask = 0;
	static uint8_t index = 0;
	if (Scheduler::currentCycle() == frameCycle) return *current;
	frameCycle = Scheduler::currentCycle();

	cinema.data0 = CinemaStore::plane(0);
	cinema.data1 = CinemaStore::plane(1);
	// Cinema di stasera: in automatico, fuori dalle fasce e dopo l'ultimo download della sera.
	const bool eveningCinema = storedImage() == Routefinder::ShownImage::Cinema &&
		Routefinder::activeSource() == Routefinder::Source::Auto &&
		Routefinder::scheduledImage() == Routefinder::ShownImage::Wallpaper &&
		Routefinder::isCinemaFresh(CinemaStore::downloadedAt(), CinemaStore::downloadedMs()) && !cinemaFinalReady();
	const GxEPDImage::Descriptor *wallpaper = WallpaperStore::image();
	const GxEPDImage::Descriptor *const images[] = {
		eveningCinema ? &cinema : nullptr,               // cinema di stasera
		wallpaper ? wallpaper : &img_great_wave_desc,    // wallpaper caricato o predefinito, sempre disponibile
	};
	constexpr uint8_t COUNT = sizeof(images) / sizeof(images[0]);
	static_assert(COUNT <= 32, "wallpaperCarousel: la maschera delle immagini disponibili è a 32 bit");

	uint32_t mask = 0;
	for (uint8_t i = 0; i < COUNT; ++i)
		if (images[i]) mask |= 1UL << i;
	const uint8_t from = mask == lastMask ? (uint8_t)(index + 1) : 0;
	lastMask = mask;
	for (uint8_t k = 0; k < COUNT; ++k)
	{
		const uint8_t i = (uint8_t)((from + k) % COUNT);
		if (images[i])
		{
			index = i;
			current = images[i];
			break;
		}
	}
	return *current;
}

/**
 * Disegna, dentro il loop paged di Weather::renderFrame(), le sole righe del
 * riquadro che cadono nella pagina corrente: il percorso o il cinema in RAM
 * quando sono l'immagine programmata e ancora valida, altrimenti l'immagine di
 * wallpaperCarousel(). La scelta fra le due si rifà alla prima pagina di ogni
 * passata e vale per le altre, quindi un cambio di fascia, di forzatura o di
 * validità compare al frame successivo e non divide mai il riquadro fra due
 * immagini.
 * Le righe si tagliano all'altezza CINEMA_H, e il descrittore ridotto punta
 * agli stessi dati, senza copie. Il riquadro è il primo elemento della pagina,
 * che parte bianca, quindi si dipinge solo l'inchiostro.
 * Usato da Weather::detail::drawPage().
 */
void drawTestBackground(bool firstPageOfPass)
{
	static Routefinder::ShownImage shown = Routefinder::ShownImage::Wallpaper;
	if (firstPageOfPass)
		shown = Routefinder::shownImage(storedImage(), CinemaStore::downloadedAt(), CinemaStore::downloadedMs());
	GxEPDImage::Descriptor downloaded = {
		GxEPDImage::FORMAT_BWR_1BPP, Layout::CINEMA_W, Layout::CINEMA_H,
		CinemaStore::plane(0), CinemaStore::plane(1), nullptr,
	};
	const GxEPDImage::Descriptor &image =
		shown != Routefinder::ShownImage::Wallpaper ? downloaded : wallpaperCarousel();
	int16_t top = Layout::CINEMA_Y;
	int16_t height = (int16_t)(image.height < Layout::CINEMA_H ? image.height : Layout::CINEMA_H);
	if (!Graphics::clipToPage(top, height)) return;

	const uint32_t skippedBytes = (uint32_t)(top - Layout::CINEMA_Y) * ((image.width + 7) / 8);
	const GxEPDImage::Descriptor rows = {
		image.format, image.width, (uint16_t)height,
		image.data0 + skippedBytes,
		image.data1 ? image.data1 + skippedBytes : nullptr,
		image.data2 ? image.data2 + skippedBytes : nullptr,
	};
	GxEPDImage::showImage(display, rows, Layout::CINEMA_X, top, GxEPDImage::Paint::InkOnly);
}

/** Canale e BSSID dell'ultima connessione riuscita. Stanno in RAM, che il
 *  light sleep conserva; un riavvio li azzera e la prima connessione scandisce. */
static bool g_wifi_ap_known = false;
static int32_t g_wifi_channel = 0;
static uint8_t g_wifi_bssid[6] = {};

/** Attende WL_CONNECTED fino a deadlineMs, con il passo di polling comune. */
static bool waitWifiConnected(uint32_t t0, uint32_t deadlineMs)
{
	while (WiFi.status() != WL_CONNECTED && (millis() - t0) < deadlineMs)
	{
		esp_task_wdt_reset();
		delay(WIFI_ATTESA_POLL_MS);
	}
	return WiFi.status() == WL_CONNECTED;
}

/**
 * Accende il WiFi in modalita' STA e attende la connessione fino a
 * WIFI_CONNECT_TIMEOUT_MS.
 * La radio resta accesa solo per la finestra di fetch: viene spenta
 * da wifiOff() subito dopo.
 *
 * Dal secondo giro prova prima sul canale e sul BSSID dell'ultima connessione,
 * che saltano la scansione dei canali: senza, il core li prova a partire dal
 * primo finchè trova la rete. Se il router ha cambiato canale il tentativo
 * veloce scade dopo WIFI_FAST_CONNECT_TIMEOUT_MS e si ripiega sulla connessione
 * normale nel tempo che resta.
 *
 * A connessione riuscita sincronizza l'orologio con Clock::sincronizza(), che al
 * primo boot puo' aggiungere fino a TIME_SYNC_TIMEOUT_MS di attesa, e poi lo
 * risincronizza ogni ora con Clock::resyncIfStale(), che non blocca.
 * @return true se connesso entro il timeout.
 */
/**
 * Porta la CPU a NETWORK_CPU_MHZ per il passo di rete. Sopra 80 MHz l'APB resta
 * a 80, quindi UART, SPI, I2C e millis() non cambiano; un chip certificato solo
 * per 160 MHz rifiuta 240 e ripiega lì, e il ripiego si logga una volta.
 */
static void raiseCpuForNetwork()
{
	static bool fallbackLogged = false;
	if (setCpuFrequencyMhz(NETWORK_CPU_MHZ)) return;
	const bool fallback = setCpuFrequencyMhz(160);
	if (fallbackLogged) return;
	fallbackLogged = true;
	if (fallback) LOG("cpu", "%u MHz non accettati: passo di rete a 160 MHz", (unsigned)NETWORK_CPU_MHZ);
	else LOG("cpu", "frequenza del passo di rete non impostabile, resta %lu MHz", (unsigned long)getCpuFrequencyMhz());
}

/** Riporta la CPU alla frequenza della configurazione della board, prima di dormire. */
static void restoreCpuAfterNetwork()
{
	setCpuFrequencyMhz(F_CPU / 1000000UL);
}

static bool wifiOn()
{
	raiseCpuForNetwork();
	WiFi.mode(WIFI_STA);
	const uint32_t t0 = millis();
	bool connected = false;
	if (g_wifi_ap_known)
	{
		WiFi.begin(WIFI_SSID, WIFI_PASSWORD, g_wifi_channel, g_wifi_bssid);
		connected = waitWifiConnected(t0, WIFI_FAST_CONNECT_TIMEOUT_MS);
		if (!connected)
		{
			LOG("WiFi", "connessione veloce sul canale %ld fallita: scansione completa", (long)g_wifi_channel);
			g_wifi_ap_known = false;
			WiFi.disconnect(false, false);
		}
	}
	if (!connected)
	{
		WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
		connected = waitWifiConnected(t0, WIFI_CONNECT_TIMEOUT_MS);
	}
	if (connected)
	{
		g_wifi_channel = WiFi.channel();
		const uint8_t* bssid = WiFi.BSSID();
		if (bssid != nullptr)
		{
			memcpy(g_wifi_bssid, bssid, sizeof(g_wifi_bssid));
			g_wifi_ap_known = true;
		}
		LOG("WiFi", "connected in %lu ms, canale %ld, IP=%s",
			(unsigned long)(millis() - t0), (long)g_wifi_channel, WiFi.localIP().toString().c_str());
		/**
		 * Orologio sincronizzato nello stesso punto in cui la radio diventa
		 * disponibile: tutti i fetch del ramo normale stanno dentro questo
		 * if (wifiOn()), quindi da qui in avanti vedono l'ora vera. Bloccante,
		 * perche' qui si puo' attendere: nella finestra di manutenzione, dove
		 * non si puo', ci pensa Maintenance con la forma non bloccante.
		 */
		Clock::sincronizza();
		Clock::resyncIfStale();
		return true;
	}
	LOG("WiFi", "connection timeout");
	return false;
}

/**
 * Spegne completamente il WiFi (disconnect + WIFI_OFF) per minimizzare il
 * consumo fra un fetch e l'altro: ~120 mA attivo vs ~30 mA a radio spenta, e
 * riporta la CPU alla frequenza della board. Gira anche dopo una connessione
 * fallita e dalla guardia di Scheduler::sleepUntilNextEvent().
 *
 * disconnect(true, false) [wifioff=true, eraseap=false]: spegne la radio ma
 * non cancella la configurazione salvata. Da sola quella configurazione non
 * evita la scansione, perchè WiFi.begin(ssid, pass) senza canale fa scandire
 * i canali al core: il salto della scansione lo fa wifiOn() con canale e BSSID
 * memorizzati. Le credenziali in NVS non vanno comunque cancellate: ad ogni
 * begin() vengono ripassate dai #define di Env.h.
 */
static void wifiOff()
{
	WiFi.disconnect(true, false);
	WiFi.mode(WIFI_OFF);

	// La connessione Tuya resta aperta dopo il publish e si rilascia solo a
	// radio spenta: con la radio su la chiusura farebbe segnare offline il device.
	Tuya::releaseSession();
	restoreCpuAfterNetwork();
}

/** Motivo dell'ultimo riavvio in parole, per il log del boot. */
static const char *resetReasonText(esp_reset_reason_t reason)
{
	switch (reason)
	{
	case ESP_RST_POWERON:   return "accensione";
	case ESP_RST_EXT:       return "pin di reset";
	case ESP_RST_SW:        return "riavvio software";
	case ESP_RST_PANIC:     return "panic";
	case ESP_RST_INT_WDT:   return "watchdog degli interrupt";
	case ESP_RST_TASK_WDT:  return "watchdog del loop";
	case ESP_RST_WDT:       return "altro watchdog";
	case ESP_RST_DEEPSLEEP: return "risveglio da deep sleep";
	case ESP_RST_BROWNOUT:  return "brownout";
	default:                return "altro";
	}
}

/**
 * Task watchdog sul loop, che il core lascia spento: un blocco senza limite
 * congelerebbe il dispositivo fino a un power cycle. Il timeout è unico per
 * tutto il watchdog, quindi sale da 5 s a LOOP_WDT_TIMEOUT_MS anche per l'idle
 * del core 0, che resta sorvegliato; allo scatto il panic scrive il coredump e
 * riavvia. Il light sleep non va escluso: l'idle del core 0 è sorvegliato già
 * oggi e il dispositivo dorme cicli interi senza che il watchdog scatti.
 */
static void startLoopWatchdog()
{
	const esp_task_wdt_config_t config = { LOOP_WDT_TIMEOUT_MS, 1U << 0, true };
	if (esp_task_wdt_reconfigure(&config) != ESP_OK || esp_task_wdt_add(nullptr) != ESP_OK)
		LOG("boot", "watchdog del loop non attivato");
}

void setup()
{
	Serial.begin(115200);
	delay(1000);
	LOG("boot", "motivo del riavvio: %s", resetReasonText(esp_reset_reason()));
	startLoopWatchdog();

	// Prima di ogni modulo: le cadenze salvate in NVS vanno lette e portate
	// dentro i limiti prima che qualcuno le usi.
	Timings::begin();
	// Dopo Timings: le fasce di percorso e cinema si validano contro la fascia WiFi.
	Routefinder::begin();
	/**
	 * Buffer in RAM di percorso e cinema, allocato prima di tutto il resto,
	 * quando l'heap ha ancora i blocchi contigui più grandi. Un fallimento qui
	 * non è definitivo: si ritenta prima di ogni download.
	 */
	CinemaStore::begin(Layout::CINEMA_PLANE_SZ);
	initDisplay();
	/**
	 * TZ Europe/Rome con DST automatico: va fatto PRIMA di qualsiasi
	 * modulo che formatti orari locali (Weather/Calendar usano localtime_r).
	 */
	Clock::begin();
	Weather::begin();
	Calendar::Outlook::begin();
	Calendar::Google::begin();
	/**
	 * Sensore ambientale via I2C, scelto in Indoor.h: BME680 (Bosch BSEC2 in
	 * ULP, sample ogni 5 min), BME280 o BMP280 (forced mode, letti a ogni ciclo).
	 * Col BME680 lo stato del calibratore, se presente in NonVolatileStorage,
	 * viene ripristinato qui dentro.
	 */
	Indoor::begin();
	/**
	 * Telemetria Tuya: compone topic e client id dal DeviceID di Env.h e resta
	 * disattivata se le credenziali non ci sono. Nessuna rete qui dentro.
	 */
	Tuya::begin();
	// Wallpaper nella partizione in flash, a schermo già dal primo frame.
	WallpaperStore::begin();
	LOG("BT", "memoria del controller Bluetooth rilasciata: %s", btMemReleased(BT_MODE_BTDM) ? "si" : "NO");
	/**
	 * Apre la finestra di manutenzione sulla rete di casa in sola STA, e accende
	 * l'access point di emergenza solo se la STA non sale entro
	 * MAINT_STA_TIMEOUT_S. Alla scadenza loop() chiama Maintenance::chiudi(), che
	 * consegna la radio spenta allo scheduler e il ciclo passa al light sleep.
	 *
	 * Di notte la radio non si accende: con l'ora già valida, cioè dopo un
	 * riavvio software (OTA, crash, watchdog) perchè il timer RTC la conserva,
	 * la finestra non si apre. Dopo un'interruzione di alimentazione l'ora non
	 * è nota, e solo la rete può dirla: la finestra si apre come sempre.
	 */
	if (Clock::valido() && !Scheduler::isInsideRadioHours())
		LOG("MAINT", "fuori dalla fascia WiFi con l'ora valida: finestra di manutenzione non aperta");
	else
		Maintenance::begin();

	Scheduler::Hooks hooks;
	hooks.radioOn = wifiOn;
	hooks.radioOff = wifiOff;
	hooks.sensorActive = Indoor::attivo;
	hooks.pollSensor = Indoor::poll;
#ifdef INDOOR_SENSOR_BME680
	// BSEC ha una scadenza propria, che diventa l'orologio del ciclo. Il
	// BME280 e il BMP280 non ne hanno: senza questo hook il ciclo è interno e
	// la notte libera.
	hooks.msUntilSensorPoll = Indoor::msUntilNextPoll;
#endif
	hooks.drawFrame = Weather::render;
	Scheduler::begin(TASK_TABLE, TASK_COUNT, hooks);
}

/**
 * Ciclo principale a due rami.
 *
 * Durante la finestra di manutenzione la radio è della finestra, in STA o in
 * AP_STA: il web server processa gli upload e lo scheduler, a STA connessa e
 * ora assestata, esegue i task dovuti e disegna il primo frame.
 * Niente light sleep qui, altrimenti il WebServer non risponderebbe.
 *
 * Scaduta la finestra, Maintenance::chiudi() spegne AP e WiFi e il ciclo torna al
 * comportamento energetico ordinario: a ogni ciclo del sensore la STA si accende
 * solo per i fetch dovuti e si spegne subito dopo, poi il frame, poi il light
 * sleep fino alla scadenza esatta del sensore. Di notte solo il sensore col
 * BME680, nessun risveglio col BME280.
 */
void loop()
{
	esp_task_wdt_reset();
	if (Maintenance::finestraAperta())
	{
		Maintenance::servi();
		/**
		 * La radio e' della finestra OTA, in AP_STA: lo scheduler esegue i task
		 * dovuti quando la STA e' su, senza accenderla ne' spegnerla (wifiOff()
		 * butterebbe giu' anche l'AP). Nessun light sleep finche' la finestra
		 * e' aperta, altrimenti il web server non risponderebbe.
		 *
		 * Mentre qualcuno usa le pagine lo scheduler aspetta: un fetch o un
		 * refresh lascerebbero il web server muto per decine di secondi. Il
		 * sensore no: costa ~50 ms col BME680 (~10 ms col BME280), e BSEC perde
		 * l'accuratezza se il poll ritarda oltre il 6,25% del suo periodo.
		 */
		if (!Maintenance::clientAttivo())
			Scheduler::runRound(Scheduler::RadioMode::MANAGED_BY_MAINTENANCE);
		else
			Scheduler::serviceSensor();
		delay(MAINTENANCE_LOOP_DELAY_MS);
		return;
	}

	// Finestra chiusa: consegna la radio spenta allo scheduler (idempotente).
	Maintenance::chiudi();

	Scheduler::runRound(Scheduler::RadioMode::MANAGED_BY_SCHEDULER);

	/**
	 * Pannello a riposo prima del light sleep dell'MCU. Senza un riferimento
	 * del refresh differenziale è il deep sleep: porta il controller da
	 * standby a 1-5 uA, ed è quasi gratis perchè il refresh pieno chiude con
	 * 0x22 = 0xF7, che ha già disabilitato analog e clock, quindi il
	 * _PowerOff() interno a hibernate() è un no-op e resta solo il comando di
	 * deep sleep. Con un riferimento valido il controller resta invece in
	 * Sleep (25-40 uA) e conserva le due RAM, che il frame successivo usa per
	 * il partial. Idempotente: dopo il primo deep sleep, nei giri senza
	 * ridisegno la chiamata non manda niente al controller.
	 *
	 * Al risveglio dal deep sleep non serve fare niente da qui: alla prima
	 * scrittura il driver esegue reset hardware, SWRESET e init, e ripulisce i
	 * due piani perchè il deep sleep NON ritiene la RAM del controller. Sono
	 * ~60 ms sul primo frame utile; ogni frame pieno riparte comunque da reset
	 * e init, anche se il controller non dormiva.
	 *
	 * Sta solo in questo ramo: nella finestra OTA il loop gira ogni ~10 ms e
	 * il pannello verrebbe addormentato e risvegliato in continuazione.
	 */
	display.hibernate();

	// Margini di memoria misurati, nei soli giri che hanno lavorato: sono la
	// verifica sul campo delle stime sul picco di heap e sullo stack del loop.
	if (Scheduler::ranTasksThisRound())
		LOGV("mem", "heap min %lu, blocco max %lu, stack loop residuo %lu",
			 (unsigned long)ESP.getMinFreeHeap(), (unsigned long)ESP.getMaxAllocHeap(),
			 (unsigned long)uxTaskGetStackHighWaterMark(nullptr));

	Scheduler::sleepUntilNextEvent();
}
