/**
 *  Analog Bridge — Log Files for Download
 *
 *  Lets the web server list and read the logs on the SD card without touching
 *  the card itself. The logger task does all card access, in small steps
 *  between its other work, and hands the data over in a buffer.
 *
 *  Recording always wins: nothing opens while recording, and a transfer in
 *  progress is cut off when a recording starts.
 */
#ifndef AB_LOG_FILES_H
#define AB_LOG_FILES_H

#include <Arduino.h>

enum LogFilesResult : uint8_t {
  LF_OK,
  LF_RECORDING,   // stop recording first
  LF_BUSY,        // another transfer is running, or the card is slow
  LF_NO_CARD,
  LF_NOT_FOUND
};

//----------------------------------------------------------------
// Web server side. One transfer at a time.
//----------------------------------------------------------------

// `wake` must make the logger task call logFilesService() soon.
void logFilesInit(void (*wake)());

// Start sending the file `name`, or the list of logs as JSON if it is null.
// Waits up to LOG_FILES_OPEN_MS. `size` is set for files only.
// After LF_OK, call logFilesClose() when done, whatever happens.
LogFilesResult logFilesOpen(const char *name, uint32_t &size);

// Copy out up to `len` bytes. Sets `wait` if the card has not delivered yet.
// 0 bytes without `wait` means the end.
size_t logFilesRead(uint8_t *buf, size_t len, bool &wait);

// True once a recording or a card error has cut the transfer off
bool logFilesAborted();
void logFilesClose();

//----------------------------------------------------------------
// Logger task side
//----------------------------------------------------------------

// Do one step of card work, if any is waiting. `hurry` returns true when
// something more urgent has turned up.
void logFilesService(bool recording, bool (*hurry)());

// Cut off any transfer and let go of the card
void logFilesAbort();

#endif // AB_LOG_FILES_H
