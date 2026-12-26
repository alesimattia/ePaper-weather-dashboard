#ifndef SENSOR_BME680_H
#define SENSOR_BME680_H

/**
 * Bosch BME680 con la libreria Bosch BSEC2 in modalita' ULP (sample period =
 * 300 s). Incluso solo da Indoor.h, che descrive il contratto dei file
 * Sensor_<modello>.h, quando INDOOR_SENSOR è BME680.
 *
 * BSEC fornisce T e RH heat-compensated, pressione raw e IAQ calibrato (0-500) con livello di accuratezza 0..3.
 * Lo stato del calibratore viene salvato su NVS (namespace "bme680") ogni 6 ore
 * e ripristinato all'avvio, azzerando il warm-up dopo un power cycle.
 * La scadenza di BSEC è l'orologio del ciclo: lo scheduler chiama
 * Indoor::poll() alla scadenza di msUntilNextPoll(), anche di notte.
 */
#include <bsec2.h>
#include <Preferences.h>
#include <memory>
#include <new>

#define INDOOR_TAG "BME680"

/** Indirizzo I2C: lo decide il pin SDO del modulo (GND = 0x76, 3,3 V = 0x77),
 *  non il chip. */
#define INDOOR_I2C_ADDR 0x77

namespace Indoor
{
  inline constexpr bool HAS_HUMIDITY = true;
  inline constexpr bool HAS_PRESSURE = true;
  inline constexpr bool HAS_IAQ      = true;

  namespace detail
  {
    /** Namespace e chiave Preferences per persistere lo stato BSEC. */
    inline constexpr const char* NVS_NAMESPACE = "bme680";
    inline constexpr const char* NVS_KEY_STATE = "state";

    /** Cadenza di salvataggio dello stato BSEC su NVS, da Timings.h:
     *  compromesso fra usura della flash e precisione post-reboot. */
    inline constexpr uint32_t STATE_SAVE_INTERVAL_MS = BSEC_STATE_SAVE_INTERVAL_MS;

    /** Testo dei codici di stato BSEC che compaiono in esercizio. I positivi
     *  sono warning e riguardano la temporizzazione delle misure: senza
     *  decodifica sarebbero numeri muti sul seriale. */
    inline const char* descriviStatoBsec(int stato)
    {
      switch (stato)
      {
        case 0:   return "ok";
        case 100: return "chiamata fuori tempo";
        case 101: return "misura extra rifiutata: misura ULP troppo vicina";
        case 102: return "misura extra rifiutata: troppo presto dalla precedente";
        default:  return stato > 0 ? "warning" : "errore";
      }
    }

    inline Bsec2    bsec;
    inline uint32_t lastStateSaveMs  = 0;

    /**
     * Memoria dell'istanza BSEC, nella RTC slow memory e non nell'heap:
     * begin() la passa a Bsec2 con allocateMemory(), altrimenti Bsec2 la
     * allocherebbe con new e la terrebbe per sempre, togliendo 3,2 KB
     * all'handshake TLS. Non inizializzata al boot perchè la inizializza
     * bsec_init_m() dentro bsec.begin().
     */
    alignas(8) RTC_NOINIT_ATTR inline uint8_t bsecInstanceMem[BSEC_INSTANCE_SIZE];

    /**
     * Esegue una chiamata di configurazione o stato dell'API C di BSEC
     * (bsec_set_configuration_m, bsec_set_state_m, bsec_get_state_m) con un
     * work buffer allocato solo per la sua durata. I metodi equivalenti di
     * Bsec2 usano un buffer statico da 4 KB che occuperebbe la DRAM per tutta
     * la vita del firmware: senza chiamanti, il linker lo elimina. Usata da
     * begin(), saveBsecState() e restoreBsecState(), mai durante un handshake.
     * @return l'esito di BSEC, BSEC_E_CONFIG_INSUFFICIENTWORKBUFFER se l'heap
     *         non ha il buffer.
     */
    template <typename Call>
    inline bsec_library_return_t withWorkBuffer(Call call)
    {
      std::unique_ptr<uint8_t[]> work(new (std::nothrow) uint8_t[BSEC_MAX_WORKBUFFER_SIZE]);
      if (!work) return BSEC_E_CONFIG_INSUFFICIENTWORKBUFFER;
      return call(work.get(), (uint32_t)BSEC_MAX_WORKBUFFER_SIZE);
    }

    /** Vero dopo il primo salvataggio dello stato ad accuratezza IAQ 3 in
     *  questo boot: evita di riscrivere la flash a ogni campione calibrato. */
    inline bool     savedAtFullAccuracy = false;

    /**
     * Configurazione BSEC per BME680 alimentato a 3,3 V, campionamento ULP da
     * 300 s e storia di calibrazione di 4 giorni (bme680_iaq_33v_300s_4d della
     * libreria): la guida Bosch AN011 chiede il file giusto per uscite ULP
     * accurate. Sta in flash a livello di namespace, non sullo stack di begin(),
     * perchè il blob occupa BSEC_MAX_PROPERTY_BLOB_SIZE byte.
     */
    inline const uint8_t BSEC_CONFIG_IAQ[] = {
#include "config/bme680/bme680_iaq_33v_300s_4d/bsec_iaq.txt"
    };

    /** Timestamp BSEC (ns) delle ultime uscite applicate: le uscite restano
     *  nella libreria fra un run() e l'altro, e solo un timestamp diverso
     *  indica un campione nuovo. */
    inline int64_t  lastOutputTimestampNs = 0;

    /** Istante dell'ultima chiamata a poll(): la cadenza delle
     *  interrogazioni si conta da qui e non dal campione, così un sensore che
     *  smette di rispondere non fa svegliare il dispositivo a ogni giro. */
    inline uint32_t lastPollMs       = 0;
    inline bool     everPolled       = false;

    /** Chip ID e blocco di calibrazione del BME680, per la diagnostica I2C. */
    inline constexpr BoschId BOSCH_ID = {BME68X_CHIP_ID, BME68X_REG_COEFF1, BME68X_LEN_COEFF1};

    /**
     * Copia in r le uscite di un campione BSEC appena elaborato. Le uscite si
     * leggono per riferimento con getOutputs() dopo bsec.run(), invece che
     * dalla callback della libreria, che riceve per valore sia le uscite sia
     * l'intero Bsec2. Usata da readSensor().
     */
    inline void applyOutputs(const bsecOutputs& outputs, Reading& r)
    {
      for (uint8_t i = 0; i < outputs.nOutputs; i++)
      {
        const bsecData& out = outputs.output[i];
        switch (out.sensor_id)
        {
          case BSEC_OUTPUT_IAQ:
            r.iaq         = (uint16_t)toRounded(out.signal);
            r.iaqAccuracy = out.accuracy;
            break;
          case BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_TEMPERATURE:
            r.temperature = out.signal;
            break;
          case BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_HUMIDITY:
            r.humidity = out.signal;
            break;
          case BSEC_OUTPUT_RAW_PRESSURE:
            // Già in hPa, numericamente identici ai mBar: la libreria bsec2
            // converte da Pa prima di passarla a BSEC (Bsec2::run()).
            r.pressure = out.signal;
            break;
          default:
            break;
        }
      }
    }

    /**
     * Salva il blob dello stato BSEC in NVS. Chiamata solo quando
     * l'accuratezza è almeno 1 (evita di persistere stati transitori).
     */
    inline void saveBsecState()
    {
      uint8_t buf[BSEC_MAX_STATE_BLOB_SIZE];
      const bsec_library_return_t esito = withWorkBuffer([&](uint8_t* work, uint32_t workSize) {
        uint32_t serialized = 0;
        return bsec_get_state_m(bsecInstanceMem, 0, buf, sizeof(buf), work, workSize, &serialized);
      });
      if (esito != BSEC_OK)
      {
        LOG("BME680", "getState failed: %d (%s)", esito, descriviStatoBsec(esito));
        return;
      }

      Preferences prefs;
      if (!prefs.begin(NVS_NAMESPACE, false))
      {
        LOG("BME680", "NVS open RW failed");
        return;
      }
      size_t written = prefs.putBytes(NVS_KEY_STATE, buf, BSEC_MAX_STATE_BLOB_SIZE);
      prefs.end();

      if (written == BSEC_MAX_STATE_BLOB_SIZE)
        LOG("BME680", "state saved to NVS (%u bytes)", (unsigned)written);
      else
        LOG("BME680", "state partial save: %u/%u",
            (unsigned)written, (unsigned)BSEC_MAX_STATE_BLOB_SIZE);
    }

    /**
     * Ripristina lo stato BSEC da NVS se presente.
     * Chiamata da startSensor() prima di updateSubscription() per permettere a
     * BSEC di inizializzarsi gia' calibrato.
     */
    inline void restoreBsecState()
    {
      Preferences prefs;
      if (!prefs.begin(NVS_NAMESPACE, true))
      {
        LOG("BME680", "no saved state, cold start");
        return;
      }

      size_t len = prefs.getBytesLength(NVS_KEY_STATE);
      if (len != BSEC_MAX_STATE_BLOB_SIZE)
      {
        prefs.end();
        LOG("BME680", "no saved state, cold start");
        return;
      }

      uint8_t buf[BSEC_MAX_STATE_BLOB_SIZE];
      prefs.getBytes(NVS_KEY_STATE, buf, BSEC_MAX_STATE_BLOB_SIZE);
      prefs.end();

      const bsec_library_return_t esito = withWorkBuffer([&](uint8_t* work, uint32_t workSize) {
        return bsec_set_state_m(bsecInstanceMem, buf, sizeof(buf), work, workSize);
      });
      if (esito == BSEC_OK)
        LOG("BME680", "state restored (%u bytes)", (unsigned)BSEC_MAX_STATE_BLOB_SIZE);
      else
        LOG("BME680", "setState failed: %d (%s)", esito, descriviStatoBsec(esito));
    }

    /**
     * Avvia BSEC2 con l'istanza nella RTC slow memory, ripristina l'eventuale
     * stato salvato in NVS e sottoscrive gli output in modalita' ULP (un
     * sample ogni 300 s, coerente col light sleep del ciclo main).
     * Chiamata da Indoor::begin() a bus I2C avviato.
     * @return false se il sensore non risponde o BSEC rifiuta la sottoscrizione.
     */
    inline bool startSensor(uint8_t addr)
    {
      lastStateSaveMs = 0;
      savedAtFullAccuracy = false;
      lastPollMs      = 0;
      everPolled      = false;
      lastOutputTimestampNs = 0;

      bsec.allocateMemory(bsecInstanceMem);
      if (!bsec.begin(addr, Wire)) {
        LOG("BME680", "init failed (bsec=%d, sensor=%d)",
            bsec.status, bsec.sensor.status);
        return false;
      }

      // La configurazione va prima dello stato, come nell'esempio Bosch
      // basic_config_state: lo stato si interpreta rispetto alla configurazione
      // caricata. Se fallisce BSEC resta sulla configurazione di default. Come
      // Bsec2::setConfig(), che qui non si usa per il suo buffer statico: a
      // differenza del metodo non azzera le impostazioni del sensore, che però
      // sono ancora quelle a zero del costruttore, perchè nessun run() è girato.
      const bsec_library_return_t esito = withWorkBuffer([](uint8_t* work, uint32_t workSize) {
        return bsec_set_configuration_m(bsecInstanceMem, BSEC_CONFIG_IAQ, sizeof(BSEC_CONFIG_IAQ), work, workSize);
      });
      if (esito != BSEC_OK)
        LOG("BME680", "setConfig failed: %d (%s)", esito, descriviStatoBsec(esito));

      // Prima di sottoscrivere gli output: se esiste uno stato BSEC salvato
      // in NVS lo ricarichiamo, saltando così il warm-up IAQ. Uno stato salvato
      // con un'altra configurazione viene rifiutato e la taratura riparte.
      restoreBsecState();

      static bsecSensor sensorList[] = {
        BSEC_OUTPUT_IAQ,
        BSEC_OUTPUT_STABILIZATION_STATUS,
        BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_TEMPERATURE,
        BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_HUMIDITY,
        BSEC_OUTPUT_RAW_PRESSURE
      };
      const uint8_t sensorCount = sizeof(sensorList) / sizeof(sensorList[0]);

      if (!bsec.updateSubscription(sensorList, sensorCount, BSEC_SAMPLE_RATE_ULP)) {
        LOG("BME680", "updateSubscription failed: %d", bsec.status);
        return false;
      }

      lastStateSaveMs = millis();
      LOG("BME680", "init ok, ULP 5 min");
      return true;
    }

    /**
     * Interroga BSEC e copia in r il campione nuovo. Chiamata da
     * Indoor::poll(), solo a sensore avviato, perchè altrimenti bsec.run()
     * girerebbe su un'istanza BSEC mai creata.
     * @return false se non c'è un campione nuovo.
     */
    inline bool readSensor(Reading& r)
    {
      lastPollMs = millis();
      everPolled = true;
      if (!bsec.run())
      {
        /**
         * run() ritorna false per un errore o un warning di BSEC o del sensore;
         * una chiamata prima di next_call ritorna true senza produrre uscite. Il
         * confronto è con != e non con <: i codici positivi sono warning, fra cui
         * la violazione di temporizzazione (100), e con un filtro sui soli
         * negativi resterebbero invisibili.
         */
        if (bsec.status != BSEC_OK || bsec.sensor.status != BME68X_OK)
          LOG("BME680", "run: bsec=%d (%s), sensor=%d",
              bsec.status, descriviStatoBsec(bsec.status), bsec.sensor.status);
        return false;
      }

      // Le uscite restano nella libreria fra un run() e l'altro: è nuovo solo un
      // campione con un timestamp diverso dall'ultimo applicato.
      const bsecOutputs* outputs = bsec.getOutputs();
      if (outputs == nullptr || outputs->output[0].time_stamp == lastOutputTimestampNs)
      {
        return false;
      }
      lastOutputTimestampNs = outputs->output[0].time_stamp;
      applyOutputs(*outputs, r);
      return true;
    }

    /**
     * Salva lo stato di BSEC quando serve. Chiamata da Indoor::poll() dopo
     * aver accettato il campione r.
     */
    inline void sampleAccepted(const Reading& r)
    {
      // Il primo campione ad accuratezza 3 del boot salva subito lo stato, così
      // un riavvio dopo la taratura non la perde; poi ogni 6 h, solo con
      // accuratezza almeno 1, per non sovrascrivere uno stato buono con uno
      // transitorio post-reboot.
      const bool firstFullAccuracy = r.iaqAccuracy >= 3 && !savedAtFullAccuracy;
      if (firstFullAccuracy ||
          (r.iaqAccuracy >= 1 && elapsed(millis(), lastStateSaveMs, STATE_SAVE_INTERVAL_MS)))
      {
        saveBsecState();
        lastStateSaveMs = millis();
        if (r.iaqAccuracy >= 3) savedAtFullAccuracy = true;
      }
    }
  } // namespace detail

  /**
   * Millisecondi alla prossima interrogazione utile, 0 se il sensore non è
   * ancora stato interrogato. Bsec2::run() lavora solo quando arriva il suo
   * next_call, ogni 300 s in ULP, e prima non fa nulla: interrogare più spesso
   * non anticipa nessun campione, quindi la cadenza si conta dall'ultima
   * chiamata, che il campione arrivi o no.
   * È l'hook msUntilSensorPoll dello scheduler, cioè la scadenza del ciclo.
   */
  inline uint32_t msUntilNextPoll()
  {
    using namespace detail;
    if (!everPolled) return 0;
    const uint32_t due = lastPollMs + (uint32_t)BSEC_PERIODO_ULP_S * 1000UL + BSEC_MARGINE_POLL_MS;
    const int32_t d = (int32_t)(due - millis());
    return d <= 0 ? 0 : (uint32_t)d;
  }

  /** BSEC ha una scadenza propria, che diventa l'orologio del ciclo. */
  inline constexpr uint32_t (*NEXT_POLL)() = msUntilNextPoll;
}

#endif
