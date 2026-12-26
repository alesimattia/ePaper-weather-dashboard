#ifndef SENSOR_BMP280_H
#define SENSOR_BMP280_H

/**
 * Bosch BMP280 con la libreria Adafruit in forced mode, oversampling x1 e
 * filtro spento come il BME280: T e pressione, nè umidità nè IAQ. Chip ID
 * 0x58, spesso venduto come BME280. Incluso solo da Indoor.h, che descrive il
 * contratto dei file Sensor_<modello>.h, quando INDOOR_SENSOR è BMP280.
 */
#include <Adafruit_BMP280.h>

#define INDOOR_TAG "BMP280"

/** Indirizzo I2C: lo decide il pin SDO del modulo (GND = 0x76, 3,3 V = 0x77),
 *  non il chip. */
#define INDOOR_I2C_ADDR 0x76

namespace Indoor
{
  inline constexpr bool HAS_HUMIDITY = false;
  inline constexpr bool HAS_PRESSURE = true;
  inline constexpr bool HAS_IAQ      = false;

  /** Nessuna scadenza propria: il ciclo dello scheduler è interno. */
  inline constexpr uint32_t (*NEXT_POLL)() = nullptr;

  namespace detail
  {
    inline Adafruit_BMP280 bmp;

    /** Chip ID e blocco di calibrazione del BMP280, per la diagnostica I2C.
     *  La libreria confronta il chip ID con BMP280_CHIPID; il blocco sono i
     *  trim dig_T1..dig_P9, agli stessi registri del BME280. */
    inline constexpr BoschId BOSCH_ID = {BMP280_CHIPID, BMP280_REGISTER_DIG_T1, 24};

    /**
     * Avvia la libreria e porta il sensore in forced mode. Chiamata da
     * Indoor::begin() a bus I2C avviato.
     * @return false se il sensore non risponde.
     */
    inline bool startSensor(uint8_t addr)
    {
      if (!bmp.begin(addr))
      {
        LOG("BMP280", "init failed a 0x%02X: nessuna risposta o chip ID diverso da 0x58", (unsigned)addr);
        return false;
      }

      // Forced mode con oversampling x1 e filtro spento come il BME280, perchè
      // il default della libreria è normal mode x16, che misura di continuo.
      bmp.setSampling(Adafruit_BMP280::MODE_FORCED,
                      Adafruit_BMP280::SAMPLING_X1,    // temperatura
                      Adafruit_BMP280::SAMPLING_X1,    // pressione
                      Adafruit_BMP280::FILTER_OFF);
      LOG("BMP280", "init ok, forced mode");
      return true;
    }

    /**
     * Una misura forzata e la lettura di temperatura e pressione. Chiamata da
     * Indoor::poll(), solo a sensore avviato.
     *
     * Nessun controllo di reset del chip: takeForcedMeasurement() riscrive
     * ctrl_meas per intero (sovracampionamento e modo) dalla copia software
     * della libreria, quindi dopo un reset la misura parte già configurata, e
     * il filtro spento impostato da startSensor() è il valore di reset di config.
     * @return sempre true: su un guasto I2C, silenzioso come col BME280, la
     *         lettura la scarta il controllo di range di Indoor::poll().
     */
    inline bool readSensor(Reading& r)
    {
      r.temperature = bmp.takeForcedMeasurement() ? bmp.readTemperature() : NAN;
      r.pressure    = bmp.readPressure() / 100.0f;   // Pa -> mBar (= hPa)
      return true;
    }

    /** Niente da salvare dopo un campione. Chiamata da Indoor::poll(). */
    inline void sampleAccepted(const Reading&) {}
  } // namespace detail
}

#endif
