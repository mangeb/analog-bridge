/**
 *  Analog Bridge — Automotive Datalogger
 *  1969 Chevrolet Nova, 454 BBC
 *
 *  Logs GPS, 9-axis IMU, and engine data to SD card at 12.5 Hz.
 *  Designed for Arduino Mega 2560 (also compiles for Uno with reduced I/O).
 *
 *  Hardware:
 *    - u-blox GPS module on Serial1 (9600 default, configurable to 115200/5Hz)
 *    - MPU9250 9-axis IMU on I2C (accelerometer, gyroscope, magnetometer, temp)
 *    - Innovate Motorsports ISP2 daisy-chain on Serial2 (19200 baud):
 *        MTX-D oil gauge:   oil pressure, temperature
 *        LC-2 and DLG-1:    wideband AFR x2
 *        MTX-D boost gauge: RPM, manifold vacuum
 *        SSI-4 Plus:        VSS on input 1, inputs 2-4 unused (optional)
 *    - SD card on SPI (CS pin 53 Mega / 10 Uno)
 *    - Momentary button (pin 2) to start/stop recording
 *    - LED indicator (pin 3) — solid after GPS fix, blinks while recording
 *
 *  Serial commands (115200 baud, type '?' for help):
 *    r/s  start/stop recording    k  insert keyframe marker
 *    d    toggle live debug        p  sensor snapshot
 *    v    system status            i  ISP2 diagnostics
 *    c    calibrate accelerometer  m  calibrate magnetometer
 *    C    show IMU calibration     E  erase EEPROM calibration
 *    g    reconfigure GPS (115200 baud + 5Hz)
 *
 *  GPS: auto-configured at boot to 115200 baud + 5Hz (u-blox resets on power
 *       cycle, so we always reconfigure). Use 'g' to reconfigure after the GPS
 *       module is power-cycled without rebooting the Mega.
 *
 *  Button: short press (<1s) = start/stop recording
 *          long press  (>1s) = keyframe marker (triple-blink confirms)
 *
 *  IMU Calibration:
 *    Gyroscope  — auto-zeroed every boot (~2.5s, car must be stationary).
 *                 256 samples averaged; bias subtracted from all readings.
 *    Accel 'c'  — place sensor on level surface, hold perfectly still.
 *                 Measures X/Y/Z offset (expects 0g, 0g, 1g at rest).
 *                 Saved to EEPROM. Re-run after re-mounting the board.
 *    Mag   'm'  — slowly tumble the sensor through ALL orientations for 15s.
 *                 Computes hard-iron (offset) and soft-iron (scale) correction
 *                 so the mag readings form a centered sphere instead of an
 *                 offset ellipsoid. Saved to EEPROM.
 *    View  'C'  — prints gyro bias, accel bias, mag bias/scale, axis remap.
 *    Erase 'E'  — wipes EEPROM calibration; reverts to uncalibrated defaults.
 *
 *  Axis remapping (compile-time #defines):
 *    Maps chip X/Y/Z to car Forward/Right/Down (SAE convention).
 *    Change AXIS_FWD_IDX/SIGN, AXIS_RIGHT_IDX/SIGN, AXIS_DOWN_IDX/SIGN
 *    when the sensor board is mounted at a different orientation.
 *
 *  CSV output (27 columns):
 *    time, lat, lon, speed, alt, dir, sats,
 *    accx/y/z, rotx/y/z, magx/y/z, imuTemp,
 *    afr, afr1, vss, map, oilp, coolant, gpsStale, keyframe, isp2Stale, rpm
 *
 *  Repository: github.com/mangeb/analog-bridge
 */
#define FW_VERSION "1.3.2"

#include <SPI.h>
#include <SD.h>
#include <NMEAGPS.h>
#include <GPSport.h>

//------------------------------------------------------------
// Check that the config files are set up properly

#if !defined( NMEAGPS_PARSE_RMC )
  #error You must uncomment NMEAGPS_PARSE_RMC in NMEAGPS_cfg.h!
#endif

#if !defined( GPS_FIX_TIME )
  #error You must uncomment GPS_FIX_TIME in GPSfix_cfg.h!
#endif

#if !defined( GPS_FIX_LOCATION )
  #error You must uncomment GPS_FIX_LOCATION in GPSfix_cfg.h!
#endif

#if !defined( GPS_FIX_SPEED )
  #error You must uncomment GPS_FIX_SPEED in GPSfix_cfg.h!
#endif

#if !defined( GPS_FIX_SATELLITES )
  #error You must uncomment GPS_FIX_SATELLITES in GPSfix_cfg.h!
#endif

#ifdef NMEAGPS_INTERRUPT_PROCESSING
  #error You must *NOT* define NMEAGPS_INTERRUPT_PROCESSING in NMEAGPS_cfg.h!
#endif

#include <Wire.h>
#include <EEPROM.h>
#include <FaBo9Axis_MPU9250.h>

//----------------------------------------------------------------
// IMU Calibration — stored in EEPROM, loaded at boot
// Run 'c' (accel) or 'm' (mag) via serial to calibrate.
// Run 'C' to view current values, 'E' to erase and reset.
//----------------------------------------------------------------
#define CAL_EEPROM_ADDR  0        // EEPROM start address for calibration block
#define CAL_MAGIC        0xAB01   // "Analog Bridge" magic — increment to invalidate old data
#define GYRO_CAL_SAMPLES 256      // samples to average for gyro zero (at boot, ~2.5s)

struct IMUCalibration {
  uint16_t magic;                 // must match CAL_MAGIC or struct is ignored
  // Gyro bias (auto-zeroed every boot — NOT stored in EEPROM)
  // kept here for runtime convenience
  float gyroBias[3];              // dps offset (subtracted from raw)
  // Accelerometer offset — zeroed on level surface, 'c' command
  float accelBias[3];             // g offset (subtracted from raw)
  // Magnetometer hard-iron offset — min/max tumble cal, 'm' command
  float magBias[3];               // uT offset (subtracted from raw)
  // Magnetometer soft-iron scale — normalizes to sphere
  float magScale[3];              // multiplier per axis (nominally 1.0)
};
static IMUCalibration cal = {};

// Load calibration from EEPROM; returns true if valid data found
static bool loadCalibration() {
  EEPROM.get(CAL_EEPROM_ADDR, cal);
  if (cal.magic != CAL_MAGIC) {
    // No valid data — zero everything
    memset(&cal, 0, sizeof(cal));
    cal.magScale[0] = cal.magScale[1] = cal.magScale[2] = 1.0f;
    return false;
  }
  // Gyro bias is always re-zeroed at boot, don't trust EEPROM value
  cal.gyroBias[0] = cal.gyroBias[1] = cal.gyroBias[2] = 0.0f;
  return true;
}

// Save calibration to EEPROM (writes only changed bytes)
static void saveCalibration() {
  cal.magic = CAL_MAGIC;
  EEPROM.put(CAL_EEPROM_ADDR, cal);
}

// Erase calibration — reset to factory defaults
static void eraseCalibration() {
  memset(&cal, 0, sizeof(cal));
  cal.magScale[0] = cal.magScale[1] = cal.magScale[2] = 1.0f;
  cal.magic = 0;  // invalidate
  EEPROM.put(CAL_EEPROM_ADDR, cal);
}

//----------------------------------------------------------------
// IMU axis remapping — maps chip orientation to car orientation
// Change these when the sensor board is mounted differently.
// Convention: X = forward, Y = right, Z = down (SAE / vehicle dynamics)
// Sign: +X = forward, +Y = right, +Z = down
//
// Default assumes chip X = car forward, Y = car right, Z = car down
// If your board is rotated, swap/negate axes here. Examples:
//   Chip rotated 90° CW (looking down): fwd=+chipY, right=-chipX, down=+chipZ
//   Chip upside-down:                   fwd=+chipX, right=+chipY, down=-chipZ
//----------------------------------------------------------------
// Each define: (source_array_index, sign)
// Index: 0=chipX, 1=chipY, 2=chipZ
#define AXIS_FWD_IDX    0       // which chip axis is car-forward
#define AXIS_FWD_SIGN   1.0f    // +1 or -1
#define AXIS_RIGHT_IDX  1       // which chip axis is car-right
#define AXIS_RIGHT_SIGN 1.0f
#define AXIS_DOWN_IDX   2       // which chip axis is car-down
#define AXIS_DOWN_SIGN  1.0f

//----------------------------------------------------------------
// ISP2 Serial port
// Mega: hardware Serial2 (RX=17, TX=16)
// Uno:  AltSoftSerial (RX=8, TX=9, claims PWM on pin 10)
//----------------------------------------------------------------
#if defined(__AVR_ATmega2560__) || defined(__AVR_ATmega1280__)
  #define isp2Serial Serial2
#else
  #include <AltSoftSerial.h>
  AltSoftSerial isp2Serial;
#endif

//----------------------------------------------------------------
// Buffered receive ports
// The Arduino core gives each UART a 64-byte receive buffer. GPS at 115200
// fills that in 5.5 ms and ISP2 in about 290 ms, so any SD write, debug print
// or LED delay longer than that loses bytes. A 1 kHz timer interrupt moves
// received bytes into larger buffers, whatever the main loop is doing.
// It uses Timer0 compare A; millis() uses the overflow and is unaffected.
//----------------------------------------------------------------
template <uint16_t SIZE>
class BufferedPort : public Stream {
public:
  explicit BufferedPort(Stream &source) : src(source) {}

  // Called from the timer interrupt only
  void pump() {
    while (src.available() > 0) {
      uint8_t b = src.read();
      uint16_t next = (head + 1) % SIZE;
      if (next == tail) { if (dropped < 0xFFFF) dropped++; }
      else { buf[head] = b; head = next; }
    }
  }

  int available() override {
    uint8_t sreg = SREG; cli();
    uint16_t n = (SIZE + head - tail) % SIZE;
    SREG = sreg;
    return n;
  }
  int read() override {
    uint8_t sreg = SREG; cli();
    int c = -1;
    if (head != tail) { c = buf[tail]; tail = (tail + 1) % SIZE; }
    SREG = sreg;
    return c;
  }
  int peek() override {
    uint8_t sreg = SREG; cli();
    int c = (head != tail) ? buf[tail] : -1;
    SREG = sreg;
    return c;
  }
  size_t write(uint8_t b) override { return src.write(b); }
  using Print::write;

  uint16_t droppedBytes() {
    uint8_t sreg = SREG; cli();
    uint16_t n = dropped;
    SREG = sreg;
    return n;
  }

private:
  Stream &src;
  uint8_t buf[SIZE];
  volatile uint16_t head = 0, tail = 0, dropped = 0;
};

#if defined(__AVR_ATmega2560__) || defined(__AVR_ATmega1280__)
  static BufferedPort<768> gpsRx(gpsPort);    // ~320 ms of full 5 Hz NMEA
  static BufferedPort<256> isp2Rx(isp2Serial);
  #define SERIAL_PUMP 1
  ISR(TIMER0_COMPA_vect) {
    gpsRx.pump();
    isp2Rx.pump();
  }
  static void startSerialPump() {
    OCR0A = 0x80;
    TIMSK0 |= _BV(OCIE0A);
  }
#else
  // Uno: not enough SRAM for the buffers, read the ports directly
  #define gpsRx  gpsPort
  #define isp2Rx isp2Serial
  static void startSerialPump() {}
#endif

//----------------------------------------------------------------
// SD card SPI chip select
// Mega: MOSI-51, MISO-50, CLK-52, CS-53
// Uno:  MOSI-11, MISO-12, CLK-13, CS-10
//----------------------------------------------------------------

#if defined(__AVR_ATmega2560__) || defined(__AVR_ATmega1280__)
  const int SD_CS_PIN = 53;
  const int SD_CS_PIN_ALT = 10;   // the CarDuino sketches used pin 10 on every board
#else
  const int SD_CS_PIN = 10;
#endif

//----------------------------------------------------------------
// IMU (MPU9250 9-axis + magnetometer)
//----------------------------------------------------------------
FaBo9Axis mpu9250;

//----------------------------------------------------------------
// IMU Calibration procedures
// calibrateGyro:  auto-zero at every boot (average 256 samples, ~2.5s)
// calibrateAccel: serial 'c' — level surface, saves to EEPROM
// calibrateMag:   serial 'm' — tumble 15s, saves to EEPROM
//----------------------------------------------------------------

// Gyro auto-zero: average GYRO_CAL_SAMPLES readings at boot.
// MUST be called while the car is stationary!
// Takes ~2.5s at default sample rate (10ms between reads).
static void calibrateGyro() {
  float sum[3] = {0, 0, 0};

  DEBUG_PORT.print(F("INF: Gyro zero — hold still ("));
  DEBUG_PORT.print(GYRO_CAL_SAMPLES);
  DEBUG_PORT.print(F(" samples)..."));

  for (int i = 0; i < GYRO_CAL_SAMPLES; i++) {
    uint8_t buf[6];
    Wire.beginTransmission(MPU9250_SLAVE_ADDRESS);
    Wire.write(0x43);  // GYRO_XOUT_H register
    Wire.endTransmission(false);
    Wire.requestFrom((uint8_t)MPU9250_SLAVE_ADDRESS, (uint8_t)6);
    for (uint8_t j = 0; j < 6 && Wire.available(); j++) {
      buf[j] = Wire.read();
    }
    int16_t gx = ((int16_t)buf[0] << 8) | buf[1];
    int16_t gy = ((int16_t)buf[2] << 8) | buf[3];
    int16_t gz = ((int16_t)buf[4] << 8) | buf[5];
    sum[0] += (float)gx / 131.0;
    sum[1] += (float)gy / 131.0;
    sum[2] += (float)gz / 131.0;
    delay(10);
  }

  cal.gyroBias[0] = sum[0] / GYRO_CAL_SAMPLES;
  cal.gyroBias[1] = sum[1] / GYRO_CAL_SAMPLES;
  cal.gyroBias[2] = sum[2] / GYRO_CAL_SAMPLES;

  DEBUG_PORT.println(F(" done"));
  DEBUG_PORT.print(F("INF: Gyro bias: "));
  DEBUG_PORT.print(cal.gyroBias[0], 3); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.gyroBias[1], 3); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.gyroBias[2], 3); DEBUG_PORT.println(F(" dps"));
}

// Accel calibration: average samples on a level surface.
// At rest the sensor should read (0, 0, 1g). We compute the offset
// so that after subtraction we get exactly (0, 0, 1g).
// Stored in EEPROM so it survives power cycles.
static void calibrateAccel() {
  const int N = 256;
  float sum[3] = {0, 0, 0};

  DEBUG_PORT.print(F("INF: Accel cal — place level, hold still ("));
  DEBUG_PORT.print(N);
  DEBUG_PORT.print(F(" samples)..."));

  for (int i = 0; i < N; i++) {
    uint8_t buf[6];
    Wire.beginTransmission(MPU9250_SLAVE_ADDRESS);
    Wire.write(MPU9250_ACCEL_XOUT_H);
    Wire.endTransmission(false);
    Wire.requestFrom((uint8_t)MPU9250_SLAVE_ADDRESS, (uint8_t)6);
    for (uint8_t j = 0; j < 6 && Wire.available(); j++) {
      buf[j] = Wire.read();
    }
    int16_t ax = ((int16_t)buf[0] << 8) | buf[1];
    int16_t ay = ((int16_t)buf[2] << 8) | buf[3];
    int16_t az = ((int16_t)buf[4] << 8) | buf[5];
    sum[0] += (float)ax / 16384.0;
    sum[1] += (float)ay / 16384.0;
    sum[2] += (float)az / 16384.0;
    delay(10);
  }

  // At rest, Z axis should read +1g (sensor facing up) or -1g (facing down).
  // We subtract the expected value so the bias represents the error only.
  cal.accelBias[0] = sum[0] / N;         // expect 0g
  cal.accelBias[1] = sum[1] / N;         // expect 0g
  cal.accelBias[2] = sum[2] / N - 1.0f;  // expect +1g (chip Z-up)

  saveCalibration();
  DEBUG_PORT.println(F(" done, saved to EEPROM"));
  DEBUG_PORT.print(F("INF: Accel bias: "));
  DEBUG_PORT.print(cal.accelBias[0], 4); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.accelBias[1], 4); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.accelBias[2], 4); DEBUG_PORT.println(F(" g"));
}

// Magnetometer calibration: tumble the sensor through all orientations
// for ~15 seconds. Records min/max on each axis to compute hard-iron
// offsets (centering) and soft-iron scale factors (spherify).
// Results stored in EEPROM.
static void calibrateMag() {
  float minV[3] = { 9999,  9999,  9999};
  float maxV[3] = {-9999, -9999, -9999};
  const unsigned long duration = 15000;  // 15 seconds
  unsigned long start = millis();
  int samples = 0;

  DEBUG_PORT.println(F("INF: Mag cal — slowly tumble sensor through all orientations"));
  DEBUG_PORT.println(F("INF: You have 15 seconds. Rotate in all axes..."));

  while (millis() - start < duration) {
    float mx = NAN, my = NAN, mz = NAN;
    mpu9250.readMagnetXYZ(&mx, &my, &mz);
    if (isnan(mx)) { delay(10); continue; }  // no new sample yet

    if (mx < minV[0]) minV[0] = mx;
    if (mx > maxV[0]) maxV[0] = mx;
    if (my < minV[1]) minV[1] = my;
    if (my > maxV[1]) maxV[1] = my;
    if (mz < minV[2]) minV[2] = mz;
    if (mz > maxV[2]) maxV[2] = mz;
    samples++;

    // Progress dot every 2 seconds
    if (samples % 200 == 0) DEBUG_PORT.print('.');

    delay(10);
  }

  DEBUG_PORT.println();
  DEBUG_PORT.print(F("INF: ")); DEBUG_PORT.print(samples); DEBUG_PORT.println(F(" samples collected"));

  // Hard-iron offset = center of the min/max envelope
  cal.magBias[0] = (maxV[0] + minV[0]) / 2.0f;
  cal.magBias[1] = (maxV[1] + minV[1]) / 2.0f;
  cal.magBias[2] = (maxV[2] + minV[2]) / 2.0f;

  // Soft-iron scale: normalize each axis range to the average range
  float range[3];
  range[0] = (maxV[0] - minV[0]) / 2.0f;
  range[1] = (maxV[1] - minV[1]) / 2.0f;
  range[2] = (maxV[2] - minV[2]) / 2.0f;
  float avgRange = (range[0] + range[1] + range[2]) / 3.0f;

  if (avgRange < 1.0f) {
    DEBUG_PORT.println(F("ERR: Mag range too small — did you rotate the sensor?"));
    return;
  }

  cal.magScale[0] = avgRange / range[0];
  cal.magScale[1] = avgRange / range[1];
  cal.magScale[2] = avgRange / range[2];

  saveCalibration();
  DEBUG_PORT.println(F("INF: Mag cal saved to EEPROM"));
  DEBUG_PORT.print(F("INF: Hard-iron: "));
  DEBUG_PORT.print(cal.magBias[0], 1); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.magBias[1], 1); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.magBias[2], 1); DEBUG_PORT.println(F(" uT"));
  DEBUG_PORT.print(F("INF: Soft-iron: "));
  DEBUG_PORT.print(cal.magScale[0], 3); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.magScale[1], 3); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.magScale[2], 3); DEBUG_PORT.println();
}

// Print current calibration values to serial
static void printCalibration() {
  DEBUG_PORT.println(F("--- IMU Calibration ---"));
  bool valid = (cal.magic == CAL_MAGIC);
  DEBUG_PORT.print(F("EEPROM:     ")); DEBUG_PORT.println(valid ? F("VALID") : F("EMPTY (using defaults)"));
  DEBUG_PORT.print(F("Gyro bias:  "));
  DEBUG_PORT.print(cal.gyroBias[0], 3); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.gyroBias[1], 3); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.gyroBias[2], 3); DEBUG_PORT.println(F(" dps (auto-zeroed at boot)"));
  DEBUG_PORT.print(F("Accel bias: "));
  DEBUG_PORT.print(cal.accelBias[0], 4); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.accelBias[1], 4); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.accelBias[2], 4); DEBUG_PORT.println(F(" g"));
  DEBUG_PORT.print(F("Mag bias:   "));
  DEBUG_PORT.print(cal.magBias[0], 1); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.magBias[1], 1); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.magBias[2], 1); DEBUG_PORT.println(F(" uT"));
  DEBUG_PORT.print(F("Mag scale:  "));
  DEBUG_PORT.print(cal.magScale[0], 3); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.magScale[1], 3); DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(cal.magScale[2], 3); DEBUG_PORT.println();
  DEBUG_PORT.print(F("Axis remap: fwd="));
  DEBUG_PORT.print(AXIS_FWD_IDX == 0 ? F("X") : AXIS_FWD_IDX == 1 ? F("Y") : F("Z"));
  DEBUG_PORT.print(AXIS_FWD_SIGN > 0 ? F("+") : F("-"));
  DEBUG_PORT.print(F(" right="));
  DEBUG_PORT.print(AXIS_RIGHT_IDX == 0 ? F("X") : AXIS_RIGHT_IDX == 1 ? F("Y") : F("Z"));
  DEBUG_PORT.print(AXIS_RIGHT_SIGN > 0 ? F("+") : F("-"));
  DEBUG_PORT.print(F(" down="));
  DEBUG_PORT.print(AXIS_DOWN_IDX == 0 ? F("X") : AXIS_DOWN_IDX == 1 ? F("Y") : F("Z"));
  DEBUG_PORT.println(AXIS_DOWN_SIGN > 0 ? F("+") : F("-"));
}

//----------------------------------------------------------------
// GPS (u-blox via NeoGPS)
//----------------------------------------------------------------
static NMEAGPS gps;

//----------------------------------------------------------------
// Debug flags (uncomment to enable at compile time)
//----------------------------------------------------------------
//#define TIMING_DEBUG 1  // +140 bytes SRAM, +750 bytes FLASH
//#define GPS_DEBUG 1
//#define ISP2_DEBUG 1
//#define SERIAL_DEBUG 1  // Print every data row to Serial (high bandwidth)

// Runtime debug toggle (controlled by 'd' serial command)
#define LIVE_DEBUG_DEFAULT  true   // start with live debug ON (set false for install)
static bool liveDebug = LIVE_DEBUG_DEFAULT;

//----------------------------------------------------------------
// Sensor data struct — single source of truth for all readings
//----------------------------------------------------------------
struct SensorData {
  // GPS
  long lat, lon;
  float speed, alt, dir;
  uint8_t satellites;
  bool gpsStale;
  // IMU — accelerometer, gyroscope, magnetometer, temperature
  float accx, accy, accz;
  float rotx, roty, rotz;
  float magx, magy, magz;
  float imuTemp;
  // ISP2 / Engine
  float afr, afr1;
  float rpm, vss, map, oilp, coolant;  // vss = vehicle speed (MPH) from VSS reluctor
};
static SensorData data = {};

// Logging
static File logFile;
static char logFilename[16] = "";       // current log filename for status display
static unsigned long logRowCount = 0;   // rows written in current session
static uint8_t sdErrorCount = 0;        // consecutive flush errors
#define SD_MAX_ERRORS  3                 // auto-stop after this many

// Keyframe — marks a moment of interest in the log (long-press button)
static uint16_t keyframeCount = 0;      // increments each long-press, 0 = no mark
static bool keyframePending = false;     // set true by button handler, cleared by writeToLog

// Timestamps
static unsigned long lastGPS = 0;
static bool isRecording = false;
static unsigned long startRecord = 0;

static bool mpu9250Ready = false;

//----------------------------------------------------------------
// ISP2 Protocol (Innovate Motorsports serial)
//----------------------------------------------------------------
#define ISP2_H_SYNC_MASK  0xA2  // High sync byte: bits 7,5,1 set
#define ISP2_L_SYNC_MASK  0x80  // Low sync byte: bit 7 set
#define ISP2_LC1_FLAG     0x40  // Bit 14 in high byte: LC-1 sub-packet

#define ISP2_MAX_WORDS    16
static byte    isp2Header[2];
static byte    isp2Data[ISP2_MAX_WORDS * 2];
static int     isp2PacketLen   = 0;
static bool    isp2IsData      = false;
static uint8_t isp2AuxCount    = 0;
static uint8_t isp2Lc1Count    = 0;

// ISP2 non-blocking state machine
enum ISP2State { ISP2_SYNC_HIGH, ISP2_SYNC_LOW, ISP2_READING_PAYLOAD };
static ISP2State isp2State      = ISP2_SYNC_HIGH;
static int       isp2BytesRead    = 0;
static int       isp2BytesExpected = 0;
static unsigned long isp2LastByte = 0;     // timestamp of last byte received
#define ISP2_TIMEOUT_MS  200               // resync if payload stalls this long
#define ISP2_STALE_MS    500               // flag engine data after this long without a good packet

// Sub-packets expected from the gauge chain. A packet that doesn't match is
// dropped, because channels are identified only by position: one missing
// gauge would otherwise shift every later value into the wrong column.
// Change these if a device is added to or removed from the chain.
#define ISP2_EXPECT_LC1  2
#define ISP2_AUX_GAUGES  4    // the two MTX-D gauges only
#define ISP2_AUX_ALL     8    // plus the SSI-4 Plus

static unsigned long isp2LastGood  = 0;    // millis() of last accepted packet
static unsigned long isp2GoodCount = 0;
static unsigned int  isp2BadFrames = 0;    // damaged in transit
static unsigned int  isp2BadLayout = 0;    // intact, but not the expected devices
static uint16_t      isp2RawAux[8] = {};   // last raw 10-bit values, for 'i'

// Raw 10-bit value to units. Each scale was fitted to the raw values and the
// displayed values in the 2020-10-11 LogWorks recording from the car.
// The oil and temperature scales match the ranges Innovate lists for the
// MTX-D oil gauge (0-145 psi, 120-280 F).
#define AUX_OILP_PSI(raw)   ((raw) * (145.0 / 1023.0))
#define AUX_COOLANT_F(raw)  (120.0 + (raw) * (160.0 / 1023.0))
#define AUX_RPM(raw)        ((raw) * 10.0)
// Negative = vacuum. Fitted between -20 and 0 inHg only.
#define AUX_MAP_INHG(raw)   ((raw) * 0.11637 - 30.0)

// VSS (Vehicle Speed Sensor) calibration
// Derived from: 235/70R15 tire, 3.73 final drive, 17-tooth reluctor
//   Wheel circumference: 2.23 m (710 mm dia)
//   Driveshaft revs/h @ 100 mph: 269,153
//   VSS frequency @ 100 mph: 269,153 × 17 / 3600 = 1271 Hz
//   Conversion factor: 12.71 Hz per MPH
// SSI-4 frequency mode: 0-1023 maps linearly to 0..SSI4_VSS_FREQ_MAX Hz
// UNVERIFIED: in the 2020-10-11 recording this input only ever read zero, half
// or full scale, so its range in LM Programmer was set far too low then.
// Adjust SSI4_VSS_FREQ_MAX to match your LM Programmer frequency range setting
#define SSI4_VSS_FREQ_MAX  1500.0   // Hz — SSI-4 configured max (adjust to match)
#define VSS_HZ_PER_MPH     12.71    // Hz per MPH for this drivetrain
#define AUX_VSS_MPH(raw)   (((raw) / 1023.0 * SSI4_VSS_FREQ_MAX) / VSS_HZ_PER_MPH)

//----------------------------------------------------------------
// Configuration constants
//----------------------------------------------------------------
#define UTC_OFFSET       -7     // PDT (UTC-7). Change to -8 for PST.
#define GPS_STALE_MS     2000   // mark GPS stale after this many ms without fix
#define FLUSH_INTERVAL   1000   // SD card flush interval (ms)
#define BLINK_INTERVAL   1000   // recording LED blink rate (ms)
#define DEBOUNCE_MS      200    // button debounce time (ms)
#define KEYFRAME_HOLD_MS 1000   // hold button this long for keyframe (ms)
#define NOFIX_MSG_MS     5000   // GPS no-fix message rate limit (ms)
#define SAMPLE_INTERVAL  80     // main loop sample period (ms) = 12.5 Hz

//----------------------------------------------------------------
// UI — button and LED pins
//----------------------------------------------------------------
const int buttonPin = 2;
const int buttonLedPin = 3;

// UBX GPS configuration commands (stored in PROGMEM to save SRAM)
//----------------------------------------------------------------
// Set navigation measurement rate to 200ms (5Hz update rate)
// UBX-CFG-RATE: measRate=200ms, navRate=1 cycle, timeRef=UTC
static const byte UBX_CFG_RATE_5HZ[] PROGMEM = {
  0xB5, 0x62,             // UBX sync chars
  0x06, 0x08,             // Class: CFG, ID: RATE
  0x06, 0x00,             // Payload length: 6 bytes
  0xC8, 0x00,             // measRate = 200ms (0x00C8)
  0x01, 0x00,             // navRate  = 1 cycle
  0x01, 0x00,             // timeRef  = UTC (1)
  0xDE, 0x6A              // Checksum (CK_A, CK_B)
};

// Set UART1 baud rate to 115200 for higher GPS throughput
// UBX-CFG-PRT: portID=UART1, mode=8N1, baud=115200, in/out=UBX+NMEA
static const byte UBX_CFG_PRT_115200[] PROGMEM = {
  0xB5, 0x62,             // UBX sync chars
  0x06, 0x00,             // Class: CFG, ID: PRT
  0x14, 0x00,             // Payload length: 20 bytes
  0x01,                   // portID = UART1
  0x00,                   // reserved
  0x00, 0x00,             // txReady (disabled)
  0xD0, 0x08, 0x00, 0x00, // mode: 8 data bits, no parity, 1 stop bit
  0x00, 0xC2, 0x01, 0x00, // baudRate = 115200
  0x07, 0x00,             // inProtoMask: UBX + NMEA + RTCM
  0x03, 0x00,             // outProtoMask: UBX + NMEA
  0x00, 0x00,             // flags
  0x00, 0x00,             // reserved
  0xC0, 0x7E              // Checksum (CK_A, CK_B)
};

// Send a PROGMEM byte array to the GPS port
static void sendUBX(const byte *cmd, size_t len) {
  for (size_t i = 0; i < len; i++) {
    gpsPort.write(pgm_read_byte(cmd + i));
  }
}

// True once "$G" (the start of an NMEA sentence) arrives at the current baud
static bool gpsHeard(unsigned long timeoutMs) {
  bool dollar = false;
  unsigned long start = millis();
  while (millis() - start < timeoutMs) {
    while (gpsRx.available()) {
      char c = gpsRx.read();
      if (dollar && c == 'G') return true;
      dollar = (c == '$');
    }
  }
  return false;
}

// Configure GPS: switch to 115200 baud, then set 5Hz update rate.
// Called automatically at boot. Also callable via 'g' serial command
// to reconfigure after the GPS module is power-cycled without rebooting.
// Sequence: send baud-switch at 9600 → reopen serial at 115200 → send rate.
// If the module never answers at 115200 (its RX wire is missing, so it can't
// hear us), go back to its default 9600 baud and use the 1 Hz it sends there.
static void configureGPS() {
  for (uint8_t attempt = 0; attempt < 2; attempt++) {
    // Step 1: switch module from 9600 → 115200
    gpsPort.begin(9600);
    delay(50);
    sendUBX(UBX_CFG_PRT_115200, sizeof(UBX_CFG_PRT_115200));
    delay(50);

    // Step 2: reopen our serial port at the new baud rate
    gpsPort.begin(115200);
    delay(50);

    // Step 3: set 5Hz update rate (needs 115200 bandwidth)
    sendUBX(UBX_CFG_RATE_5HZ, sizeof(UBX_CFG_RATE_5HZ));
    delay(50);

    // Text buffered before the baud switch would pass for an answer
    while (gpsRx.available()) gpsRx.read();
    if (gpsHeard(1500)) {
      DEBUG_PORT.println(F("INF: GPS OK, 115200 baud, 5Hz requested"));
      return;
    }
  }

  gpsPort.begin(9600);
  if (gpsHeard(2500)) {
    DEBUG_PORT.println(F("WRN: GPS ignores commands, using 9600 baud (check wire D18 to GPS RX)"));
  } else {
    DEBUG_PORT.println(F("ERR: No GPS data (check wire GPS TX to D19)"));
  }
}

//----------------------------------------------------------------
//  Print a NeoGPS degE7 (int32 scaled by 1e7) as a decimal degree string
static void printDegE7(Print &outs, int32_t degE7) {
  if (degE7 < 0) {
    degE7 = -degE7;
    outs.print('-');
  }

  int32_t deg = degE7 / 10000000L;
  outs.print(deg);
  outs.print('.');

  degE7 -= deg * 10000000L;

  int32_t factor = 1000000L;
  while ((degE7 < factor) && (factor > 1L)) {
    outs.print('0');
    factor /= 10L;
  }
  outs.print(degE7);
}

//----------------------------------------------------------------
// Recording control
//----------------------------------------------------------------
static void openLogFile();  // forward declaration

static void startRecording() {
  if (isRecording) {
    DEBUG_PORT.println(F("INF: Already recording"));
    return;
  }
  isRecording = true;
  startRecord = millis();
  sdErrorCount = 0;
  logRowCount = 0;
  keyframeCount = 0;
  keyframePending = false;
  openLogFile();
  if (!logFile) {
    DEBUG_PORT.println(F("ERR: SD open failed, recording aborted"));
    isRecording = false;
    return;
  }
  DEBUG_PORT.print(F("INF: Recording -> "));
  DEBUG_PORT.println(logFilename);
}

static void stopRecording() {
  if (!isRecording) {
    DEBUG_PORT.println(F("INF: Not recording"));
    return;
  }
  unsigned long duration = millis() - startRecord;
  isRecording = false;
  if (logFile) {
    logFile.flush();
    logFile.close();
  }
  // Session summary — the one line you look at after a run
  DEBUG_PORT.print(F("INF: Stopped — "));
  printHMS(DEBUG_PORT, duration);
  DEBUG_PORT.print(F(", "));
  DEBUG_PORT.print(logRowCount);
  DEBUG_PORT.print(F(" rows"));
  if (keyframeCount > 0) {
    DEBUG_PORT.print(F(", "));
    DEBUG_PORT.print(keyframeCount);
    DEBUG_PORT.print(F(" keyframes"));
  }
  DEBUG_PORT.print(F(" -> "));
  DEBUG_PORT.println(logFilename);
}

//----------------------------------------------------------------
// GPS processing
//----------------------------------------------------------------
static char filenameBuf[16] = "CLOG";
static char datebuf[24];
static bool firstGPSFix = false;

static void processGPSFix(const gps_fix &fix) {
  if (fix.valid.location) {
    if (!firstGPSFix) {
      digitalWrite(buttonLedPin, HIGH);
      firstGPSFix = true;
    }
    lastGPS = millis();

    data.lat   = fix.latitudeL();
    data.lon   = fix.longitudeL();
    data.speed = fix.speed_mph();
    data.alt   = fix.altitude_ft();
    data.dir   = fix.heading();
    if (fix.valid.satellites)
      data.satellites = fix.satellites;

    // Shift the whole timestamp, so the date is local as well as the hour
    NeoGPS::clock_t localSec = fix.dateTime;
    localSec += (int32_t)UTC_OFFSET * 3600L;
    NeoGPS::time_t local(localSec);

    sprintf(datebuf, "%02d/%02d/%02d %02d:%02d:%02d ",
            local.date, local.month, local.year % 100,
            local.hours, local.minutes, local.seconds);
    // Filename: DDHHMM — day(2), hour(2), minute(2) = 6 chars
    // With "_N.csv" suffix: "DDHHMM_N.csv" = 8.3 FAT compliant
    // Adding minutes eliminates same-hour filename collisions
    sprintf(filenameBuf, "%02d%02d%02d",
            local.date, local.hours, local.minutes);

#ifdef GPS_DEBUG
    DEBUG_PORT.print(F("GPS Time: "));
    DEBUG_PORT.print(datebuf);
    DEBUG_PORT.print(',');
    printDegE7(DEBUG_PORT, fix.latitudeL());
    DEBUG_PORT.print(',');
    printDegE7(DEBUG_PORT, fix.longitudeL());
    DEBUG_PORT.print(',');
    if (fix.valid.satellites)
      DEBUG_PORT.print(fix.satellites);
    DEBUG_PORT.print(',');
    DEBUG_PORT.print(fix.speed_mph(), 6);
    DEBUG_PORT.print(F(" mph"));
    DEBUG_PORT.println();
#endif
  } else {
    // No valid location — rate-limit to once per 5 seconds
    static unsigned long lastNoFix = 0;
    if (millis() - lastNoFix > NOFIX_MSG_MS) {
      DEBUG_PORT.println(F("WRN: GPS waiting for fix..."));
      lastNoFix = millis();
    }
  }
}

static void readGPS() {
#ifdef TIMING_DEBUG
  long tm0 = millis();
#endif

  while (gps.available(gpsRx))
    processGPSFix(gps.read());

#ifdef TIMING_DEBUG
  DEBUG_PORT.print(F("T readGPS Start: "));
  DEBUG_PORT.print(tm0);
  DEBUG_PORT.print(F(" Dur: "));
  DEBUG_PORT.println(millis() - tm0);
#endif
}

//----------------------------------------------------------------
// IMU — MPU9250 burst read (accel + temp + gyro) + magnetometer
//----------------------------------------------------------------
static void readMPU9250() {
#ifdef TIMING_DEBUG
  long tm0 = millis();
#endif

  if (!mpu9250Ready) return;

  // Burst read: accel(6) + temp(2) + gyro(6) = 14 bytes from 0x3B
  // Registers are contiguous: ACCEL_XOUT_H(0x3B) through GYRO_ZOUT_L(0x48)
  uint8_t buf[14];
  Wire.beginTransmission(MPU9250_SLAVE_ADDRESS);
  Wire.write(MPU9250_ACCEL_XOUT_H);
  Wire.endTransmission(false);  // repeated start
  if (Wire.requestFrom((uint8_t)MPU9250_SLAVE_ADDRESS, (uint8_t)14) != 14) {
    return;  // bus error: keep the last good values
  }
  for (uint8_t i = 0; i < 14 && Wire.available(); i++) {
    buf[i] = Wire.read();
  }

  // --- Raw readings in chip frame ---
  // Accelerometer (bytes 0-5) — 2g full scale: raw / 16384.0 = g
  int16_t rawAx = ((int16_t)buf[0]  << 8) | buf[1];
  int16_t rawAy = ((int16_t)buf[2]  << 8) | buf[3];
  int16_t rawAz = ((int16_t)buf[4]  << 8) | buf[5];
  float chipAcc[3];
  chipAcc[0] = (float)rawAx / 16384.0 - cal.accelBias[0];
  chipAcc[1] = (float)rawAy / 16384.0 - cal.accelBias[1];
  chipAcc[2] = (float)rawAz / 16384.0 - cal.accelBias[2];

  // Temperature (bytes 6-7) — degrees Celsius
  int16_t rawTemp = ((int16_t)buf[6] << 8) | buf[7];
  data.imuTemp = (float)rawTemp / 333.87 + 21.0;

  // Gyroscope (bytes 8-13) — 250dps full scale: raw / 131.0 = deg/s
  int16_t rawGx = ((int16_t)buf[8]  << 8) | buf[9];
  int16_t rawGy = ((int16_t)buf[10] << 8) | buf[11];
  int16_t rawGz = ((int16_t)buf[12] << 8) | buf[13];
  float chipGyro[3];
  chipGyro[0] = (float)rawGx / 131.0 - cal.gyroBias[0];
  chipGyro[1] = (float)rawGy / 131.0 - cal.gyroBias[1];
  chipGyro[2] = (float)rawGz / 131.0 - cal.gyroBias[2];

  // Magnetometer — separate AK8963 I2C device (0x0C)
  // Uses library call for data-ready check, overflow detection,
  // and factory calibration coefficient application
  // The magnetometer updates at 8 Hz and the library leaves its outputs
  // untouched when there is no new sample, so keep the previous reading.
  static float rawMag[3] = {0, 0, 0};
  float chipMag[3];
  mpu9250.readMagnetXYZ(&rawMag[0], &rawMag[1], &rawMag[2]);
  // Apply hard-iron and soft-iron calibration
  chipMag[0] = (rawMag[0] - cal.magBias[0]) * cal.magScale[0];
  chipMag[1] = (rawMag[1] - cal.magBias[1]) * cal.magScale[1];
  chipMag[2] = (rawMag[2] - cal.magBias[2]) * cal.magScale[2];

  // --- Axis remap: chip frame → car frame ---
  // Car convention: X=forward, Y=right, Z=down
  data.accx = chipAcc[AXIS_FWD_IDX]   * AXIS_FWD_SIGN;
  data.accy = chipAcc[AXIS_RIGHT_IDX] * AXIS_RIGHT_SIGN;
  data.accz = chipAcc[AXIS_DOWN_IDX]  * AXIS_DOWN_SIGN;
  data.rotx = chipGyro[AXIS_FWD_IDX]   * AXIS_FWD_SIGN;
  data.roty = chipGyro[AXIS_RIGHT_IDX] * AXIS_RIGHT_SIGN;
  data.rotz = chipGyro[AXIS_DOWN_IDX]  * AXIS_DOWN_SIGN;
  data.magx = chipMag[AXIS_FWD_IDX]   * AXIS_FWD_SIGN;
  data.magy = chipMag[AXIS_RIGHT_IDX] * AXIS_RIGHT_SIGN;
  data.magz = chipMag[AXIS_DOWN_IDX]  * AXIS_DOWN_SIGN;

#ifdef TIMING_DEBUG
  DEBUG_PORT.print(F("T mpu9250 Start: "));
  DEBUG_PORT.print(tm0);
  DEBUG_PORT.print(F(" Dur: "));
  DEBUG_PORT.println(millis() - tm0);
#endif
}

//----------------------------------------------------------------
// ISP2 — Innovate Serial Protocol 2
//----------------------------------------------------------------

// Process a complete ISP2 data packet into the SensorData struct.
// Walks word-by-word detecting LC-1 (bit 14 set) vs aux (bits 15-14 = 00).
// LC-1 sub-packets are 2 words: header + lambda.
// Aux sub-packets are 1 word: 10-bit sensor value.
// Channel order follows the physical ISP2 daisy-chain:
//   MTX-D oil gauge:   aux0=oil pressure, aux1=temperature
//   LC-2, DLG-1:       AFR, AFR1
//   MTX-D boost gauge: aux2=RPM, aux3=MAP
//   SSI-4 Plus:        aux4=VSS, aux5-7 unused
static void processISP2Data() {
  uint8_t auxIdx = 0;
  uint8_t lc1Idx = 0;
  float afrVal[4];

  int w = 0;
  while (w < isp2PacketLen) {
    byte hi = isp2Data[w * 2];
    byte lo = isp2Data[w * 2 + 1];

    if (hi & ISP2_LC1_FLAG) {
      // LC-1 header word: func(bits 12-10), afrMult(bits 8,6-0)
      int func    = (hi >> 2) & 0x07;
      int afrMult = ((hi & 0x01) << 7) | (lo & 0x7F);

      // Next word is lambda
      w++;
      if (w >= isp2PacketLen) break;
      hi = isp2Data[w * 2];
      lo = isp2Data[w * 2 + 1];

      int lambda = ((hi & 0x3F) << 7) | (lo & 0x7F);

      if (lc1Idx < 4) {
        if (func == 0) {
          afrVal[lc1Idx] = ((float)(lambda + 500) * (float)afrMult) / 10000.0;
        } else {
          // Not lambda: 1 = O2 percent (free air or very lean), 2-5 =
          // calibrating/warming, 6 = sensor error. O2 percent run through the
          // AFR formula reads about 10.4, a false rich, so log 0 = no reading.
          afrVal[lc1Idx] = 0.0;
        }
      }
      lc1Idx++;
    } else {
      // Aux sensor word: 10-bit value in bits 9-0
      int raw = ((hi & 0x07) << 7) | (lo & 0x7F);
      if (auxIdx < 8) {
        isp2RawAux[auxIdx] = raw;
      }
      auxIdx++;
    }
    w++;
  }

  isp2AuxCount = auxIdx;
  isp2Lc1Count = lc1Idx;

  if ((auxIdx != ISP2_AUX_GAUGES && auxIdx != ISP2_AUX_ALL) ||
      lc1Idx != ISP2_EXPECT_LC1) {
    isp2BadLayout++;
    return;
  }
  isp2LastGood = millis();
  isp2GoodCount++;

  // Map aux channels to SensorData (daisy-chain order)
  data.oilp    = AUX_OILP_PSI(isp2RawAux[0]);
  data.coolant = AUX_COOLANT_F(isp2RawAux[1]);
  data.rpm     = AUX_RPM(isp2RawAux[2]);
  data.map     = AUX_MAP_INHG(isp2RawAux[3]);
  data.vss     = (auxIdx == ISP2_AUX_ALL) ? AUX_VSS_MPH(isp2RawAux[4]) : 0.0;

  // Map LC-1 devices to AFR
  if (lc1Idx >= 1) data.afr  = afrVal[0];
  if (lc1Idx >= 2) data.afr1 = afrVal[1];

#ifdef ISP2_DEBUG
  DEBUG_PORT.print(F("ISP2: "));
  DEBUG_PORT.print(lc1Idx); DEBUG_PORT.print(F("xLC1 "));
  DEBUG_PORT.print(auxIdx); DEBUG_PORT.print(F("xAUX | "));
  DEBUG_PORT.print(F("AFR=")); DEBUG_PORT.print(data.afr, 1);
  DEBUG_PORT.print(F(" AFR1=")); DEBUG_PORT.print(data.afr1, 1);
  DEBUG_PORT.print(F(" RPM=")); DEBUG_PORT.print(data.rpm, 0);
  DEBUG_PORT.print(F(" VSS=")); DEBUG_PORT.print(data.vss, 1);
  DEBUG_PORT.print(F("mph MAP=")); DEBUG_PORT.print(data.map, 1);
  DEBUG_PORT.print(F(" OIL=")); DEBUG_PORT.print(data.oilp, 0);
  DEBUG_PORT.print(F(" CLT=")); DEBUG_PORT.println(data.coolant, 0);
#endif
}

// Non-blocking ISP2 serial read.
// State machine: SYNC_HIGH → SYNC_LOW → READING_PAYLOAD → process.
// Reads only bytes already in the hardware serial buffer — never blocks.
static void readISP2() {
#ifdef TIMING_DEBUG
  long tm0 = millis();
#endif

  // Watchdog: if stuck mid-payload for too long, resync
  // This catches ISP2 cable disconnects or corrupted streams
  if (isp2State == ISP2_READING_PAYLOAD &&
      (millis() - isp2LastByte > ISP2_TIMEOUT_MS)) {
    isp2State = ISP2_SYNC_HIGH;
  }

  while (isp2Rx.available() > 0) {
    byte b = isp2Rx.read();
    isp2LastByte = millis();

    // Only header bytes have the top bit set. One inside a payload means
    // bytes were lost, so drop the packet and treat this byte as a new header.
    if (isp2State == ISP2_READING_PAYLOAD && (b & 0x80)) {
      isp2BadFrames++;
      isp2State = ISP2_SYNC_HIGH;
    }

    switch (isp2State) {
      case ISP2_SYNC_HIGH:
        if ((b & ISP2_H_SYNC_MASK) == ISP2_H_SYNC_MASK) {
          isp2Header[0] = b;
          isp2State = ISP2_SYNC_LOW;
        }
        break;

      case ISP2_SYNC_LOW:
        if ((b & ISP2_L_SYNC_MASK) == ISP2_L_SYNC_MASK) {
          // Header complete — extract packet info
          isp2Header[1] = b;
          isp2IsData = bitRead(isp2Header[0], 4);
          isp2PacketLen = ((isp2Header[0] & 0x01) << 7) | (isp2Header[1] & 0x7F);

          if (isp2PacketLen > 0 && isp2PacketLen <= ISP2_MAX_WORDS) {
            isp2BytesExpected = isp2PacketLen * 2;
            isp2BytesRead = 0;
            isp2State = ISP2_READING_PAYLOAD;
          } else {
            isp2State = ISP2_SYNC_HIGH;  // invalid length, resync
          }
        } else if ((b & ISP2_H_SYNC_MASK) == ISP2_H_SYNC_MASK) {
          // Not a valid low byte, but could be a new high sync
          isp2Header[0] = b;
          // stay in ISP2_SYNC_LOW
        } else {
          isp2State = ISP2_SYNC_HIGH;
        }
        break;

      case ISP2_READING_PAYLOAD:
        isp2Data[isp2BytesRead++] = b;
        if (isp2BytesRead >= isp2BytesExpected) {
          // Packet complete — process and reset
          if (isp2IsData) {
            processISP2Data();
          }
          isp2State = ISP2_SYNC_HIGH;
        }
        break;
    }
  }

#ifdef TIMING_DEBUG
  DEBUG_PORT.print(F("T readISP2 Start: "));
  DEBUG_PORT.print(tm0);
  DEBUG_PORT.print(F(" Dur: "));
  DEBUG_PORT.println(millis() - tm0);
#endif
}

//----------------------------------------------------------------
// SD Card / Logging
//----------------------------------------------------------------
static void setupSDCard() {
  pinMode(SD_CS_PIN, OUTPUT);
#ifdef SERIAL_PUMP
  // Keep the card deselected whichever of the two pins it is wired to
  digitalWrite(SD_CS_PIN, HIGH);
  pinMode(SD_CS_PIN_ALT, OUTPUT);
  digitalWrite(SD_CS_PIN_ALT, HIGH);
#endif
}

static unsigned long lastFlush = 0;

static bool beginSD() {
  if (SD.begin(SD_CS_PIN)) return true;
#ifdef SERIAL_PUMP
  if (SD.begin(SD_CS_PIN_ALT)) {
    DEBUG_PORT.println(F("INF: SD card found on CS pin 10"));
    return true;
  }
#endif
  return false;
}

static void openLogFile() {
  if (!beginSD()) {
    DEBUG_PORT.println(F("ERR: SD card failed or not present"));
    return;
  }

  // Build filename using char buffer instead of String
  char fname[24];
  int index = 0;
  snprintf(fname, sizeof(fname), "%s_%d.csv", filenameBuf, index);

  while (SD.exists(fname) && index < 99) {
    index++;
    // The SD library only accepts 8.3 names: DDHHMM_9, then DDHHMM10
    snprintf(fname, sizeof(fname), index < 10 ? "%s_%d.csv" : "%s%02d.csv",
             filenameBuf, index);
  }

  DEBUG_PORT.print(F("INF: Opening log "));
  DEBUG_PORT.println(fname);
  logFile = SD.open(fname, FILE_WRITE);
  if (logFile) {
    strncpy(logFilename, fname, sizeof(logFilename) - 1);
    logFilename[sizeof(logFilename) - 1] = '\0';
    logFile.println(datebuf);
    logFile.println(F("time,lat,lon,speed,alt,dir,sats,accx,accy,accz,rotx,roty,rotz,magx,magy,magz,imuTemp,afr,afr1,vss,map,oilp,coolant,gpsStale,keyframe,isp2Stale,rpm"));
    logFile.println(F("(s),(deg),(deg),(mph),(ft),(deg),(#),(g),(g),(g),(dps),(dps),(dps),(uT),(uT),(uT),(C),(afr),(afr),(mph),(inHgVac),(psig),(F),(flag),(#),(flag),(rpm)"));
    logFile.flush();
    lastFlush = millis();
  }
}

// True when the gauge chain has gone quiet or is sending unusable packets
static bool isp2Stale() {
  return isp2GoodCount == 0 || (millis() - isp2LastGood > ISP2_STALE_MS);
}

// Write a single data row to a Print target (Serial or File)
static void printRow(Print &out, float now) {
  out.print(now, 3);          out.print(',');
  printDegE7(out, data.lat);      out.print(',');
  printDegE7(out, data.lon);      out.print(',');
  out.print(data.speed);      out.print(',');
  out.print(data.alt);        out.print(',');
  out.print(data.dir);        out.print(',');
  out.print(data.satellites);  out.print(',');
  out.print(data.accx);       out.print(',');
  out.print(data.accy);       out.print(',');
  out.print(data.accz);       out.print(',');
  out.print(data.rotx);       out.print(',');
  out.print(data.roty);       out.print(',');
  out.print(data.rotz);       out.print(',');
  out.print(data.magx);       out.print(',');
  out.print(data.magy);       out.print(',');
  out.print(data.magz);       out.print(',');
  out.print(data.imuTemp, 1); out.print(',');
  out.print(data.afr);        out.print(',');
  out.print(data.afr1);       out.print(',');
  out.print(data.vss);        out.print(',');
  out.print(data.map);        out.print(',');
  out.print(data.oilp);       out.print(',');
  out.print(data.coolant);    out.print(',');
  out.print(data.gpsStale ? 1 : 0);
  out.print(',');
  // Keyframe column: 0 = normal row, N = keyframe marker number
  if (keyframePending) {
    out.print(keyframeCount);
    keyframePending = false;
  } else {
    out.print(0);
  }
  out.print(',');
  out.print(isp2Stale() ? 1 : 0);
  out.print(',');
  out.println(data.rpm, 0);
}

// Compact human-readable live debug output, rate-limited to 2Hz.
// Format: single line with fixed-width fields so terminal doesn't jump.
// Shows the most important values at a glance while tuning.
static unsigned long lastLiveDebug = 0;
static void printLiveDebug(float now) {
  // 2Hz update rate — fast enough to see changes, slow enough to read
  if (millis() - lastLiveDebug < 500) return;
  lastLiveDebug = millis();

  // Time and recording indicator
  DEBUG_PORT.print(now, 1);
  DEBUG_PORT.print(isRecording ? F("s [REC] ") : F("s       "));

  // Speed and GPS quality
  char buf[10];
  dtostrf(data.speed, 5, 1, buf);
  DEBUG_PORT.print(buf);
  DEBUG_PORT.print(F("mph "));
  DEBUG_PORT.print(data.satellites);
  DEBUG_PORT.print(F("sat"));
  DEBUG_PORT.print(data.gpsStale ? F("! ") : F("  "));

  // AFR (the most watched value on a wideband)
  DEBUG_PORT.print(F("AFR "));
  dtostrf(data.afr, 4, 1, buf);
  DEBUG_PORT.print(buf);
  DEBUG_PORT.print('/');
  dtostrf(data.afr1, 4, 1, buf);
  DEBUG_PORT.print(buf);

  // RPM, VSS and MAP
  DEBUG_PORT.print(F("  RPM"));
  dtostrf(data.rpm, 5, 0, buf);
  DEBUG_PORT.print(buf);
  DEBUG_PORT.print(F("  "));
  dtostrf(data.vss, 5, 1, buf);
  DEBUG_PORT.print(buf);
  DEBUG_PORT.print(F("mph "));
  dtostrf(data.map, 5, 1, buf);
  DEBUG_PORT.print(buf);
  DEBUG_PORT.print(F("\"Hg"));

  // Oil pressure and coolant — the "is the engine happy" gauges
  DEBUG_PORT.print(F("  OIL"));
  dtostrf(data.oilp, 3, 0, buf);
  DEBUG_PORT.print(buf);
  DEBUG_PORT.print(F(" CLT"));
  dtostrf(data.coolant, 4, 0, buf);
  DEBUG_PORT.print(buf);

  // G-force (lateral is most interesting for driving)
  DEBUG_PORT.print(F("  G "));
  dtostrf(data.accy, 5, 2, buf);
  DEBUG_PORT.print(buf);

  DEBUG_PORT.println();
}

static void writeToLog() {
#ifdef TIMING_DEBUG
  long tm0 = millis();
#endif
  float now = (float)(millis() - startRecord) / 1000.0;

  // GPS staleness check
  if (lastGPS == 0 || (millis() - lastGPS > GPS_STALE_MS)) {
    data.gpsStale = true;
    data.speed = 0.0;  // can't confirm movement without fresh GPS
    // Keep lat/lon as last-known position for analysis
  } else {
    data.gpsStale = false;
  }

  // Don't log a frozen, healthy-looking AFR after the gauges stop talking
  if (isp2Stale()) {
    data.afr = 0.0;
    data.afr1 = 0.0;
  }

  // Serial debug output (compile-time or runtime toggle)
#ifdef SERIAL_DEBUG
  printRow(DEBUG_PORT, now);
#else
  if (liveDebug) printLiveDebug(now);
#endif

  if (isRecording) {
    if (!logFile) {
      // No file open — skip this sample (file is opened in startRecording)
      return;
    }
    printRow(logFile, now);
    logRowCount++;
    // Flush every 1 second instead of every row
    if (millis() - lastFlush > FLUSH_INTERVAL) {
      logFile.flush();
      // SD library sets write error flag on failure
      if (logFile.getWriteError()) {
        sdErrorCount++;
        logFile.clearWriteError();
        DEBUG_PORT.print(F("ERR: SD write fail #"));
        DEBUG_PORT.println(sdErrorCount);
        if (sdErrorCount >= SD_MAX_ERRORS) {
          DEBUG_PORT.println(F("ERR: SD card failed, stopping recording"));
          stopRecording();
          return;
        }
      } else {
        sdErrorCount = 0;  // reset on successful flush
      }
      lastFlush = millis();
    }
  }

#ifdef TIMING_DEBUG
  DEBUG_PORT.print(F("T writeToLog Start: "));
  DEBUG_PORT.print(tm0);
  DEBUG_PORT.print(F(" Dur: "));
  DEBUG_PORT.println(millis() - tm0);
#endif
}

//----------------------------------------------------------------
// Serial command handler
//----------------------------------------------------------------
static void printStatus() {
  DEBUG_PORT.println(F("--- Analog Bridge v" FW_VERSION " ---"));
  DEBUG_PORT.print(F("Uptime:    ")); printHMS(DEBUG_PORT, millis()); DEBUG_PORT.println();
  if (isRecording) {
    DEBUG_PORT.print(F("Recording: YES — "));
    printHMS(DEBUG_PORT, millis() - startRecord);
    DEBUG_PORT.print(F(", ")); DEBUG_PORT.print(logRowCount); DEBUG_PORT.print(F(" rows"));
    if (keyframeCount > 0) {
      DEBUG_PORT.print(F(", ")); DEBUG_PORT.print(keyframeCount); DEBUG_PORT.print(F(" KF"));
    }
    DEBUG_PORT.print(F(" -> ")); DEBUG_PORT.println(logFilename);
  } else {
    DEBUG_PORT.println(F("Recording: NO"));
  }
  DEBUG_PORT.print(F("GPS:       ")); DEBUG_PORT.print(data.gpsStale ? F("STALE") : F("OK"));
  DEBUG_PORT.print(F("  sats=")); DEBUG_PORT.print(data.satellites);
  DEBUG_PORT.println(F("  115200/5Hz"));
  DEBUG_PORT.print(F("IMU:       ")); DEBUG_PORT.print(mpu9250Ready ? F("OK") : F("FAIL"));
  if (mpu9250Ready) {
    DEBUG_PORT.print(F("  cal="));
    DEBUG_PORT.print(cal.magic == CAL_MAGIC ? F("YES") : F("NO"));
  }
  DEBUG_PORT.println();
  DEBUG_PORT.print(F("ISP2:      ")); DEBUG_PORT.print(isp2Lc1Count); DEBUG_PORT.print(F(" LC1, "));
  DEBUG_PORT.print(isp2AuxCount); DEBUG_PORT.println(F(" aux"));
  DEBUG_PORT.print(F("Debug:     ")); DEBUG_PORT.println(liveDebug ? F("ON") : F("OFF"));
  DEBUG_PORT.print(F("Free SRAM: ")); DEBUG_PORT.print(freeMemory()); DEBUG_PORT.println(F(" bytes"));
}

// Print elapsed time as "Xh XXm XXs" (compact, no leading zeros for hours)
static void printHMS(Print &out, unsigned long ms) {
  unsigned long totalSec = ms / 1000;
  unsigned long h = totalSec / 3600;
  unsigned long m = (totalSec % 3600) / 60;
  unsigned long s = totalSec % 60;
  if (h > 0) { out.print(h); out.print(F("h ")); }
  if (h > 0 || m > 0) {
    if (h > 0 && m < 10) out.print('0');
    out.print(m); out.print(F("m "));
  }
  if ((h > 0 || m > 0) && s < 10) out.print('0');
  out.print(s); out.print('s');
}

// Returns approximate free SRAM (bytes between heap and stack)
static int freeMemory() {
  extern int __heap_start, *__brkval;
  int v;
  return (int)&v - (__brkval == 0 ? (int)&__heap_start : (int)__brkval);
}

static void handleSerial() {
  while (DEBUG_PORT.available() > 0) {
    char c = DEBUG_PORT.read();
    switch (c) {
      case '?':  // Print help
        DEBUG_PORT.println(F("--- Analog Bridge Commands ---"));
        DEBUG_PORT.println(F(" Recording:"));
        DEBUG_PORT.println(F("  r  Start recording to SD card"));
        DEBUG_PORT.println(F("  s  Stop recording (prints session summary)"));
        DEBUG_PORT.println(F("  k  Insert keyframe marker into log"));
        DEBUG_PORT.println(F(" Display:"));
        DEBUG_PORT.println(F("  d  Toggle live debug stream (2Hz)"));
        DEBUG_PORT.println(F("  p  Sensor snapshot (all values once)"));
        DEBUG_PORT.println(F("  v  System status (uptime, GPS, IMU, ISP2)"));
        DEBUG_PORT.println(F("  i  ISP2 diagnostics (AFR, VSS, MAP, OIL, CLT)"));
        DEBUG_PORT.println(F(" IMU Calibration:"));
        DEBUG_PORT.println(F("  c  Accel — place level & still, ~2.5s, saves EEPROM"));
        DEBUG_PORT.println(F("  m  Mag   — tumble all axes 15s, saves EEPROM"));
        DEBUG_PORT.println(F("  C  Show current gyro/accel/mag cal values"));
        DEBUG_PORT.println(F("  E  Erase EEPROM cal (revert to defaults)"));
        DEBUG_PORT.println(F(" GPS:"));
        DEBUG_PORT.println(F("  g  Reconfigure GPS (115200 baud + 5Hz)"));
        DEBUG_PORT.println(F("  ?  This help"));
        break;
      case 'r':  // Start recording to SD card
        startRecording();
        break;
      case 's':  // Stop recording
        stopRecording();
        break;
      case 'p':  // Print current sensor snapshot
        DEBUG_PORT.println(F("--- Sensor Snapshot ---"));
        DEBUG_PORT.print(F("GPS: "));
        printDegE7(DEBUG_PORT, data.lat); DEBUG_PORT.print(F(", "));
        printDegE7(DEBUG_PORT, data.lon);
        DEBUG_PORT.print(F("  ")); DEBUG_PORT.print(data.speed); DEBUG_PORT.print(F(" mph"));
        DEBUG_PORT.print(F("  sats=")); DEBUG_PORT.print(data.satellites);
        DEBUG_PORT.print(data.gpsStale ? F(" [STALE]") : F(""));
        DEBUG_PORT.println();
        DEBUG_PORT.print(F("IMU: acc="));
        DEBUG_PORT.print(data.accx); DEBUG_PORT.print(',');
        DEBUG_PORT.print(data.accy); DEBUG_PORT.print(',');
        DEBUG_PORT.print(data.accz);
        DEBUG_PORT.print(F("  gyro="));
        DEBUG_PORT.print(data.rotx); DEBUG_PORT.print(',');
        DEBUG_PORT.print(data.roty); DEBUG_PORT.print(',');
        DEBUG_PORT.print(data.rotz);
        DEBUG_PORT.print(F("  temp=")); DEBUG_PORT.print(data.imuTemp, 1); DEBUG_PORT.println(F("C"));
        DEBUG_PORT.print(F("MAG: "));
        DEBUG_PORT.print(data.magx); DEBUG_PORT.print(',');
        DEBUG_PORT.print(data.magy); DEBUG_PORT.print(',');
        DEBUG_PORT.print(data.magz); DEBUG_PORT.println(F(" uT"));
        DEBUG_PORT.print(F("ENG: AFR="));
        DEBUG_PORT.print(data.afr, 1); DEBUG_PORT.print('/');
        DEBUG_PORT.print(data.afr1, 1);
        DEBUG_PORT.print(F("  RPM=")); DEBUG_PORT.print(data.rpm, 0);
        DEBUG_PORT.print(F("  VSS=")); DEBUG_PORT.print(data.vss, 1); DEBUG_PORT.print(F("mph"));
        DEBUG_PORT.print(F("  MAP=")); DEBUG_PORT.print(data.map, 1);
        DEBUG_PORT.print(F("  OIL=")); DEBUG_PORT.print(data.oilp, 0);
        DEBUG_PORT.print(F("  CLT=")); DEBUG_PORT.println(data.coolant, 0);
        break;
      case 'v':  // Print system status
        printStatus();
        break;
      case 'g':  // Reconfigure GPS (115200 baud + 5Hz)
        // Useful if GPS module was power-cycled without rebooting the Mega
        configureGPS();
        break;
      case 'k':  // Insert keyframe marker (same as long-press button)
        if (isRecording) {
          keyframeCount++;
          keyframePending = true;
          DEBUG_PORT.print(F("INF: Keyframe #"));
          DEBUG_PORT.println(keyframeCount);
        } else {
          DEBUG_PORT.println(F("WRN: Not recording — keyframe ignored"));
        }
        break;
      case 'd':  // Toggle live debug output
        liveDebug = !liveDebug;
        DEBUG_PORT.print(F("INF: Live debug "));
        DEBUG_PORT.println(liveDebug ? F("ON") : F("OFF"));
        break;
      case 'i':  // Print ISP2 diagnostics
        DEBUG_PORT.print(F("ISP2 state: "));
        DEBUG_PORT.println(isp2State);
        DEBUG_PORT.print(F("LC1 devices: "));
        DEBUG_PORT.println(isp2Lc1Count);
        DEBUG_PORT.print(F("Aux channels: "));
        DEBUG_PORT.println(isp2AuxCount);
        DEBUG_PORT.print(F("Raw aux (0-1023):"));
        for (uint8_t i = 0; i < isp2AuxCount && i < 8; i++) {
          DEBUG_PORT.print(' '); DEBUG_PORT.print(isp2RawAux[i]);
        }
        DEBUG_PORT.println();
        DEBUG_PORT.print(F("Packets good/damaged/wrong layout: "));
        DEBUG_PORT.print(isp2GoodCount); DEBUG_PORT.print('/');
        DEBUG_PORT.print(isp2BadFrames); DEBUG_PORT.print('/');
        DEBUG_PORT.println(isp2BadLayout);
#ifdef SERIAL_PUMP
        DEBUG_PORT.print(F("Bytes dropped gps/isp2: "));
        DEBUG_PORT.print(gpsRx.droppedBytes()); DEBUG_PORT.print('/');
        DEBUG_PORT.println(isp2Rx.droppedBytes());
#endif
        DEBUG_PORT.print(F("AFR: ")); DEBUG_PORT.print(data.afr, 1);
        DEBUG_PORT.print(F(" AFR1: ")); DEBUG_PORT.println(data.afr1, 1);
        DEBUG_PORT.print(F("RPM: ")); DEBUG_PORT.print(data.rpm, 0);
        DEBUG_PORT.print(F(" VSS: ")); DEBUG_PORT.print(data.vss, 1); DEBUG_PORT.print(F("mph"));
        DEBUG_PORT.print(F(" MAP: ")); DEBUG_PORT.print(data.map, 1);
        DEBUG_PORT.print(F(" OIL: ")); DEBUG_PORT.print(data.oilp, 0);
        DEBUG_PORT.print(F(" CLT: ")); DEBUG_PORT.println(data.coolant, 0);
        break;
      case 'c':  // Calibrate accelerometer (place sensor level, hold still)
        if (isRecording) {
          DEBUG_PORT.println(F("WRN: Stop recording before calibrating"));
        } else if (!mpu9250Ready) {
          DEBUG_PORT.println(F("ERR: IMU not available"));
        } else {
          calibrateAccel();
        }
        break;
      case 'm':  // Calibrate magnetometer (tumble through all orientations)
        if (isRecording) {
          DEBUG_PORT.println(F("WRN: Stop recording before calibrating"));
        } else if (!mpu9250Ready) {
          DEBUG_PORT.println(F("ERR: IMU not available"));
        } else {
          calibrateMag();
        }
        break;
      case 'C':  // Show current IMU calibration values
        printCalibration();
        break;
      case 'E':  // Erase calibration from EEPROM
        eraseCalibration();
        DEBUG_PORT.println(F("INF: Calibration erased from EEPROM"));
        break;
    }
  }
}

//----------------------------------------------------------------
// LED indicator
// Button LED (pin 3): solid ON after GPS fix, blinks while recording
// On-board LED (pin 13): solid ON = system running
//----------------------------------------------------------------
static unsigned long lastBlink = 0;
static bool ledState = LOW;
static bool ledInitialized = false;

static void processLed() {
  if (isRecording) {
    ledInitialized = false;  // reset so we re-init on stop
    if (millis() - lastBlink > BLINK_INTERVAL) {
      ledState = !ledState;
      digitalWrite(buttonLedPin, ledState);
      lastBlink = millis();
    }
  } else {
    if (!ledInitialized) {
      digitalWrite(LED_BUILTIN, HIGH);  // on-board LED: system alive
      // buttonLedPin is managed by processGPSFix() — solid ON after first fix
      ledState = HIGH;
      ledInitialized = true;
    }
  }
}

//----------------------------------------------------------------
// Button handling
// Short press (<1s): start/stop recording
// Long press (>1s):  insert keyframe marker (while recording)
// LED triple-blink confirms keyframe; prevents accidental stop
//----------------------------------------------------------------
static bool     buttonDown    = false;   // true while button is held
static unsigned long buttonDownAt = 0;   // millis() when button was pressed
static unsigned long lastRelease  = 0;   // for debounce on release

// Quick triple-blink on buttonLedPin to confirm keyframe
static void blinkKeyframeConfirm() {
  for (uint8_t i = 0; i < 3; i++) {
    digitalWrite(buttonLedPin, LOW);
    delay(60);
    digitalWrite(buttonLedPin, HIGH);
    delay(60);
  }
}

static void processButtons() {
  bool pressed = (digitalRead(buttonPin) == HIGH);

  // --- Button just pressed (rising edge) ---
  if (pressed && !buttonDown) {
    if (millis() - lastRelease < DEBOUNCE_MS) return;  // debounce
    buttonDown = true;
    buttonDownAt = millis();
  }

  // --- Button just released (falling edge) ---
  if (!pressed && buttonDown) {
    buttonDown = false;
    lastRelease = millis();
    unsigned long held = millis() - buttonDownAt;

    if (held >= KEYFRAME_HOLD_MS && isRecording) {
      // Long press while recording → keyframe marker
      keyframeCount++;
      keyframePending = true;
      DEBUG_PORT.print(F("INF: Keyframe #"));
      DEBUG_PORT.println(keyframeCount);
      blinkKeyframeConfirm();
    } else if (held < KEYFRAME_HOLD_MS) {
      // Short press → toggle recording
      if (!isRecording) {
        DEBUG_PORT.println(F("INF: Button press — start"));
        startRecording();
      } else {
        DEBUG_PORT.println(F("INF: Button press — stop"));
        stopRecording();
        digitalWrite(buttonLedPin, HIGH);  // restore solid LED after fix
      }
    }
    // Long press while NOT recording is intentionally ignored
  }
}

//----------------------------------------------------------------
// Setup
//----------------------------------------------------------------
static unsigned long nextSample = 0;

void setup() {
  DEBUG_PORT.begin(115200);

  // Boot banner — immediately identifies firmware on serial connect
  DEBUG_PORT.println();
  DEBUG_PORT.println(F("========================================="));
  DEBUG_PORT.println(F("  Analog Bridge  v" FW_VERSION));
  DEBUG_PORT.println(F("  1969 Nova 454 BBC Datalogger"));
  DEBUG_PORT.print(F("  Built: ")); DEBUG_PORT.print(F(__DATE__));
  DEBUG_PORT.print(' ');           DEBUG_PORT.println(F(__TIME__));
#if defined(__AVR_ATmega2560__)
  DEBUG_PORT.println(F("  Board: Mega 2560"));
#elif defined(__AVR_ATmega1280__)
  DEBUG_PORT.println(F("  Board: Mega 1280"));
#else
  DEBUG_PORT.println(F("  Board: Uno/Other"));
#endif
  DEBUG_PORT.print(F("  Free SRAM: ")); DEBUG_PORT.print(freeMemory()); DEBUG_PORT.println(F(" bytes"));
  DEBUG_PORT.println(F("========================================="));
  DEBUG_PORT.println(F("  Type '?' for commands"));
  DEBUG_PORT.println();

  // GPS auto-configure: 9600 → 115200 baud, then 5Hz update rate.
  // u-blox resets to 9600 on every power cycle, so we always reconfigure.
  startSerialPump();
  configureGPS();

  isp2Serial.begin(19200);
  DEBUG_PORT.println(F("INF: ISP2 @ 19200"));

  setupSDCard();
  DEBUG_PORT.println(F("INF: SD card ready"));

  bool imuFound = mpu9250.begin();
#ifdef WIRE_HAS_TIMEOUT
  // Without this, one noise hit on SDA/SCL can hang the logger until reset
  Wire.setWireTimeout(3000, true);
#endif
  if (imuFound) {
    mpu9250Ready = true;
    DEBUG_PORT.println(F("INF: MPU9250 OK"));

    // Load accel/mag calibration from EEPROM
    if (loadCalibration()) {
      DEBUG_PORT.println(F("INF: EEPROM calibration loaded"));
    } else {
      DEBUG_PORT.println(F("INF: No EEPROM calibration (use 'c'/'m' to calibrate)"));
    }

    // Auto-zero gyroscope — car must be stationary during boot
    calibrateGyro();
  } else {
    mpu9250Ready = false;
    DEBUG_PORT.println(F("ERR: MPU9250 not found, continuing without IMU"));
  }

  pinMode(buttonLedPin, OUTPUT);
  pinMode(buttonPin, INPUT);

  DEBUG_PORT.println(F("INF: Boot complete"));
  DEBUG_PORT.println();

  nextSample = millis();
}

//----------------------------------------------------------------
// Main loop
//----------------------------------------------------------------
void loop() {
  handleSerial();
  processLed();
  processButtons();

  // Parse whatever the serial pump has buffered since the last pass
  readISP2();
  readGPS();

  if ((long)(millis() - nextSample) >= 0) {
    nextSample += SAMPLE_INTERVAL;  // Fixed interval, no drift
    readMPU9250();
    writeToLog();
  }
}
