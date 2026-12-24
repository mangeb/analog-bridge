/**
 *  Analog Bridge — Ignition Sense ADC reading
 */
#include "ignition.h"
#include "config.h"
#include <Arduino.h>

void ignitionInit() {
  analogSetPinAttenuation(IGN_SENSE_PIN, ADC_11db);  // up to about 3.1 V
}

float ignitionReadVolts() {
  return analogReadMilliVolts(IGN_SENSE_PIN) / 1000.0f * IGN_DIVIDER;
}
