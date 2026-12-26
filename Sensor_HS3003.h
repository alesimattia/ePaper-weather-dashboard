#ifndef SENSOR_HS3003_H
#define SENSOR_HS3003_H

/**
 * Renesas HS3003, montato sull'Arduino Modulino Thermo fino alla V0.4 (dalla
 * V0.5 c'è un GXHT30C a 0x45, che non è compatibile), con la libreria HS300x
 * di P. Döbler: T e RH a 14 bit, nè pressione nè IAQ. Incluso solo da
 * Indoor.h, che descrive il contratto dei file Sensor_<modello>.h, quando
 * INDOOR_SENSOR è HS3003.
 *
 * Il sensore dorme finchè non riceve una richiesta di misura, che è il solo
 * indirizzo I2C in scrittura, e non ha nè CRC nè un chip ID leggibile in
 * esercizio. Il suo bus arriva al massimo a 400 kHz.
 */
#include <HS300x.h>

#define INDOOR_TAG "HS3003"

/** Indirizzo I2C, fisso di fabbrica. */
#define INDOOR_I2C_ADDR 0x44

namespace Indoor
{
  inline constexpr bool HAS_HUMIDITY = true;
  inline constexpr bool HAS_PRESSURE = false;
  inline constexpr bool HAS_IAQ      = false;

  /** Nessuna scadenza propria: il ciclo dello scheduler è interno. */
  inline constexpr uint32_t (*NEXT_POLL)() = nullptr;

  namespace detail
  {
    inline HS300x hs(INDOOR_I2C_ADDR);

    /** Non è un Bosch: la diagnostica I2C si ferma alla presenza del sensore. */
    inline constexpr BoschId BOSCH_ID = {};

    /** Attesa della misura di temperatura e umidità prima del primo controllo:
     *  il datasheet dà 33,9 ms tipici e nessun massimo, qui più il 15%. */
    inline constexpr uint32_t MEASURE_MS = 40;

    /**
     * Controlla che il sensore risponda. Chiamata da Indoor::begin() a bus I2C
     * avviato.
     * @return false se il sensore non risponde.
     */
    inline bool startSensor(uint8_t addr)
    {
      if (!hs.begin(Wire))
      {
        LOG("HS3003", "init failed a 0x%02X: nessuna risposta", (unsigned)addr);
        return false;
      }
      LOG("HS3003", "init ok");
      return true;
    }

    /**
     * Una misura e la lettura di temperatura e umidità. La innesca
     * Indoor::poll(), solo a sensore avviato.
     *
     * La prima isMeasurementReady() butta un risultato mai letto, che il sensore
     * non distingue da quello nuovo: ne lasciano uno hs.begin() e la sonda di
     * I2C_DEBUG, che scrivono il solo indirizzo e quindi avviano una misura, e
     * una misura finita fuori tempo. Senza, passerebbe per nuovo quando questa
     * misura tarda o la richiesta si perde.
     *
     * Dopo MEASURE_MS la misura di norma è pronta. Se non lo è, perchè tarda o
     * la richiesta si è persa, readMeasurement() la richiede e la attende fino a
     * HS300x::SENSOR_TIMEOUT_MS. Non si usa da subito perchè interroga il sensore
     * ogni ms anche a cavallo della fine misura, dove il datasheet non dice se la
     * lettura consuma il dato nuovo.
     * @return sempre true: se il dato non arriva la libreria dà NAN, che scarta
     *         il controllo di range di Indoor::poll().
     */
    inline bool readSensor(Reading& r)
    {
      hs.isMeasurementReady();
      hs.startMeasurement();
      delay(MEASURE_MS);
      const HS300x::MeasurementResult m =
          hs.isMeasurementReady() ? hs.getMeasurement() : hs.readMeasurement();
      r.temperature = m.temperature;
      r.humidity    = m.humidity;
      return true;
    }

    /** Niente da salvare dopo un campione. Chiamata da Indoor::poll(). */
    inline void sampleAccepted(const Reading&) {}
  } // namespace detail
}

#endif
