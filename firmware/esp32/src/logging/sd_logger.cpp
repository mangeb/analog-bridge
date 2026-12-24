/**
 *  Analog Bridge — SD Logger Implementation
 *
 *  Every function here except the two getters must be called from the logger
 *  task only: the file object is not safe to share between tasks.
 */
#include "sd_logger.h"
#include "config.h"
#include <SPI.h>
#include <SD.h>

static File logFile;
static char logFilename[24] = "";
static volatile unsigned long logRowCount = 0;
static uint8_t sdErrorCount = 0;
static unsigned long lastFlush = 0;

static const char CSV_HEADER[] =
  "time,lat,lon,speed,alt,dir,sats,accx,accy,accz,rotx,roty,rotz,magx,magy,magz,imuTemp,afr,afr1,vss,map,oilp,coolant,gpsStale,keyframe,isp2Stale,rpm\r\n"
  "(s),(deg),(deg),(mph),(ft),(deg),(#),(g),(g),(g),(dps),(dps),(dps),(uT),(uT),(uT),(C),(afr),(afr),(mph),(inHgVac),(psig),(F),(flag),(#),(flag),(rpm)\r\n";

// Format degE7 as decimal degrees, keeping all 7 digits
static void formatDegE7(char *out, size_t len, long degE7) {
  unsigned long a = degE7 < 0 ? -(unsigned long)degE7 : (unsigned long)degE7;
  snprintf(out, len, "%s%lu.%07lu", degE7 < 0 ? "-" : "", a / 10000000UL, a % 10000000UL);
}

// Same columns, in the same order, as the Mega firmware
static int formatRow(char *out, size_t len, const SensorData &d, float now, uint16_t keyframe) {
  char lat[16], lon[16];
  formatDegE7(lat, sizeof(lat), d.lat);
  formatDegE7(lon, sizeof(lon), d.lon);
  return snprintf(out, len,
    "%.3f,%s,%s,%.2f,%.2f,%.2f,%u,"
    "%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.1f,"
    "%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%d,%u,%d,%.0f\r\n",
    now, lat, lon, d.speed, d.alt, d.dir, d.satellites,
    d.accx, d.accy, d.accz, d.rotx, d.roty, d.rotz, d.magx, d.magy, d.magz, d.imuTemp,
    d.afr, d.afr1, d.vss, d.map, d.oilp, d.coolant,
    d.gpsStale ? 1 : 0, keyframe, d.isp2Stale ? 1 : 0, d.rpm);
}

static bool writeAll(const char *s, size_t len) {
  return logFile.write((const uint8_t *)s, len) == len;
}

//----------------------------------------------------------------
// Public API
//----------------------------------------------------------------

void sdInit() {
  pinMode(SD_CS_PIN, OUTPUT);
  digitalWrite(SD_CS_PIN, HIGH);
  SPI.begin(SD_CLK_PIN, SD_MISO_PIN, SD_MOSI_PIN, SD_CS_PIN);
  Serial.println("INF: SD SPI initialized");
}

bool sdOpenLogFile(const char* filenameBase, const char* dateStr) {
  // Remount every time, in case the card was swapped since the last recording
  SD.end();
  if (!SD.begin(SD_CS_PIN)) {
    Serial.println("ERR: SD card failed or not present");
    return false;
  }

  // The ESP32 SD library only accepts paths that start with a slash
  char fname[sizeof(logFilename)];
  int index = 0;
  do {
    snprintf(fname, sizeof(fname), "/%s_%d.csv", filenameBase, index++);
  } while (SD.exists(fname) && index < 1000);

  logFile = SD.open(fname, FILE_WRITE);
  if (!logFile) {
    Serial.printf("ERR: Can't create %s\n", fname);
    return false;
  }

  strlcpy(logFilename, fname + 1, sizeof(logFilename));
  logRowCount = 0;
  sdErrorCount = 0;

  bool ok = true;
  if (dateStr && dateStr[0]) {
    ok = writeAll(dateStr, strlen(dateStr)) && writeAll("\r\n", 2);
  }
  ok = ok && writeAll(CSV_HEADER, sizeof(CSV_HEADER) - 1);
  logFile.flush();
  lastFlush = millis();
  if (!ok) {
    Serial.println("ERR: SD card won't accept data (full or damaged?)");
    logFile.close();
  }
  return ok;
}

bool sdWriteRow(const SensorData &data, float elapsedSec, uint16_t keyframe) {
  if (!logFile) return false;

  char row[320];
  int len = formatRow(row, sizeof(row), data, elapsedSec, keyframe);
  if (len <= 0 || len >= (int)sizeof(row)) return true;  // drop an oversized row

  if (writeAll(row, len)) {
    logRowCount = logRowCount + 1;
    sdErrorCount = 0;
  } else {
    sdErrorCount++;
    Serial.printf("ERR: SD write fail #%d\n", sdErrorCount);
    if (sdErrorCount >= SD_MAX_ERRORS) {
      Serial.println("ERR: SD card failed, stopping recording");
      return false;
    }
  }

  if (millis() - lastFlush > FLUSH_INTERVAL) {
    logFile.flush();
    lastFlush = millis();
  }
  return true;
}

void sdCloseLogFile() {
  if (logFile) logFile.close();   // writes out whatever is buffered
}

const char* sdGetFilename() {
  return logFilename;
}

unsigned long sdGetRowCount() {
  return logRowCount;
}
