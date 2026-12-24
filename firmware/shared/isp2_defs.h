/**
 *  Analog Bridge — ISP2 Protocol Definitions
 *
 *  Innovate Motorsports ISP2 serial protocol constants and
 *  raw-to-unit conversion macros. Platform-agnostic.
 *
 *  Daisy-chain order (as wired on the 1969 Nova):
 *  (order and scales taken from the 2020-10-11 LogWorks recording):
 *    MTX-D oil gauge:   aux0=oil pressure, aux1=temperature
 *    LC-2, DLG-1:       wideband AFR x2
 *    MTX-D boost gauge: aux2=RPM, aux3=MAP
 *    SSI-4 Plus:        aux4=VSS, aux5-7 unused
 */
#ifndef AB_ISP2_DEFS_H
#define AB_ISP2_DEFS_H

//----------------------------------------------------------------
// ISP2 Protocol Constants
//----------------------------------------------------------------
#define ISP2_BAUD          19200
#define ISP2_H_SYNC_MASK   0xA2   // High sync byte: bits 7,5,1 set
#define ISP2_L_SYNC_MASK   0x80   // Low sync byte: bit 7 set
#define ISP2_LC1_FLAG      0x40   // Bit 14 in high byte = LC-1 sub-packet
#define ISP2_MAX_WORDS     16     // Max words per packet
#define ISP2_TIMEOUT_MS    200    // Resync if payload stalls this long

//----------------------------------------------------------------
// Aux channel conversions, from the raw 10-bit value
//----------------------------------------------------------------

#define AUX_OILP_PSI(raw)   ((raw) * (145.0f / 1023.0f))
#define AUX_COOLANT_F(raw)  (120.0f + (raw) * (160.0f / 1023.0f))
#define AUX_RPM(raw)        ((raw) * 10.0f)
// Negative = vacuum. Fitted between -20 and 0 inHg only.
#define AUX_MAP_INHG(raw)   ((raw) * 0.11637f - 30.0f)

//----------------------------------------------------------------
// VSS (Vehicle Speed Sensor) calibration
// Derived from: 235/70R15 tire, 3.73 final drive, 17-tooth reluctor
//   Wheel circumference: 2.23 m (710 mm dia)
//   VSS @ 100 mph: 1271 Hz → 12.71 Hz per MPH
// SSI-4 frequency mode: 0-1023 maps linearly to 0..SSI4_VSS_FREQ_MAX Hz (unverified)
//----------------------------------------------------------------
#define SSI4_VSS_FREQ_MAX  1500.0f  // Hz — SSI-4 configured max
#define VSS_HZ_PER_MPH     12.71f   // Hz per MPH for this drivetrain
#define AUX_VSS_MPH(raw)   (((raw) / 1023.0f * SSI4_VSS_FREQ_MAX) / VSS_HZ_PER_MPH)

#endif // AB_ISP2_DEFS_H
