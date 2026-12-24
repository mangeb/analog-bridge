/**
 *  Analog Bridge — ISP2 packet parser
 *
 *  Same rules as the Mega firmware 1.3.1. Plain C++ with no Arduino calls,
 *  so it can also be compiled and tested on a PC.
 */
#ifndef AB_ISP2_PARSER_H
#define AB_ISP2_PARSER_H

#include <stdint.h>
#include "isp2_defs.h"

// Sub-packets expected from the gauge chain. A packet that doesn't match is
// dropped, because channels are identified only by position: one missing
// gauge would otherwise shift every later value into the wrong column.
// Change these if a device is added to or removed from the chain.
#define ISP2_EXPECT_LC1  2
#define ISP2_AUX_GAUGES  4    // the two MTX-D gauges only
#define ISP2_AUX_ALL     8    // plus the SSI-4 Plus

struct EngineData {
  float afr, afr1;    // 0 = no reading (warming up, calibrating, free air, error)
  float rpm;
  float vss;          // mph
  float map;          // inHg, negative = vacuum
  float oilp;         // psi
  float coolant;      // °F, from the MTX-D oil gauge: this is oil temperature
};

class Isp2Parser {
public:
  uint8_t  auxCount = 0, lc1Count = 0;
  uint32_t goodCount = 0;
  uint32_t badFrames = 0;    // damaged in transit
  uint32_t badLayout = 0;    // intact, but not the expected devices
  uint16_t rawAux[8] = {};
  EngineData engine = {};

  // Feed one byte. Returns true when it completes an accepted packet,
  // which leaves the new values in `engine`.
  bool feed(uint8_t b, uint32_t nowMs) {
    // A payload that stalls means the cable came off or bytes were lost
    if (state == PAYLOAD && nowMs - lastByte > ISP2_TIMEOUT_MS) state = SYNC_HIGH;
    lastByte = nowMs;

    // Only header bytes have the top bit set. One inside a payload means
    // bytes were lost, so drop the packet and treat this byte as a new header.
    if (state == PAYLOAD && (b & 0x80)) {
      badFrames++;
      state = SYNC_HIGH;
    }

    switch (state) {
      case SYNC_HIGH:
        if ((b & ISP2_H_SYNC_MASK) == ISP2_H_SYNC_MASK) {
          header = b;
          state = SYNC_LOW;
        }
        return false;

      case SYNC_LOW:
        if ((b & ISP2_L_SYNC_MASK) == ISP2_L_SYNC_MASK) {
          words = ((header & 0x01) << 7) | (b & 0x7F);
          count = 0;
          state = (words > 0 && words <= ISP2_MAX_WORDS) ? PAYLOAD : SYNC_HIGH;
        } else {
          state = SYNC_HIGH;
        }
        return false;

      case PAYLOAD:
        buf[count++] = b;
        if (count < words * 2) return false;
        state = SYNC_HIGH;
        return (header & 0x10) && decode();   // bit 4: data packet, not a reply
    }
    return false;
  }

private:
  enum State { SYNC_HIGH, SYNC_LOW, PAYLOAD };
  State    state = SYNC_HIGH;
  uint8_t  header = 0;
  uint8_t  buf[ISP2_MAX_WORDS * 2] = {};
  int      words = 0, count = 0;
  uint32_t lastByte = 0;

  bool decode() {
    uint8_t aux = 0, lc1 = 0;
    float afr[ISP2_EXPECT_LC1] = {};

    for (int w = 0; w < words; w++) {
      uint8_t hi = buf[w * 2], lo = buf[w * 2 + 1];
      if (hi & ISP2_LC1_FLAG) {
        int func = (hi >> 2) & 0x07;
        int mult = ((hi & 0x01) << 7) | (lo & 0x7F);
        if (++w >= words) break;
        int lambda = ((buf[w * 2] & 0x3F) << 7) | (buf[w * 2 + 1] & 0x7F);
        // Only func 0 is lambda. 1 = O2 percent, which run through the AFR
        // formula reads as a false rich. 2-6 = calibrating, warming, error.
        if (lc1 < ISP2_EXPECT_LC1)
          afr[lc1] = (func == 0) ? (lambda + 500) * (float)mult / 10000.0f : 0.0f;
        lc1++;
      } else {
        if (aux < 8) rawAux[aux] = ((hi & 0x07) << 7) | (lo & 0x7F);
        aux++;
      }
    }
    auxCount = aux;
    lc1Count = lc1;

    if ((aux != ISP2_AUX_GAUGES && aux != ISP2_AUX_ALL) || lc1 != ISP2_EXPECT_LC1) {
      badLayout++;
      return false;
    }
    goodCount++;
    engine.oilp    = AUX_OILP_PSI(rawAux[0]);
    engine.coolant = AUX_COOLANT_F(rawAux[1]);
    engine.rpm     = AUX_RPM(rawAux[2]);
    engine.map     = AUX_MAP_INHG(rawAux[3]);
    engine.vss     = (aux == ISP2_AUX_ALL) ? AUX_VSS_MPH(rawAux[4]) : 0.0f;
    engine.afr     = afr[0];
    engine.afr1    = afr[1];
    return true;
  }
};

#endif // AB_ISP2_PARSER_H
