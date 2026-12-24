/**
 *  Analog Bridge — ISP2 (Innovate Motorsports) Module
 *
 *  Reads the gauge daisy chain on UART2: oil pressure and temperature, two
 *  AFRs, RPM, vacuum and vehicle speed, one packet every 82 ms.
 */
#ifndef AB_ISP2_H
#define AB_ISP2_H

#include "isp2_parser.h"

// Initialize UART2 for ISP2 at 19200 baud.
void isp2Init();

// Process received bytes. Non-blocking. Returns true and fills `out` when a
// good packet has arrived. Call from the ISP2 task only.
bool isp2Read(EngineData &out);

// Counters and raw values, for diagnostics
const Isp2Parser& isp2GetParser();

#endif // AB_ISP2_H
