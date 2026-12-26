#ifndef SENSOR_BME280_H
#define SENSOR_BME280_H

/**
 * Bosch BME280 con la libreria Adafruit in forced mode, oversampling x1 e
 * filtro spento, il profilo "weather monitoring" del datasheet: T, RH e
 * pressione, nessun IAQ. Incluso solo da Indoor.h, che descrive il contratto
 * dei file Sensor_<modello>.h, quando INDOOR_SENSOR è BME280.
 */
#include <Adafruit_BME280.h>

#define INDOOR_TAG "BME280"

/** Indirizzo I2C: lo decide il pin SDO del modulo (GND = 0x76, 3,3 V = 0x77),
 *  non il chip. */
#define INDOOR_I2C_ADDR 0x77

namespace Indoor
{
  inline constexpr bool HAS_HUMIDITY = true;
  inline constexpr bool HAS_PRESSURE = true;
  inline constexpr bool HAS_IAQ      = false;

  /** Nessuna scadenza propria: il ciclo dello scheduler è interno. */
  inline constexpr uint32_t (*NEXT_POLL)() = nullptr;

  namespace detail
  {
    inline Adafruit_BME280 bme;

    /** Chip ID e blocco di calibrazione del BME280, per la diagnostica I2C.
     *  La libreria confronta il chip ID col letterale 0x60; il blocco sono i
     *  trim dig_T1..dig_P9, costanti per costruzione. */
    inline constexpr BoschId BOSCH_ID = {0x60, BME280_REGISTER_DIG_T1, 24};

    /** Indirizzo I2C su cui il sensore è stato avviato, per leggere ctrl_hum. */
    inline uint8_t bmeAddress = INDOOR_I2C_ADDR;

    /** Registro ctrl_hum del BME280: i bit 2..0 sono il sovracampionamento
     *  dell'umidità, che un reset del chip riporta a zero (umidità saltata). */
    inline constexpr uint8_t REG_CTRL_HUM       = BME280_REGISTER_CONTROLHUMID;   // 0xF2
    inline constexpr uint8_t CTRL_HUM_OSRS_MASK = 0x07;

    /** Sovracampionamento dell'umidità impostato da applySampling(). */
    inline constexpr uint8_t HUM_OSRS_X1 = (uint8_t)Adafruit_BME280::SAMPLING_X1;

    /**
     * Forced mode con oversampling x1 su temperatura, pressione e umidità e
     * filtro spento. Il sensore misura solo quando poll() lo chiede e poi torna
     * in sleep: il default della libreria è normal mode x16, che misura di
     * continuo e scalda il sensore. La chiamano startSensor() e readSensor(),
     * quando scopre che il chip si è resettato.
     */
    inline void applySampling()
    {
      bme.setSampling(Adafruit_BME280::MODE_FORCED,
                      Adafruit_BME280::SAMPLING_X1,    // temperatura
                      Adafruit_BME280::SAMPLING_X1,    // pressione
                      Adafruit_BME280::SAMPLING_X1,    // umidità
                      Adafruit_BME280::FILTER_OFF);
    }

    /**
     * Legge ctrl_hum dal chip via Wire. La libreria Adafruit non lo rilegge mai
     * e tiene il valore impostato in una copia software, quindi un reset del
     * chip passa inosservato.
     * @return false se la lettura I2C non riesce.
     */
    inline bool readCtrlHum(uint8_t& value)
    {
      Wire.beginTransmission(bmeAddress);
      Wire.write(REG_CTRL_HUM);
      if (Wire.endTransmission() != 0) return false;
      if (Wire.requestFrom(bmeAddress, (uint8_t)1) != 1) return false;
      value = (uint8_t)Wire.read();
      return true;
    }

    /**
     * Avvia la libreria e porta il sensore in forced mode. Chiamata da
     * Indoor::begin() a bus I2C avviato.
     * @return false se il sensore non risponde.
     */
    inline bool startSensor(uint8_t addr)
    {
      bmeAddress = addr;
      if (!bme.begin(addr, &Wire))
      {
        LOG("BME280", "init failed a 0x%02X: nessuna risposta o chip ID diverso da 0x60", (unsigned)addr);
        return false;
      }

      applySampling();
      LOG("BME280", "init ok, forced mode");
      return true;
    }

    /**
     * Una misura forzata (~10 ms con oversampling x1) e la lettura di
     * temperatura, pressione e umidità. Chiamata da Indoor::poll(), solo a
     * sensore avviato, perchè altrimenti la libreria userebbe un dispositivo
     * I2C mai creato. In forced mode ogni 5 minuti il sensore non si scalda da
     * sè, quindi la temperatura non va compensata.
     *
     * Prima di ogni misura rilegge ctrl_hum: se il sensore si è resettato da sè
     * ha l'umidità saltata, la libreria non se ne accorge (tiene la propria copia
     * software della configurazione) e ne esce un valore plausibile ma falso. In
     * quel caso riapplica il campionamento e scarta la lettura.
     * @return false se la lettura va scartata.
     */
    inline bool readSensor(Reading& r)
    {
      uint8_t ctrlHum = 0;
      if (!readCtrlHum(ctrlHum))
      {
        LOG("BME280", "lettura di ctrl_hum fallita: lettura scartata");
        return false;
      }
      if ((ctrlHum & CTRL_HUM_OSRS_MASK) != HUM_OSRS_X1)
      {
        LOG("BME280", "ctrl_hum 0x%02X: il sensore si è resettato, riapplico il campionamento e scarto la lettura",
            (unsigned)ctrlHum);
        applySampling();
        return false;
      }

      // Su un errore I2C la libreria non segnala nulla: read8/read24 restituiscono
      // il buffer non riempito, con in testa l'indirizzo del registro, e la
      // temperatura che ne esce supera di molto gli 85 °C: la scarta il
      // controllo di range di Indoor::poll().
      r.temperature = bme.takeForcedMeasurement() ? bme.readTemperature() : NAN;
      r.humidity    = bme.readHumidity();
      r.pressure    = bme.readPressure() / 100.0f;   // Pa -> mBar (= hPa)
      return true;
    }

    /** Niente da salvare dopo un campione. Chiamata da Indoor::poll(). */
    inline void sampleAccepted(const Reading&) {}
  } // namespace detail
}

#endif
