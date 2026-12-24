/**
 *  Analog Bridge — GPS (u-blox) Module
 *
 *  Uses TinyGPS++ (replaces NeoGPS from AVR — better ESP32 compatibility).
 *  Auto-configures u-blox to 115200 baud + 5Hz at boot via UBX commands.
 */
#ifndef AB_GPS_H
#define AB_GPS_H

#include <stddef.h>
#include "sensor_data.h"

// Open UART1. Call from setup().
void gpsInit();

// Find the module's baud rate and ask for 5 Hz. Blocks for up to 6 s, so it
// runs in the GPS task, not in setup().
void gpsConfigure();

// Ask the GPS task to run gpsConfigure() again. Safe from any task.
void gpsRequestReconfigure();

// Parse received bytes. Returns true if `data` got a new position.
// Call from the GPS task only.
bool gpsRead(SensorData &data);

// True when running at 115200 baud and 5 Hz, false at 9600 and 1 Hz
bool gpsIsFast();

// Returns true after first valid fix
bool gpsHasFix();

// Copy the log file base name (DDHHMM, or CLOG without a fix) and local date
void gpsGetNames(char *filename, size_t filenameLen, char *date, size_t dateLen);

// Get millis() of last valid fix
unsigned long gpsGetLastFixTime();

#endif // AB_GPS_H
