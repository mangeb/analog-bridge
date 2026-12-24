/**
 *  Analog Bridge — Ignition Sense
 *
 *  Watches the fused 12 V feed so the log file can be closed when the key
 *  goes off. Plain C++ apart from ignitionReadVolts().
 */
#ifndef AB_IGNITION_H
#define AB_IGNITION_H

#include <stdint.h>

enum IgnEvent { IGN_NONE, IGN_WENT_ON, IGN_WENT_OFF };

class IgnitionMonitor {
public:
  // Feed one reading per poll. Reports each change once.
  // Starts as "off" without an event, so a box running from USB alone, or
  // with the sense wire missing, can still record.
  IgnEvent update(float volts, float onVolts, float offVolts,
                  uint16_t onSamples, uint16_t offSamples) {
    lastVolts = volts;
    if (on) {
      run = (volts < offVolts) ? run + 1 : 0;
      if (run >= offSamples) { on = false; run = 0; return IGN_WENT_OFF; }
    } else {
      run = (volts > onVolts) ? run + 1 : 0;
      if (run >= onSamples) { on = true; run = 0; return IGN_WENT_ON; }
    }
    return IGN_NONE;
  }
  bool  isOn()  const { return on; }
  float volts() const { return lastVolts; }

private:
  volatile bool  on = false;
  volatile float lastVolts = 0;
  uint16_t run = 0;
};

void  ignitionInit();
float ignitionReadVolts();

#endif // AB_IGNITION_H
