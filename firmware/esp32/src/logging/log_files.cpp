/**
 *  Analog Bridge — Log Files for Download, Implementation
 *
 *  `phase` says whose turn it is. In the CARD phases the logger task owns the
 *  buffer, in DATA the web server does, so the buffer itself needs no lock.
 */
#include "log_files.h"
#include "config.h"
#include "sd_logger.h"
#include <SD.h>
#include <time.h>

enum Phase : uint8_t {
  IDLE,
  CARD_OPEN,     // logger: open the file or folder
  CARD_READ,     // logger: fill the buffer
  DATA,          // web server: empty the buffer
  CARD_CLOSE,    // logger: close, then IDLE
  FAILED         // logger is done with it, web server still has to let go
};

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static volatile Phase phase = IDLE;
static SemaphoreHandle_t delivered = nullptr;   // given whenever the logger finishes a step
static void (*wakeLogger)() = nullptr;

static char path[LOG_FILES_NAME_MAX + 2];
static bool listing = false;
static LogFilesResult openResult = LF_OK;
static uint32_t fileSize = 0;

static char buffer[LOG_FILES_BUFFER];
static size_t filled = 0, taken = 0;
static bool lastBuffer = false;

// Logger task only
static File file;
static bool firstEntry = true;

// Move on only if the other side has not changed the phase meanwhile
static bool advance(Phase from, Phase to) {
  portENTER_CRITICAL(&mux);
  bool ok = phase == from;
  if (ok) phase = to;
  portEXIT_CRITICAL(&mux);
  return ok;
}

// Only plain .csv names in the top folder
static bool nameOk(const char *name) {
  size_t n = strlen(name);
  if (n < 5 || n > LOG_FILES_NAME_MAX || name[0] == '.') return false;
  for (const char *p = name; *p; p++) {
    if (!isalnum((unsigned char)*p) && !strchr("_-.", *p)) return false;
  }
  return strcasecmp(name + n - 4, ".csv") == 0;
}

//----------------------------------------------------------------
// Web server side
//----------------------------------------------------------------

void logFilesInit(void (*wake)()) {
  wakeLogger = wake;
  delivered = xSemaphoreCreateBinary();
}

LogFilesResult logFilesOpen(const char *name, uint32_t &size) {
  if (name && !nameOk(name)) return LF_NOT_FOUND;

  unsigned long start = millis();
  while (phase == CARD_CLOSE && millis() - start < LOG_FILES_OPEN_MS) {
    wakeLogger();
    delay(5);
  }
  if (phase != IDLE) return LF_BUSY;

  listing = name == nullptr;
  snprintf(path, sizeof(path), "/%s", listing ? "" : name);
  filled = taken = 0;
  lastBuffer = false;
  xSemaphoreTake(delivered, 0);
  advance(IDLE, CARD_OPEN);
  wakeLogger();

  while (phase == CARD_OPEN && millis() - start < LOG_FILES_OPEN_MS) {
    xSemaphoreTake(delivered, pdMS_TO_TICKS(50));
  }
  if (phase == CARD_READ || phase == DATA) {
    size = fileSize;
    return LF_OK;
  }
  LogFilesResult result = phase == FAILED ? openResult : LF_BUSY;
  logFilesClose();
  return result;
}

size_t logFilesRead(uint8_t *buf, size_t len, bool &wait) {
  // Blocking briefly here is much faster than waiting for the server to ask
  // again. The logger task never waits for the web server, so it can't jam.
  if (phase == CARD_READ) {
    xSemaphoreTake(delivered, 0);
    if (phase == CARD_READ) xSemaphoreTake(delivered, pdMS_TO_TICKS(LOG_FILES_READ_MS));
    if (phase == CARD_READ) wakeLogger();   // in case its queue was full the first time
  }
  wait = phase != DATA;
  if (wait) return 0;

  size_t n = min(len, filled - taken);
  memcpy(buf, buffer + taken, n);
  taken += n;
  if (taken == filled && !lastBuffer) {
    filled = taken = 0;
    // Fetch the next piece while this one is on its way to the phone
    if (advance(DATA, CARD_READ)) wakeLogger();
  }
  return n;
}

bool logFilesAborted() { return phase == FAILED; }

void logFilesClose() {
  portENTER_CRITICAL(&mux);
  bool logger = phase != IDLE && phase != FAILED;
  phase = logger ? CARD_CLOSE : IDLE;
  portEXIT_CRITICAL(&mux);
  if (logger) wakeLogger();
}

//----------------------------------------------------------------
// Logger task side
//----------------------------------------------------------------

static void fail(LogFilesResult why) {
  if (file) file.close();
  openResult = why;
  portENTER_CRITICAL(&mux);
  phase = phase == CARD_CLOSE ? IDLE : FAILED;   // CARD_CLOSE: nobody is waiting any more
  portEXIT_CRITICAL(&mux);
  xSemaphoreGive(delivered);
}

static void openStep(bool recording) {
  if (recording) return fail(LF_RECORDING);
  if (!sdMount()) return fail(LF_NO_CARD);

  if (!listing && !SD.exists(path)) return fail(LF_NOT_FOUND);
  file = SD.open(path, FILE_READ);
  if (!file) return fail(listing ? LF_NO_CARD : LF_NOT_FOUND);
  if (file.isDirectory() != listing) return fail(LF_NOT_FOUND);

  fileSize = listing ? 0 : file.size();
  firstEntry = true;
  if (advance(CARD_OPEN, CARD_READ)) wakeLogger();
  xSemaphoreGive(delivered);
}

// Append one folder entry to the JSON list. Returns false at the end.
static bool listEntry() {
  File entry = file.openNextFile();
  if (!entry) {
    filled += snprintf(buffer + filled, sizeof(buffer) - filled, firstEntry ? "[]" : "]");
    return false;
  }
  if (!entry.isDirectory() && nameOk(entry.name())) {
    // The clock and the card run on local time. Before a GPS fix it reads 1970 or 1980.
    long long t = (long long)entry.getLastWrite() - UTC_OFFSET * 3600LL;
    filled += snprintf(buffer + filled, sizeof(buffer) - filled,
      "%s{\"name\":\"%s\",\"size\":%u,\"time\":%lld}", firstEntry ? "[" : ",",
      entry.name(), (unsigned)entry.size(), t > 1577836800LL ? t : 0LL);
    firstEntry = false;
  }
  entry.close();
  return true;
}

static void readStep(bool (*hurry)()) {
  bool last = false;
  if (listing) {
    unsigned long start = millis();
    // One entry is under 100 bytes
    while (!last && filled < sizeof(buffer) - 128 && millis() - start < 50 && !hurry()) {
      last = !listEntry();
    }
    if (!last && filled == 0) {   // nothing to hand over yet: come back for more
      wakeLogger();
      return;
    }
  } else {
    uint32_t left = fileSize - file.position();   // the size promised to the phone
    size_t want = min(left, (uint32_t)sizeof(buffer));
    filled = want ? file.read((uint8_t *)buffer, want) : 0;
    if (filled != want) return fail(LF_NO_CARD);
    last = left == want;
  }
  if (last) file.close();
  lastBuffer = last;
  advance(CARD_READ, DATA);
  xSemaphoreGive(delivered);
}

void logFilesService(bool recording, bool (*hurry)()) {
  switch (phase) {
    case CARD_OPEN: openStep(recording); break;
    case CARD_READ: readStep(hurry); break;
    default: break;
  }
  if (phase == CARD_CLOSE) {
    if (file) file.close();
    advance(CARD_CLOSE, IDLE);
  }
}

void logFilesAbort() {
  if (phase == IDLE || phase == FAILED) return;
  if (phase == DATA && lastBuffer) return;   // all read already, let it finish
  fail(LF_RECORDING);
}
