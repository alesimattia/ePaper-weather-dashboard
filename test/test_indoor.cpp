/**
 * Verifica di Indoor.h con Sensor_HS3003.h: include gli header VERI del
 * firmware, con un HS3003 finto che segue il protocollo del datasheet
 * (stub/HS300x.h).
 *
 * Copre la selezione del sensore con INDOOR_SENSOR, il dato sempre della misura
 * del ciclo e mai della precedente, la misura lenta e la richiesta persa
 * recuperate nello stesso ciclo, le grandezze non misurate a 0, le letture
 * scartate, la scadenza del campione e il sensore assente. La parte comune di
 * Indoor.h è la stessa per ogni sensore; le librerie Bosch si provano solo sul
 * dispositivo.
 */
#include <cmath>
#include <math.h>
#include <cstdio>
#include <cstring>

#define LOG_LEVEL 0
#define INDOOR_SENSOR HS3003
#include "Indoor.h"

uint32_t g_msFinto = 0;
SerialeFinta Serial;

static int falliti = 0;
static void ok(bool c, const char* nome)
{
  std::printf("%-76s %s\n", nome, c ? "ok" : "FALLITO");
  if (!c) ++falliti;
}

static const uint32_t CICLO_MS = CYCLE_S * 1000UL;

/** Sensore e modulo come al boot; il primo poll arriva 5 s dopo begin(). */
static void boot(bool present = true)
{
  g_hs3003 = FakeHs3003();
  g_hs3003.present = present;
  Indoor::begin();
  g_msFinto += 5000;
}

int main()
{
  ok(std::strcmp(INDOOR_TAG, "HS3003") == 0 && INDOOR_I2C_ADDR == 0x44, "INDOOR_SENSOR sceglie Sensor_HS3003.h");
  ok(Indoor::HAS_HUMIDITY && !Indoor::HAS_PRESSURE && !Indoor::HAS_IAQ, "HS3003: umidità sì, pressione e IAQ no");
  ok(Indoor::NEXT_POLL == nullptr, "HS3003: nessuna scadenza propria, il ciclo è interno");

  {
    boot();
    ok(Indoor::attivo() && !Indoor::sample().valid, "dopo begin() il sensore è attivo e il campione non c'è ancora");
    ok(Wire.clockHz == INDOOR_I2C_CLOCK_HZ, "il clock del bus è INDOOR_I2C_CLOCK_HZ");

    // begin() ha avviato una misura a 21,5 °C che nessuno ha letto
    g_hs3003.worldT = 23.0f; g_hs3003.worldRh = 51.6f;
    const uint32_t primaMs = millis();
    Indoor::poll();
    ok(millis() - primaMs == 40, "una misura tipica da 34 ms occupa il ciclo per 40 ms");
    const Indoor::Sample& s = Indoor::sample();
    ok(s.valid && s.temperature == 23.0f, "il primo campione è della misura nuova, non di quella di begin()");
    ok(s.humidity == 52, "l'umidità è arrotondata all'intero");
    ok(s.pressure == 0 && s.iaq == 0 && s.iaqAccuracy == 0, "le grandezze non misurate valgono 0");
    ok(s.lastUpdateMs == millis(), "il campione porta l'istante della lettura");

    bool sempreNuovo = true;
    for (int i = 0; i < 5; i++)
    {
      g_msFinto += CICLO_MS;
      g_hs3003.worldT += 0.5f;
      Indoor::poll();
      sempreNuovo = sempreNuovo && Indoor::sample().temperature == g_hs3003.worldT;
    }
    ok(sempreNuovo, "ogni ciclo mostra la temperatura di quel ciclo, non della precedente");
    ok(g_hs3003.readsWhileMeasuring == 0, "il sensore non si interroga mentre misura");
  }

  {
    boot();
    Indoor::poll();
    g_hs3003.present = false;
    g_msFinto += CICLO_MS;
    Indoor::poll();
    ok(Indoor::sample().valid, "una lettura persa è tollerata: resta il campione precedente");
    g_msFinto += CICLO_MS;
    Indoor::poll();
    ok(!Indoor::sample().valid, "alla seconda lettura persa il campione scade");
    g_hs3003.present = true;
    g_msFinto += CICLO_MS;
    g_hs3003.worldT = 19.0f;
    Indoor::poll();
    ok(Indoor::sample().valid && Indoor::sample().temperature == 19.0f, "il sensore che torna a rispondere riparte da un dato nuovo");
  }

  {
    boot();
    g_hs3003.zeros = true;
    Indoor::poll();
    ok(!Indoor::sample().valid, "una lettura di soli zeri (-40 °C, 0 %RH) è scartata");
    g_hs3003.zeros = false;
    g_msFinto += CICLO_MS;
    g_hs3003.worldT = NAN;
    Indoor::poll();
    ok(!Indoor::sample().valid, "un NaN è scartato");
    g_msFinto += CICLO_MS;
    g_hs3003.worldT = 90.0f;
    Indoor::poll();
    ok(!Indoor::sample().valid, "una temperatura fuori range è scartata");
  }

  {
    boot();
    g_hs3003.measureMs = 60;
    g_hs3003.worldT = 24.0f;
    Indoor::poll();
    ok(Indoor::sample().valid && Indoor::sample().temperature == 24.0f, "misura più lenta dell'attesa: accettata, ed è quella nuova");
  }

  {
    boot();
    g_hs3003.measureMs = 200;
    g_hs3003.worldT = 24.0f;
    Indoor::poll();
    ok(!Indoor::sample().valid, "misura oltre il limite della libreria: scartata, non sostituita da quella di begin()");
    g_hs3003.measureMs = 34;
    g_msFinto += CICLO_MS;
    g_hs3003.worldT = 26.0f;
    Indoor::poll();
    ok(Indoor::sample().valid && Indoor::sample().temperature == 26.0f, "il risultato arrivato fuori tempo non passa per quello del ciclo dopo");
  }

  {
    boot();
    g_hs3003.lostRequests = 1;
    g_hs3003.worldT = 24.0f;
    Indoor::poll();
    ok(Indoor::sample().valid && Indoor::sample().temperature == 24.0f, "una richiesta persa sul bus si ripete nello stesso ciclo");
  }

  boot(false);
  ok(!Indoor::attivo() && !Indoor::sample().valid, "sensore assente: attivo() falso e nessun campione");

  std::printf("\n%s\n", falliti == 0 ? "tutti i casi superati" : "CI SONO CASI FALLITI");
  return falliti == 0 ? 0 : 1;
}
