#pragma once
#include <cstdint>
/** Il minimo di Wire che Indoor::begin() usa. Il sensore finto non passa di qui:
 *  sta nello stub della sua libreria. */
struct TwoWire
{
  uint32_t clockHz = 0;
  bool begin(int, int) { return true; }
  bool setClock(uint32_t hz) { clockHz = hz; return true; }
};
inline TwoWire Wire;
