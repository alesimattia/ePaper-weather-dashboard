#pragma once
#include <cmath>
#include <cstdint>
#include <Arduino.h>
#include <Wire.h>

/**
 * HS3003 finto, col protocollo del datasheet Renesas (sezioni 6.4-6.7): ogni
 * scrittura del solo indirizzo avvia una misura, il cui risultato arriva dopo
 * measureMs e resta "nuovo" finchè non lo si legge, poi vale come "stale".
 */
struct FakeHs3003
{
  bool  present = true;
  bool  zeros   = false;               // SDA bloccata bassa: quattro byte a zero
  float worldT  = 21.5f, worldRh = 45.0f;

  uint32_t measureMs = 34;             // 14 bit, tipico
  uint32_t lostRequests = 0;           // richieste da perdere sul bus, senza ACK
  uint32_t readsWhileMeasuring = 0;

  /** Richiesta di misura: ritorna l'ACK. */
  bool request()
  {
    if (!present) return false;
    if (lostRequests > 0) { --lostRequests; return false; }
    update();
    if (!measuring)
    {
      measuring = true;
      startedMs = millis();
      nextT = worldT; nextRh = worldRh;
    }
    return true;
  }

  /** Lettura: true se il dato è nuovo, come i bit di stato a 00. */
  bool fetch(float& t, float& rh)
  {
    if (!present) return false;
    if (zeros) { t = -40.0f; rh = 0.0f; return true; }
    update();
    if (measuring) ++readsWhileMeasuring;
    if (!fresh) return false;
    fresh = false;
    t = regT; rh = regRh;
    return true;
  }

private:
  bool     measuring = false, fresh = false;
  uint32_t startedMs = 0;
  float    nextT = 0, nextRh = 0, regT = 0, regRh = 0;

  /** A misura finita aggiorna il registro di uscita. */
  void update()
  {
    if (!measuring || millis() - startedMs < measureMs) return;
    measuring = false; fresh = true;
    regT = nextT; regRh = nextRh;
  }
};
inline FakeHs3003 g_hs3003;

/** I metodi della libreria HS300x che Sensor_HS3003.h usa, con lo stesso
 *  effetto sul bus: anche begin() scrive il solo indirizzo, e readMeasurement()
 *  legge subito dopo la richiesta, poi ogni ms fino a SENSOR_TIMEOUT_MS. */
class HS300x
{
public:
  struct MeasurementResult { float temperature, humidity; };
  static constexpr unsigned long SENSOR_TIMEOUT_MS = 100;

  explicit HS300x(uint8_t) {}
  bool  begin(TwoWire&)            { return g_hs3003.request(); }
  void  startMeasurement()         { g_hs3003.request(); }
  bool  isMeasurementReady()       { return g_hs3003.fetch(t, rh); }
  MeasurementResult getMeasurement() const { return {t, rh}; }

  MeasurementResult readMeasurement()
  {
    startMeasurement();
    const unsigned long startTime = millis();
    while (!isMeasurementReady())
    {
      if (millis() - startTime > SENSOR_TIMEOUT_MS) return {NAN, NAN};
      delay(1);
    }
    return getMeasurement();
  }

private:
  float t = NAN, rh = NAN;
};
