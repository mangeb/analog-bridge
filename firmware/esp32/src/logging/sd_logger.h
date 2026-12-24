/**
 *  Analog Bridge — SD Card Logger Module
 *
 *  CSV logging to SD card with periodic flush and error recovery.
 *  Same 27-column format as the Mega firmware for analysis tool compatibility.
 */
#ifndef AB_SD_LOGGER_H
#define AB_SD_LOGGER_H

#include "sensor_data.h"

// Initialize SPI and SD card hardware.
void sdInit();

// Mount the card, again if it was mounted before, in case it was swapped.
bool sdMount();

// Open a new log file. Returns true if successful.
bool sdOpenLogFile(const char* filenameBase, const char* dateStr);

// Write one CSV row. `keyframe` is the marker number, or 0 for a normal row.
// Returns false if recording should stop (SD_MAX_ERRORS failed writes in a row).
bool sdWriteRow(const SensorData &data, float elapsedSec, uint16_t keyframe);

// Close the current log file and flush.
void sdCloseLogFile();

// Get current log info
const char* sdGetFilename();
unsigned long sdGetRowCount();

#endif // AB_SD_LOGGER_H
