/**
 *  Analog Bridge — GPS Implementation
 *
 *  Ported from AVR analog-bridge.ino lines 390-712.
 *  Changes from AVR:
 *    - TinyGPS++ replaces NeoGPS (ESP32 compatible, simpler API)
 *    - HardwareSerial(1) with explicit pins
 *    - UBX commands stored as plain const arrays (no PROGMEM needed)
 *    - No pgm_read_byte() — direct array access
 *    - Lat/lon stored as degE7 (int32) for CSV compatibility with AVR logs
 */
#include "gps.h"
#include "config.h"
#include <TinyGPSPlus.h>
#include <sys/time.h>
#include <HardwareSerial.h>
#include <time.h>

static HardwareSerial gpsSerial(GPS_UART_NUM);
static TinyGPSPlus gps;
static bool firstFix = false;
static unsigned long lastFixMs = 0;
static bool atFastBaud = false;
static volatile bool reconfigRequested = false;

// Read by the logger task while the GPS task writes them
static char filenameBuf[16] = "CLOG";
static char dateBuf[24] = "";
static portMUX_TYPE nameMux = portMUX_INITIALIZER_UNLOCKED;

//----------------------------------------------------------------
// UBX GPS configuration commands (no PROGMEM needed on ESP32)
//----------------------------------------------------------------

// Set navigation measurement rate to 200ms (5Hz)
static const uint8_t UBX_CFG_RATE_5HZ[] = {
  0xB5, 0x62,             // UBX sync chars
  0x06, 0x08,             // Class: CFG, ID: RATE
  0x06, 0x00,             // Payload length: 6 bytes
  0xC8, 0x00,             // measRate = 200ms (0x00C8)
  0x01, 0x00,             // navRate  = 1 cycle
  0x01, 0x00,             // timeRef  = UTC (1)
  0xDE, 0x6A              // Checksum
};

// Set UART1 baud rate to 115200
static const uint8_t UBX_CFG_PRT_115200[] = {
  0xB5, 0x62,             // UBX sync chars
  0x06, 0x00,             // Class: CFG, ID: PRT
  0x14, 0x00,             // Payload length: 20 bytes
  0x01,                   // portID = UART1
  0x00,                   // reserved
  0x00, 0x00,             // txReady (disabled)
  0xD0, 0x08, 0x00, 0x00, // mode: 8N1
  0x00, 0xC2, 0x01, 0x00, // baudRate = 115200
  0x07, 0x00,             // inProtoMask: UBX + NMEA + RTCM
  0x03, 0x00,             // outProtoMask: UBX + NMEA
  0x00, 0x00,             // flags
  0x00, 0x00,             // reserved
  0xC0, 0x7E              // Checksum
};

static void sendUBX(const uint8_t *cmd, size_t len) {
  for (size_t i = 0; i < len; i++) {
    gpsSerial.write(cmd[i]);
  }
}

//----------------------------------------------------------------
// Public API
//----------------------------------------------------------------

// True once "$G" (the start of an NMEA sentence) arrives at the current baud
static bool gpsHeard(unsigned long timeoutMs) {
  bool dollar = false;
  unsigned long start = millis();
  while (millis() - start < timeoutMs) {
    while (gpsSerial.available() > 0) {
      char c = gpsSerial.read();
      if (dollar && c == 'G') return true;
      dollar = (c == '$');
    }
    delay(5);
  }
  return false;
}

void gpsInit() {
  gpsSerial.setRxBufferSize(GPS_RX_BUFFER);   // must come before begin()
  gpsSerial.begin(GPS_BAUD_INIT, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);
}

// Switch the module from 9600 to 115200 baud and ask for 5 Hz. If it never
// answers at 115200 (its RX wire is missing, so it can't hear us), go back to
// 9600 baud and use the 1 Hz it sends there. Takes up to 6 s.
void gpsConfigure() {
  atFastBaud = false;
  for (int attempt = 0; attempt < 2; attempt++) {
    gpsSerial.updateBaudRate(GPS_BAUD_INIT);
    delay(50);
    sendUBX(UBX_CFG_PRT_115200, sizeof(UBX_CFG_PRT_115200));
    gpsSerial.flush();
    delay(50);

    gpsSerial.updateBaudRate(GPS_BAUD_FAST);
    delay(50);
    sendUBX(UBX_CFG_RATE_5HZ, sizeof(UBX_CFG_RATE_5HZ));
    gpsSerial.flush();
    delay(50);

    // Text received before the switch would pass for an answer
    while (gpsSerial.available() > 0) gpsSerial.read();
    if (gpsHeard(1500)) {
      atFastBaud = true;
      Serial.println("INF: GPS OK, 115200 baud, 5Hz requested");
      return;
    }
  }

  gpsSerial.updateBaudRate(GPS_BAUD_INIT);
  Serial.println("INF: GPS silent at 115200, trying 9600");
  if (gpsHeard(2500)) {
    Serial.println("WRN: GPS ignores commands, using 9600 baud (check wire GPIO17 to GPS RX)");
  } else {
    Serial.println("ERR: No GPS data (check wire GPS TX to GPIO18)");
  }
}

void gpsRequestReconfigure() { reconfigRequested = true; }
bool gpsIsFast() { return atFastBaud; }

static bool clockSet = false;

bool gpsRead(SensorData &data) {
  if (reconfigRequested) {
    reconfigRequested = false;
    gpsConfigure();
  }

  bool fresh = false;
  while (gpsSerial.available() > 0) {
    if (!gps.encode(gpsSerial.read())) continue;
    if (!gps.location.isUpdated() || !gps.location.isValid()) continue;

    fresh = true;
    firstFix = true;
    lastFixMs = millis();

    // Store as degE7 for CSV compatibility with AVR logs
    data.lat = (long)(gps.location.lat() * 1e7);
    data.lon = (long)(gps.location.lng() * 1e7);
    data.speed = gps.speed.mph();
    data.alt   = gps.altitude.feet();
    data.dir   = gps.course.deg();
    data.satellites = gps.satellites.value();

    if (gps.time.isValid() && gps.date.isValid() && gps.date.year() >= 2020) {
      // Shift to local time through the epoch, so the date rolls over too
      struct tm t = {};
      t.tm_year = gps.date.year() - 1900;
      t.tm_mon  = gps.date.month() - 1;
      t.tm_mday = gps.date.day();
      t.tm_hour = gps.time.hour() + UTC_OFFSET;
      t.tm_min  = gps.time.minute();
      t.tm_sec  = gps.time.second();
      time_t local = mktime(&t);   // normalizes the fields. The ESP32's time zone is UTC
      if (!clockSet) {
        // Gives the log files real dates, in local time as cards expect
        struct timeval tv = { local, 0 };
        settimeofday(&tv, nullptr);
        clockSet = true;
      }

      char date[sizeof(dateBuf)], name[sizeof(filenameBuf)];
      strftime(date, sizeof(date), "%d/%m/%y %H:%M:%S", &t);
      strftime(name, sizeof(name), "%d%H%M", &t);
      portENTER_CRITICAL(&nameMux);
      memcpy(dateBuf, date, sizeof(dateBuf));
      memcpy(filenameBuf, name, sizeof(filenameBuf));
      portEXIT_CRITICAL(&nameMux);
    }

#ifdef GPS_DEBUG
    Serial.printf("GPS: %.7f, %.7f  %.1f mph  %d sats\n",
      gps.location.lat(), gps.location.lng(),
      gps.speed.mph(), gps.satellites.value());
#endif
  }
  return fresh;
}

bool gpsHasFix() {
  return firstFix;
}

void gpsGetNames(char *filename, size_t filenameLen, char *date, size_t dateLen) {
  char f[sizeof(filenameBuf)], d[sizeof(dateBuf)];
  portENTER_CRITICAL(&nameMux);
  memcpy(f, filenameBuf, sizeof(f));
  memcpy(d, dateBuf, sizeof(d));
  portEXIT_CRITICAL(&nameMux);
  strlcpy(filename, f, filenameLen);
  strlcpy(date, d, dateLen);
}

unsigned long gpsGetLastFixTime() {
  return lastFixMs;
}
