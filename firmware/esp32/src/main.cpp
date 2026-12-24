/**
 *  Analog Bridge — ESP32-S3 Main Entry Point
 *
 *  1969 Chevrolet Nova, 454 BBC Datalogger
 *  ESP32-S3 with WiFi live monitoring
 *
 *  FreeRTOS dual-core architecture:
 *    Core 0: WiFi stack, WebSocket broadcast, serial commands
 *    Core 1: gauges, GPS, IMU, SD logging, ignition sense, LED/button
 *
 *  Data flow:
 *    Sensor tasks → one shared SensorData, under a lock → WebSocket JSON + SD CSV
 *
 *  Repository: github.com/mangeb/analog-bridge
 */
#include <Arduino.h>
#include "config.h"
#include "sensor_data.h"

// Modules
#include "sensors/imu.h"
#include "sensors/isp2.h"
#include "sensors/gps.h"
#include "logging/sd_logger.h"
#include "logging/log_files.h"
#include "ui/serial_cmd.h"
#include "ui/led.h"
#include "ui/ignition.h"
#include "web/web_server.h"

//----------------------------------------------------------------
// Shared sensor data
// Each task owns some of the fields and copies only those in, so no task
// can bring back another task's old values.
//----------------------------------------------------------------
static SensorData shared = {};
static unsigned long lastEngineMs = 0;   // 0 = no good gauge packet yet
static portMUX_TYPE sharedMux = portMUX_INITIALIZER_UNLOCKED;

static SensorData getSnapshot() {
  unsigned long now = millis();
  unsigned long fixMs = gpsGetLastFixTime();
  portENTER_CRITICAL(&sharedMux);
  SensorData snap = shared;
  unsigned long engineMs = lastEngineMs;
  portEXIT_CRITICAL(&sharedMux);

  // Signed, because an update can land between the two reads above
  snap.isp2Stale = engineMs == 0 || (long)(now - engineMs) > ISP2_STALE_MS;
  snap.gpsStale  = fixMs == 0 || (long)(now - fixMs) > GPS_STALE_MS;
  if (snap.gpsStale) snap.speed = 0.0f;
  return snap;
}

//----------------------------------------------------------------
// Recording. The button, USB serial, dashboard and ignition only queue a
// request. The logger task does all the work, so the file has one owner.
//----------------------------------------------------------------
enum RecRequest : uint8_t { REC_START, REC_STOP, REC_KEYFRAME, REC_POWER_OFF, REC_POWER_ON, REC_FILES };

static QueueHandle_t recQueue = nullptr;
static volatile bool isRecording = false;
static volatile unsigned long startRecord = 0;
static volatile uint16_t keyframeCount = 0;

static void request(RecRequest r) {
  if (r == REC_POWER_OFF) xQueueSendToFront(recQueue, &r, 0);
  else                    xQueueSend(recQueue, &r, 0);
}
static void requestStart()    { request(REC_START); }
static void requestStop()     { request(REC_STOP); }
static void requestKeyframe() { request(REC_KEYFRAME); }
static void requestFiles()    { request(REC_FILES); }
static bool requestWaiting()  { return uxQueueMessagesWaiting(recQueue) > 0; }

static void startRecording() {
  if (isRecording) {
    Serial.println("INF: Already recording");
    return;
  }

  logFilesAbort();   // recording comes before a download

  char base[16], date[24];
  gpsGetNames(base, sizeof(base), date, sizeof(date));
  if (!sdOpenLogFile(base, date)) {
    Serial.println("ERR: Recording not started");
    return;
  }

  keyframeCount = 0;
  startRecord = millis();
  isRecording = true;
  Serial.printf("INF: Recording -> %s\n", sdGetFilename());
}

static void stopRecording() {
  if (!isRecording) {
    Serial.println("INF: Not recording");
    return;
  }

  sdCloseLogFile();   // first, because the power may be going
  isRecording = false;

  unsigned long sec = (millis() - startRecord) / 1000;
  Serial.printf("INF: Stopped — %lum %lus, %lu rows, %u keyframes -> %s\n",
    sec / 60, sec % 60, sdGetRowCount(), keyframeCount, sdGetFilename());
}

//----------------------------------------------------------------
// FreeRTOS Task: Logger (Core 1, 12.5Hz)
// Handles recording requests at once and writes a CSV row every 80 ms.
//----------------------------------------------------------------
static void taskSDLog(void *pvParameters) {
  const TickType_t period = pdMS_TO_TICKS(SAMPLE_INTERVAL);
  TickType_t nextRow = xTaskGetTickCount() + period;
  bool keyframeNext = false;
  bool resumeOnPower = false;   // a recording was cut short by the key

  for (;;) {
    TickType_t now = xTaskGetTickCount();
    TickType_t wait = (int32_t)(nextRow - now) > 0 ? nextRow - now : 0;
    RecRequest req;
    if (xQueueReceive(recQueue, &req, wait) == pdTRUE) {
      switch (req) {
        case REC_START:
          resumeOnPower = keyframeNext = false;
          startRecording();
          break;
        case REC_STOP:
          resumeOnPower = false;
          stopRecording();
          break;
        case REC_KEYFRAME:
          if (isRecording) {
            keyframeCount = keyframeCount + 1;
            keyframeNext = true;
            Serial.printf("INF: Keyframe #%u\n", keyframeCount);
          }
          break;
        case REC_POWER_OFF:
          if (isRecording) {
            stopRecording();
            resumeOnPower = true;
          }
          Serial.println("INF: Ignition off");
          break;
        case REC_POWER_ON:
          // Power came back before the ESP32 ran out: carry on in a new file
          Serial.println("INF: Ignition on");
          if (resumeOnPower && !isRecording) startRecording();
          resumeOnPower = false;
          break;
        case REC_FILES:
          logFilesService(isRecording, requestWaiting);
          break;
      }
      continue;
    }

    nextRow += period;
    if ((int32_t)(xTaskGetTickCount() - nextRow) > 0) {
      nextRow = xTaskGetTickCount() + period;   // a slow card made us late: skip, don't bunch up
    }
    if (!isRecording) continue;

    float elapsed = (millis() - startRecord) / 1000.0f;
    uint16_t mark = keyframeNext ? keyframeCount : 0;
    keyframeNext = false;
    if (!sdWriteRow(getSnapshot(), elapsed, mark)) stopRecording();
  }
}

//----------------------------------------------------------------
// FreeRTOS Task: Ignition sense (Core 1, highest priority)
//----------------------------------------------------------------
static IgnitionMonitor ignition;

static void taskIgnition(void *pvParameters) {
  for (;;) {
    IgnEvent e = ignition.update(ignitionReadVolts(), IGN_ON_VOLTS, IGN_OFF_VOLTS,
                                 IGN_ON_SAMPLES, IGN_OFF_SAMPLES);
    if (e == IGN_WENT_OFF) request(REC_POWER_OFF);
    if (e == IGN_WENT_ON)  request(REC_POWER_ON);
    vTaskDelay(pdMS_TO_TICKS(IGN_POLL_MS));
  }
}

//----------------------------------------------------------------
// FreeRTOS Task: Gauge chain (Core 1)
//----------------------------------------------------------------
static void taskISP2(void *pvParameters) {
  EngineData e;
  for (;;) {
    if (isp2Read(e)) {
      portENTER_CRITICAL(&sharedMux);
      shared.afr = e.afr;   shared.afr1 = e.afr1;
      shared.rpm = e.rpm;   shared.vss = e.vss;   shared.map = e.map;
      shared.oilp = e.oilp; shared.coolant = e.coolant;
      lastEngineMs = millis();
      portEXIT_CRITICAL(&sharedMux);
    }
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

//----------------------------------------------------------------
// FreeRTOS Task: GPS (Core 1)
//----------------------------------------------------------------
static void taskGPS(void *pvParameters) {
  SensorData g = {};
  gpsConfigure();
  for (;;) {
    if (gpsRead(g)) {
      portENTER_CRITICAL(&sharedMux);
      shared.lat = g.lat;     shared.lon = g.lon;
      shared.speed = g.speed; shared.alt = g.alt; shared.dir = g.dir;
      shared.satellites = g.satellites;
      portEXIT_CRITICAL(&sharedMux);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

//----------------------------------------------------------------
// FreeRTOS Task: Motion sensor (Core 1, 12.5Hz)
//----------------------------------------------------------------
static void taskSensors(void *pvParameters) {
  SensorData m = {};
  TickType_t lastWake = xTaskGetTickCount();
  for (;;) {
    vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(SAMPLE_INTERVAL));
    imuRead(m);
    portENTER_CRITICAL(&sharedMux);
    shared.accx = m.accx; shared.accy = m.accy; shared.accz = m.accz;
    shared.rotx = m.rotx; shared.roty = m.roty; shared.rotz = m.rotz;
    shared.magx = m.magx; shared.magy = m.magy; shared.magz = m.magz;
    shared.imuTemp = m.imuTemp;
    portEXIT_CRITICAL(&sharedMux);
  }
}

//----------------------------------------------------------------
// FreeRTOS Task: WebSocket Broadcast (Core 0, every WS_BROADCAST_MS)
//----------------------------------------------------------------
static void taskWebSocket(void *pvParameters) {
  TickType_t lastWake = xTaskGetTickCount();
  for (;;) {
    vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(WS_BROADCAST_MS));

    float duration = isRecording ? (millis() - startRecord) / 1000.0f : 0.0f;
    webBroadcast(getSnapshot(), isRecording, sdGetFilename(), sdGetRowCount(),
                 duration, keyframeCount, ignition.volts());
    webCleanup();
  }
}

//----------------------------------------------------------------
// FreeRTOS Task: Commands from USB serial and the dashboard (Core 0)
//----------------------------------------------------------------
static void taskSerialCmd(void *pvParameters) {
  for (;;) {
    serialCmdProcess(getSnapshot(), isRecording);
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

//----------------------------------------------------------------
// FreeRTOS Task: LED + Button (Core 1)
//----------------------------------------------------------------
static void taskLED(void *pvParameters) {
  for (;;) {
    ledProcess(isRecording, gpsHasFix());
    ledProcessButtons(isRecording);
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

//----------------------------------------------------------------
// Arduino setup() — runs on Core 1
//----------------------------------------------------------------
void setup() {
#if ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);   // never wait for a laptop that isn't plugged in
#endif
  Serial.begin(115200);
  delay(500);  // Let USB-CDC enumerate

  // Boot banner
  Serial.println();
  Serial.println("=========================================");
  Serial.println("  Analog Bridge  v" FW_VERSION);
  Serial.println("  1969 Nova 454 BBC Datalogger");
  Serial.println("  ESP32-S3 — Dual Core + WiFi");
  Serial.printf("  Built: %s %s\n", __DATE__, __TIME__);
  Serial.printf("  Free heap: %d bytes\n", ESP.getFreeHeap());
  Serial.println("=========================================");
  Serial.println("  Type '?' for commands");
  Serial.println();

  recQueue = xQueueCreate(8, sizeof(RecRequest));
  logFilesInit(requestFiles);

  // Initialize subsystems
  gpsInit();
  isp2Init();
  sdInit();
  imuInit();    // Includes NVS cal load + gyro auto-zero (~2.5s)
  ledInit();
  ignitionInit();
  webInit();

  // Set up callbacks
  serialCmdInit(requestStart, requestStop, requestKeyframe);
  ledSetCallbacks(requestStart, requestStop, requestKeyframe);

  Serial.println("INF: Boot complete");
  Serial.printf("INF: Free heap after init: %d bytes\n", ESP.getFreeHeap());
  Serial.println();

  // Launch FreeRTOS tasks
  // Core 1: time-critical sensor tasks
  xTaskCreatePinnedToCore(taskISP2,      "ISP2",    TASK_ISP2_STACK,
    NULL, TASK_ISP2_PRIORITY,    NULL, TASK_ISP2_CORE);
  xTaskCreatePinnedToCore(taskSensors,   "Sensors", TASK_SENSORS_STACK,
    NULL, TASK_SENSORS_PRIORITY, NULL, TASK_SENSORS_CORE);
  xTaskCreatePinnedToCore(taskGPS,       "GPS",     TASK_GPS_STACK,
    NULL, TASK_GPS_PRIORITY,     NULL, TASK_GPS_CORE);
  xTaskCreatePinnedToCore(taskIgnition,  "Ign",     TASK_IGN_STACK,
    NULL, TASK_IGN_PRIORITY,     NULL, TASK_IGN_CORE);
  xTaskCreatePinnedToCore(taskSDLog,     "SDLog",   TASK_SDLOG_STACK,
    NULL, TASK_SDLOG_PRIORITY,   NULL, TASK_SDLOG_CORE);
  xTaskCreatePinnedToCore(taskLED,       "LED",     TASK_LED_STACK,
    NULL, TASK_LED_PRIORITY,     NULL, TASK_LED_CORE);

  // Core 0: WiFi + UI tasks
  xTaskCreatePinnedToCore(taskWebSocket, "WS",      TASK_WS_STACK,
    NULL, TASK_WS_PRIORITY,      NULL, TASK_WS_CORE);
  xTaskCreatePinnedToCore(taskSerialCmd, "Serial",  TASK_SERIAL_STACK,
    NULL, TASK_SERIAL_PRIORITY,  NULL, TASK_SERIAL_CORE);

  Serial.println("INF: All tasks launched");
}

//----------------------------------------------------------------
// Arduino loop() — empty, all work done in FreeRTOS tasks
//----------------------------------------------------------------
void loop() {
  vTaskDelay(pdMS_TO_TICKS(1000));  // Idle task, yield to FreeRTOS
}
