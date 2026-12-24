/**
 *  Analog Bridge — ISP2 UART handling. The protocol is in isp2_parser.h.
 */
#include "isp2.h"
#include "config.h"
#include <Arduino.h>
#include <HardwareSerial.h>

static HardwareSerial isp2Serial(ISP2_UART_NUM);
static Isp2Parser parser;

void isp2Init() {
  isp2Serial.setRxBufferSize(ISP2_RX_BUFFER);   // must come before begin()
  isp2Serial.begin(ISP2_BAUD, SERIAL_8N1, ISP2_RX_PIN, ISP2_TX_PIN);
  Serial.println("INF: ISP2 @ 19200");
}

bool isp2Read(EngineData &out) {
  bool fresh = false;
  while (isp2Serial.available() > 0) {
    if (parser.feed(isp2Serial.read(), millis())) fresh = true;
  }
  if (fresh) out = parser.engine;
  return fresh;
}

const Isp2Parser& isp2GetParser() { return parser; }
