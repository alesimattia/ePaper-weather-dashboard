#ifndef INDOOR_H
#define INDOOR_H

/**
 * Sensore ambientale montato: è l'unica riga da cambiare per passare a un
 * altro, col nome di uno dei file Sensor_<modello>.h nella root dello sketch.
 *
 *   BME680  Bosch, con la libreria BSEC2 in ULP: T e RH heat-compensated,
 *           pressione e IAQ con accuratezza.
 *   BME280  Bosch, con la libreria Adafruit in forced mode: T, RH e pressione.
 *   BMP280  Bosch, con la libreria Adafruit in forced mode: T e pressione.
 *           Chip ID 0x58, spesso venduto come BME280.
 *   HS3003  Renesas, sull'Arduino Modulino Thermo fino alla V0.4, con la
 *           libreria HS300x: T e RH.
 *
 * Il nome diventa l'#include di Sensor_<modello>.h, e solo quel file include
 * la libreria del suo sensore: arduino-cli scopre le librerie dagli #include
 * che vede il preprocessore, quindi si compila e si collega solo quella. Un
 * nome senza il suo file ferma la build con "Sensor_<nome>.h: No such file".
 */
#ifndef INDOOR_SENSOR
#define INDOOR_SENSOR BME680
#endif

/** Da INDOOR_SENSOR al nome del file. Il passaggio da INDOOR_HEADER a
 *  INDOOR_HEADER_OF espande INDOOR_SENSOR prima di concatenarlo. */
#define INDOOR_STRINGIFY(x)      #x
#define INDOOR_HEADER_OF(sensor) INDOOR_STRINGIFY(Sensor_##sensor.h)
#define INDOOR_HEADER(sensor)    INDOOR_HEADER_OF(sensor)

#include <Arduino.h>
#include <Wire.h>
#include <driver/gpio.h>
#include "Timings.h"
#include "Log.h"

/**
 * Modulo header-only del sensore ambientale interno (I2C). Qui sta la parte
 * comune a ogni sensore: bus, campione, controllo dei valori, scadenza e valori
 * mostrati. Quello che cambia da un sensore all'altro sta nel suo
 * Sensor_<modello>.h, incluso più sotto.
 *
 * Col BME680 la scadenza di BSEC è l'orologio del ciclo, anche di notte. Gli
 * altri sensori non hanno una scadenza propria: lo scheduler tiene il ciclo
 * interno e chiama poll() all'inizio di ogni ciclo dentro la fascia WiFi, mai
 * di notte.
 *
 * In ogni caso poll() è il primo passo del ciclo, e il frame legge poi
 * da sè il campione, solo dentro la fascia WiFi.
 */

/** Pin del bus I2C, uguali per ogni sensore. */
#define INDOOR_SDA_PIN    17
#define INDOOR_SCL_PIN    21

/** Clock dell'I2C. Il limite reale non è quello dei datasheet ma quello del
 *  cablaggio (pull-up e capacità dei fili): il valore va preso dal clock
 *  massimo affidabile che I2C_DEBUG misura sul bus, uno scalino sotto se il
 *  margine è stretto. A 400 kHz la lettura di un campione scende da circa 3 ms
 *  a meno di 1 ms. Wire non accetta valori oltre 1 MHz. */
#define INDOOR_I2C_CLOCK_HZ 400000UL

/**
 * Diagnosi del bus I2C al boot, da accendere durante il bring-up del sensore.
 * A 1 begin() sonda l'indirizzo del sensore e, coi sensori Bosch, anche l'altro
 * che ammettono (0x76 e 0x77), ne verifica il chip ID e misura il clock massimo
 * a cui il blocco di calibrazione si rilegge identico, poi avvia il sensore su
 * indirizzo e clock trovati, loggando quali costanti correggere. Un sensore non
 * Bosch si controlla solo per presenza. Costa ~100 ms una volta sola; se il
 * sensore non c'è il modulo resta un no-op come senza flag.
 * A 0 begin() usa INDOOR_I2C_ADDR e INDOOR_I2C_CLOCK_HZ così come sono: va
 * riportato a 0 dopo aver fissato le due costanti.
 */
#ifndef I2C_DEBUG
#define I2C_DEBUG 0
#endif

namespace Indoor
{
  namespace detail
  {
    /**
     * Lettura grezza di un sensore, riempita da readSensor(). Una grandezza che
     * il sensore non misura resta com'è qui: NAN, o 0 per l'IAQ.
     */
    struct Reading
    {
      float    temperature = NAN;   // °C
      float    humidity    = NAN;   // %RH
      float    pressure    = NAN;   // mBar (= hPa)
      uint16_t iaq         = 0;     // 0-500
      uint8_t  iaqAccuracy = 0;     // 0-3
    };

    /** Chip ID e blocco di calibrazione di un sensore Bosch, per I2C_DEBUG.
     *  Vuoto ({}) per un sensore di un altro produttore. */
    struct BoschId
    {
      uint8_t chipId, calibReg, calibLen;
    };

    /**
     * Sottrazione signed per confronto rollover-safe di millis(), robusta al
     * wrap a 32 bit (~49 giorni).
     */
    inline bool elapsed(uint32_t now, uint32_t last, uint32_t interval)
    {
      return (int32_t)(now - last) >= (int32_t)interval;
    }

    /**
     * Arrotonda una grandezza del sensore al valore intero da memorizzare,
     * scartando il NaN: lroundf() su NaN ha comportamento indefinito e
     * produrrebbe un valore arbitrario dentro un campo che non può più
     * segnalare l'errore.
     */
    inline uint32_t toRounded(float signal)
    {
      if (isnan(signal) || signal <= 0.0f) return 0;
      return (uint32_t)lroundf(signal);
    }
  } // namespace detail
}

/**
 * Il sensore scelto. Ogni Sensor_<modello>.h include la sua libreria e
 * definisce:
 *   INDOOR_TAG, INDOOR_I2C_ADDR            tag di log e indirizzo I2C
 *   HAS_HUMIDITY, HAS_PRESSURE, HAS_IAQ    grandezze misurate oltre a T
 *   NEXT_POLL                              millisecondi alla prossima
 *                                          interrogazione, nullptr se il
 *                                          sensore non ha una scadenza propria
 *   detail::BOSCH_ID                       vedi BoschId
 *   detail::startSensor(addr)              avvio, a bus già aperto
 *   detail::readSensor(Reading&)           una lettura, false se è da scartare
 *   detail::sampleAccepted(const Reading&) dopo ogni campione accettato
 * La misura la innesca solo poll(), qui sotto; come si misura (richiesta,
 * attesa, lettura) sta tutto nella readSensor() del sensore.
 * Per un sensore nuovo basta aggiungere il suo file.
 */
#include INDOOR_HEADER(INDOOR_SENSOR)

namespace Indoor
{
  /**
   * Ultimo campione del sensore.
   * Finchè non è arrivato il primo, valid=false e tutti i campi a zero. Col
   * BME680 il ripristino dello stato da NVS non anticipa il primo campione:
   * evita il warm-up dell'accuratezza IAQ.
   *
   * I tipi seguono il dato: il decimale è significativo solo per la
   * temperatura, mentre umidità, pressione e IAQ stanno nel tipo intero più
   * piccolo che ne contiene il range. I campi ci sono con ogni sensore, e
   * quelli che non misura valgono 0: cosa misura lo dicono HAS_HUMIDITY,
   * HAS_PRESSURE e HAS_IAQ.
   */
  struct Sample
  {
    bool     valid;
    float    temperature;   // °C (col BME680 heat compensated)
    uint8_t  humidity;      // %RH (col BME680 heat compensated), arrotondata
    uint16_t pressure;      // mBar (= hPa), arrotondati
    uint16_t iaq;           // 0-500
    uint8_t  iaqAccuracy;   // 0 (stabilizing) -> 3 (calibrated)
    uint32_t lastUpdateMs;  // millis() del sample corrente
  };

  // -------------------------------------------------------------------------
  // Stato e helper interni. Raggruppati in `detail` per non inquinare il
  // namespace pubblico del modulo. Gli `inline` (variabili + funzioni)
  // permettono la definizione nell'header senza violare la ODR (C++17).
  // -------------------------------------------------------------------------
  namespace detail
  {
    inline Sample   current          = {};
    inline bool     sensorOk         = false;

    /**
     * Invalida il campione quando è più vecchio di INDOOR_SAMPLE_MAX_AGE_MS,
     * cioè al secondo campione perso: da lì il riquadro mostra "--" e Tuya
     * smette di pubblicare, invece di esporre un valore vecchio come attuale.
     */
    inline void expireIfStale()
    {
      if (!current.valid || !elapsed(millis(), current.lastUpdateMs, INDOOR_SAMPLE_MAX_AGE_MS))
        return;
      current.valid = false;
      LOG(INDOOR_TAG, "nessun campione da %lu s: dato scaduto",
          (unsigned long)((millis() - current.lastUpdateMs) / 1000UL));
    }

    /**
     * Vero se le grandezze che il sensore misura stanno nel range operativo:
     * -40..85 °C, 0..100 %RH, 300..1100 hPa. Così un valore impossibile, per
     * esempio da un guasto I2C che la libreria non segnala, non arriva nè al
     * display nè a Tuya. Un NaN rende falso ogni confronto, quindi è scartato.
     * -40 °C esatti sono esclusi perchè li dà una lettura di soli zeri
     * dell'HS3003, che non ha un CRC. Usata da poll().
     */
    inline bool inRange(const Reading& r)
    {
      return r.temperature > -40.0f && r.temperature <= 85.0f &&
             (!HAS_HUMIDITY || (r.humidity >= 0.0f && r.humidity <= 100.0f)) &&
             (!HAS_PRESSURE || (r.pressure >= 300.0f && r.pressure <= 1100.0f));
    }

#if I2C_DEBUG
    /** Letture ripetute per ogni clock dello sweep di findMaxClock(). */
    inline constexpr uint8_t I2C_SWEEP_READS = 16;

    /** Registro del chip ID, lo stesso su tutti i sensori Bosch. */
    inline constexpr uint8_t REG_CHIP_ID = 0xD0;

    /**
     * Legge n registri consecutivi con la stessa forma di transazione di
     * bme68xI2cRead() (puntatore con STOP, poi requestFrom), così la misura
     * esercita il traffico che BSEC userà; la libreria Adafruit usa lo start
     * ripetuto al posto dello STOP, che per il clock massimo non conta.
     * Al clock corrente di Wire.
     */
    inline bool readRegs(uint8_t addr, uint8_t reg, uint8_t* buf, uint8_t n)
    {
      Wire.beginTransmission(addr);
      Wire.write(reg);
      if (Wire.endTransmission() != 0) return false;
      if (Wire.requestFrom(addr, n) != n) return false;
      for (uint8_t i = 0; i < n; i++) buf[i] = (uint8_t)Wire.read();
      return true;
    }

    /**
     * Clock massimo a cui il blocco di calibrazione (NVM costante, bit misti)
     * si rilegge identico al riferimento preso a 100 kHz. Sale per scalini e
     * si ferma al primo errore o differenza, quindi paga al più un timeout.
     * Solo per i sensori Bosch, gli unici con BOSCH_ID.
     * @return la frequenza in Hz, 0 se il bus è instabile già a 100 kHz.
     */
    inline uint32_t findMaxClock(uint8_t addr)
    {
      static constexpr uint32_t SCALINI[] = {100000UL, 200000UL, 400000UL,
                                             600000UL, 800000UL, 1000000UL};
      static constexpr uint8_t LEN = BOSCH_ID.calibLen;
      uint8_t ref[24], buf[24];
      static_assert(LEN <= sizeof(ref));

      Wire.setClock(SCALINI[0]);
      if (!readRegs(addr, BOSCH_ID.calibReg, ref, LEN) ||
          !readRegs(addr, BOSCH_ID.calibReg, buf, LEN) ||
          memcmp(ref, buf, LEN) != 0)
        return 0;

      uint32_t max = 0;
      for (uint32_t f : SCALINI)
      {
        Wire.setClock(f);
        for (uint8_t i = 0; i < I2C_SWEEP_READS; i++)
        {
          if (!readRegs(addr, BOSCH_ID.calibReg, buf, LEN) ||
              memcmp(ref, buf, LEN) != 0)
          {
            LOG("I2C_debug", "a %lu kHz le letture sbagliano, il bus non regge questa frequenza",
                (unsigned long)(f / 1000UL));
            return max;
          }
        }
        max = f;
      }
      return max;
    }

    /**
     * Nome del sensore Bosch con il chip ID dato, nullptr se non è uno dei
     * supportati. È il valore da dare a INDOOR_SENSOR.
     * Usata da debugDetect().
     */
    inline const char* nomeChip(uint8_t id)
    {
      switch (id)
      {
        case 0x61: return "BME680";
        case 0x60: return "BME280";
        case 0x58: return "BMP280";
        default:   return nullptr;
      }
    }

    /**
     * Rileva il sensore sul bus e misura il clock: sonda INDOOR_I2C_ADDR, e
     * coi sensori Bosch anche l'altro indirizzo che ammettono (la sonda di Wire
     * gira sempre a 100 kHz, quale che sia il clock impostato), controlla il
     * chip ID e lascia Wire al clock da usare, cioè INDOOR_I2C_CLOCK_HZ se il
     * bus lo regge, altrimenti il massimo misurato. Un sensore non Bosch non ha
     * chip ID nè calibrazione da rileggere: basta che risponda, e il clock resta
     * INDOOR_I2C_CLOCK_HZ. Ogni esito negativo è loggato con la sua causa.
     * Prima della sonda logga i pin in uso e il livello di SDA e SCL a bus
     * fermo: entrambi devono leggersi alti, una linea bassa è quella bloccata.
     * Il livello è digitale, quindi una linea a metà tensione può leggersi in
     * un modo o nell'altro: in quel caso decide il tester.
     * Usata da begin() con I2C_DEBUG a 1.
     * @return false se non c'è un sensore utilizzabile.
     */
    inline bool debugDetect(uint8_t& addr)
    {
      const int sda = gpio_get_level((gpio_num_t)INDOOR_SDA_PIN);
      const int scl = gpio_get_level((gpio_num_t)INDOOR_SCL_PIN);
      LOG("I2C_debug", "a bus fermo SDA (GPIO%d) %s, SCL (GPIO%d) %s%s",
          INDOOR_SDA_PIN, sda ? "alta" : "BASSA",
          INDOOR_SCL_PIN, scl ? "alta" : "BASSA",
          sda && scl ? ", ok" : ": devono essere alte, la linea bassa va misurata col tester");

      constexpr bool isBosch = BOSCH_ID.chipId != 0;
      const uint8_t candidati[] = {
        INDOOR_I2C_ADDR,
        INDOOR_I2C_ADDR == 0x77 ? 0x76 : 0x77};
      const uint8_t quanti = isBosch ? 2 : 1;

      uint8_t esito = 2;
      addr = 0;
      for (uint8_t i = 0; i < quanti; i++)
      {
        Wire.beginTransmission(candidati[i]);
        esito = Wire.endTransmission();
        if (esito == 0) { addr = candidati[i]; break; }
        // Timeout: bus guasto, ogni altra sonda costerebbe un altro timeout
        if (esito == 5) break;
      }

      if (addr == 0)
      {
        if (esito == 5)
          LOG("I2C_debug", "bus bloccato (timeout): SDA o SCL resta bassa, "
              "oppure mancano i pull-up");
        else if (!isBosch)
          LOG("I2C_debug", "nessun sensore risponde a 0x%02X: controllare "
              "alimentazione a 3,3 V e fili SDA e SCL", (unsigned)candidati[0]);
        else
          LOG("I2C_debug", "nessun sensore risponde nè a 0x%02X nè a 0x%02X: "
              "controllare alimentazione a 3,3 V, fili SDA e SCL, CS a 3,3 V e "
              "SDO collegato", (unsigned)candidati[0], (unsigned)candidati[1]);
        return false;
      }

      if (!isBosch)
      {
        LOG("I2C_debug", "un dispositivo risponde a 0x%02X, avvio a %lu kHz: "
            INDOOR_TAG " non ha un chip ID da controllare nè registri per misurare il clock",
            (unsigned)addr, (unsigned long)(INDOOR_I2C_CLOCK_HZ / 1000UL));
        return true;
      }

      uint8_t chipId = 0;
      Wire.setClock(100000UL);
      if (!readRegs(addr, REG_CHIP_ID, &chipId, 1))
      {
        LOG("I2C_debug", "un dispositivo risponde a 0x%02X ma non si riesce a "
            "leggerne il chip ID: contatti instabili", (unsigned)addr);
        return false;
      }
      if (chipId != BOSCH_ID.chipId)
      {
        const char* trovato = nomeChip(chipId);
        if (trovato)
          LOG("I2C_debug", "a 0x%02X c'è un %s, ma il firmware è compilato per "
              INDOOR_TAG ": in Indoor.h impostare INDOOR_SENSOR %s",
              (unsigned)addr, trovato, trovato);
        else
          LOG("I2C_debug", "a 0x%02X risponde un chip con ID 0x%02X, che non è "
              "nè un BME680 nè un BME280 nè un BMP280",
              (unsigned)addr, (unsigned)chipId);
        return false;
      }

      const uint32_t max = findMaxClock(addr);
      if (max == 0)
      {
        LOG("I2C_debug", "letture sbagliate già a 100 kHz: contatti o cablaggio instabili");
        return false;
      }

      const uint32_t clockHz = INDOOR_I2C_CLOCK_HZ <= max ? INDOOR_I2C_CLOCK_HZ : max;
      Wire.setClock(clockHz);
      LOG("I2C_debug", INDOOR_TAG " trovato a 0x%02X, letture corrette fino a "
          "%lu kHz%s, avvio a %lu kHz",
          (unsigned)addr, (unsigned long)(max / 1000UL),
          max == 1000000UL ? " (il massimo provato)" : "",
          (unsigned long)(clockHz / 1000UL));
      if (addr != INDOOR_I2C_ADDR || clockHz != INDOOR_I2C_CLOCK_HZ)
        LOG("I2C_debug", "prima di spegnere I2C_DEBUG impostare INDOOR_I2C_ADDR 0x%02X in "
            "Sensor_" INDOOR_TAG ".h e INDOOR_I2C_CLOCK_HZ %luUL in Indoor.h",
            (unsigned)addr, (unsigned long)clockHz);
      return true;
    }
#endif
  } // namespace detail

  /**
   * Inizializza Wire e avvia il sensore con la startSensor() del suo file.
   * Con I2C_DEBUG a 1 indirizzo e clock vengono da debugDetect(), altrimenti
   * da INDOOR_I2C_ADDR e INDOOR_I2C_CLOCK_HZ.
   * Se il sensore non risponde il resto del firmware (meteo/calendario/display) continua a funzionare.
   */
  inline void begin()
  {
    using namespace detail;
    current  = {};
    sensorOk = false;

    Wire.begin(INDOOR_SDA_PIN, INDOOR_SCL_PIN);
    // Le librerie dei sensori usano l'oggetto Wire senza reinizializzarlo:
    // Adafruit richiama Wire.begin(), che a bus già avviato non tocca nè pin
    // nè clock. Il clock impostato qui resta quindi quello del bus.
    Wire.setClock(INDOOR_I2C_CLOCK_HZ);

#if I2C_DEBUG
    uint8_t addr;
    if (!debugDetect(addr)) return;
#else
    const uint8_t addr = INDOOR_I2C_ADDR;
#endif

    sensorOk = startSensor(addr);
  }

  /** Vero quando il sensore è stato inizializzato con successo. È l'hook
   *  sensorActive dello scheduler: senza sensore poll() non viene chiamata e il
   *  ciclo diventa interno. Lo è comunque con un sensore senza scadenza propria,
   *  cioè con NEXT_POLL a nullptr. */
  inline bool attivo() { return detail::sensorOk; }

  /**
   * Interroga il sensore e aggiorna il campione. È l'hook pollSensor dello
   * scheduler, che la chiama solo con attivo() vero: alla scadenza di NEXT_POLL
   * se il sensore ne ha una, altrimenti all'inizio di ogni ciclo dentro la
   * fascia WiFi. Una lettura scartata lascia il campione precedente finchè non
   * scade.
   */
  inline void poll()
  {
    using namespace detail;

    Reading r;
    if (!readSensor(r))
    {
      expireIfStale();
      return;
    }
    if (!inRange(r))
    {
      LOG(INDOOR_TAG, "lettura fallita: T=%.1f RH=%.1f P=%.1f", r.temperature, r.humidity, r.pressure);
      expireIfStale();
      return;
    }

    // toRounded() porta a 0 il NaN delle grandezze che il sensore non misura.
    current.temperature  = r.temperature;
    current.humidity     = (uint8_t)toRounded(r.humidity);
    current.pressure     = (uint16_t)toRounded(r.pressure);
    current.iaq          = r.iaq;
    current.iaqAccuracy  = r.iaqAccuracy;
    current.valid        = true;
    current.lastUpdateMs = millis();

    LOGV(INDOOR_TAG, "T=%.1fC RH=%u%% P=%umBar IAQ=%u acc=%u",
         current.temperature, (unsigned)current.humidity,
         (unsigned)current.pressure, (unsigned)current.iaq,
         (unsigned)current.iaqAccuracy);

    sampleAccepted(r);
  }

  /**
   * Ultimo campione (riferimento a cache interna); valid è falso finchè non
   * ne arriva uno e dopo che è scaduto.
   */
  inline const Sample& sample()
  {
    return detail::current;
  }

  /**
   * Valori del riquadro Interno come si mostrano sul display. Il campione resta
   * alla risoluzione dei suoi tipi: queste tre funzioni applicano solo il crop di
   * visualizzazione, così le oscillazioni sotto la risoluzione utile non cambiano
   * il frame e il driver può saltare il refresh. L'umidità si mostra com'è.
   * Le replica tools/layout_preview.py per l'anteprima.
   */

  /** Temperatura arrotondata a 0,5 °C. Fra -0,25 e 0 °C roundf() dà -0.0, che
   *  "%.1f" stampa come "-0.0": lo zero esce sempre positivo. */
  inline float shownTemperature(float celsius)
  {
    const float shown = roundf(celsius * 2.0f) / 2.0f;
    return shown == 0.0f ? 0.0f : shown;
  }

  /** Pressione in mBar arrotondata a 2 mBar. */
  inline uint16_t shownPressure(uint16_t mbar)
  {
    return (uint16_t)(((uint32_t)mbar + 1) / 2 * 2);
  }

  /** Indice IAQ arrotondato a 10 punti. Le soglie dell'etichetta sono multiple di 10, quindi l'etichetta si calcola sul valore arrotondato. */
  inline uint16_t shownIaq(uint16_t iaq)
  {
    return (uint16_t)(((uint32_t)iaq + 5) / 10 * 10);
  }

  /**
   * Mappa il valore IAQ (0-500) a una breve etichetta in italiano
   * descrittiva della qualita' dell'aria. Scala ufficiale Bosch BSEC:
   *
   *   IAQ         |  Etichetta  |  Significato
   *   ------------|-------------|-------------------------
   *     0..  50   |  "Ottima"   |  aria pulita
   *    51.. 100   |  "Buona"    |  aria tipica indoor
   *   101.. 150   |  "Discreta" |  leggermente inquinata
   *   151.. 200   |  "Mediocre" |  moderatamente inquinata
   *   201.. 250   |  "Cattiva"  |  pesantemente inquinata
   *   251.. 350   |  "Pessima"  |  gravemente inquinata
   *    > 350      |  "Nociva"   |  aria nociva
   *
   * Usato da: Weather.h (renderIndoorBox), solo con HAS_IAQ, per mostrare la
   * condizione accanto al valore numerico IAQ.
   */
  inline const char* iaqLabel(uint16_t iaq)
  {
    if (iaq <=  50) return "Ottima";
    if (iaq <= 100) return "Buona";
    if (iaq <= 150) return "Discreta";
    if (iaq <= 200) return "Mediocre";
    if (iaq <= 250) return "Cattiva";
    if (iaq <= 350) return "Pessima";
    return "Nociva";
  }
}

#endif
