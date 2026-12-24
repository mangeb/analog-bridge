# Analog Bridge

Datalogger and tuning companion for a 1969 Chevrolet Nova.

Evolved from the **CarDuino** project (2020-2021). Bridges analog engine sensors to digital logging for real-time data capture during tuning sessions.

## The Car

- **Year/Make/Model:** 1969 Chevrolet Nova
- **Engine:** 454ci BBC, 0.030" over (~457ci), 11.5:1 CR, aluminum heads, aggressive cam
- **Carburetor:** Holley 850 CFM vacuum secondary
- **Ignition:** MSD mechanical w/ vacuum advance, 16° initial, 34° total mechanical
- **Transmission:** 5-speed manual
- **Fuel:** 91 octane (California pump gas)

## Sensors & Data Channels

| Channel | Sensor/Source | Protocol | Notes |
|---------|--------------|----------|-------|
| AFR (x2) | Innovate LC-2, then DLG-1 | ISP2 (19200 baud) | Wideband lambda |
| Oil pressure, temperature | Innovate MTX-D 3913 | ISP2 | psi, °F. LogWorks labels the temperature "coolant" |
| RPM, manifold vacuum | Innovate MTX-D 3851 | ISP2 | rpm, inHg |
| Vehicle speed | Innovate SSI-4 Plus, input 1 | ISP2 | Reluctor. Inputs 2-4 unused |
| GPS | u-blox (NEO-series) | NMEA via serial | Lat, lon, speed, altitude, heading |
| Accelerometer | MPU-9250 | I2C | 3-axis (g) |
| Gyroscope | MPU-9250 | I2C | 3-axis (deg/s) |

## Firmware Targets

| Target | Status | Notes |
|--------|--------|-------|
| Arduino (Uno/Mega) | Active — running in car | Original CarDuino platform |
| ESP32-S3 | 2.3.0, never run on hardware | WiFi dash and log downloads. Wiring: `hardware/kicad/nova-logger-v2.pdf` |

## Log Format

CSV at ~12Hz with columns:
```
time,lat,lon,speed,alt,dir,sats,accx,accy,accz,rotx,roty,rotz,magx,magy,magz,imuTemp,afr,afr1,vss,map,oilp,coolant,gpsStale,keyframe,isp2Stale,rpm
```

## Folder Structure

```
analog-bridge/
├── firmware/
│   ├── arduino/          # Arduino target (current)
│   ├── esp32/            # ESP32-S3 target (V2)
│   └── shared/           # Common code between targets
├── hardware/
│   ├── wiring/           # Wiring diagrams, pinouts
│   └── sensors/          # Sensor datasheets and specs
├── docs/
│   ├── car/              # Engine specs, tuning notes
│   ├── protocols/        # ISP2 protocol docs
│   └── tuning/           # Tuning session notes and targets
├── tools/
│   └── analysis/         # Python/scripts for log analysis
└── logs/                 # Raw log files from sessions
```

See [docs/upload.md](docs/upload.md) before loading the firmware onto the car's Mega.

## Known Issues

- VSS scale is unverified: in the 2020 recording that input only read zero, half or full scale. Set its frequency range in LM Programmer to match `SSI4_VSS_FREQ_MAX`
- CarDuino logs (`CLOG1.CSV`, `CLOG2.CSV`) hold random placeholder numbers for AFR, RPM, vacuum, oil and coolant. Only their GPS and motion data is real
- GPS date filename uses hardcoded timezone offset (-7)
- The firmware does not fit an Uno: built with the real SD and IMU libraries it is about 6 KB over the 32 KB limit, before AltSoftSerial. Use a Mega.
- AltSoftSerial on Uno claims pin 10 (PWM) which is also SD CS — may conflict; Mega uses Serial2 and avoids this
- AltSoftSerial 80-byte RX buffer can overflow at 19200 baud between 80ms reads — some ISP2 packets may be dropped (acceptable at ~12Hz)

### Fixed in firmware 1.2.0 (Mega)

Tested in an ATmega2560 simulator, not yet in the car.

- GPS lost every fix at 115200 baud/5 Hz: the 64-byte UART buffer overflowed between reads. Both serial inputs now go through larger, interrupt-filled buffers.
- One lost ISP2 byte logged a false row (AFR 57, 89 mph). Damaged or unexpected packets are now dropped and counted; type `i` to see the counts.
- O2 percent (free air or very lean) was logged as AFR 10.4. It is now 0, meaning no reading.
- New last column `isp2Stale` is 1 when the gauge chain has gone quiet, and AFR is logged as 0.
- Magnetometer rows without a new sample held uninitialised values.
- The I2C bus now times out instead of hanging the logger.

### ESP32-S3 firmware 2.3.0

The phone page is now **Analog Bridge Dash**. It works upright or sideways, with a shift light across the top, tach band, large speed, and tiles for oil pressure, oil temperature, both AFRs, vacuum and battery. Peaks and the G meter are on a second screen. The meter has a trail of the last 4 seconds and an outline of the peak in every direction.

- **The shift point and warning limits are placeholders.** The dash says "Limits not set" until they are accepted in Setup. They are saved per phone, not in the logger.
- The tach's red zone starts at the redline, 6000 rpm by default because Magnus thinks the rev limiter is set there. The shift point is the blue mark, 5500 by default.
- Low oil has a second, higher limit above a set RPM. Lean only warns under load (low vacuum), because lean cruise and overrun are normal. A lost AFR reading under load also warns.
- The logger now sends to the phone every 80 ms instead of 200, so the shift light sees every reading.
- Logs page: lists the logs on the SD card and downloads them. Its button takes the place of Keyframe while not recording, because the card can't do both. Keep the key on during a download.
- Readings go blank after 1 second without data. It was 3.
- The page can't keep the phone awake: browsers only allow that over https. Set Auto-Lock to Never.
- The page was tested in Chromium with a simulated logger. The firmware was built with Arduino core 2.0.17 and run in an emulator with simulated WiFi and SD card: recording, the live feed and downloads worked together. Nothing has run on hardware or an iPhone.

### ESP32-S3 firmware 2.2.0

For the V2 wiring. Same log columns, gauge order and GPS fallback as the Mega. Connect to the `AnalogBridge-XXXX` WiFi network and open http://192.168.4.1/. The password is `WIFI_AP_PASSWORD` in `config.h`.

- Logs can be listed and downloaded over WiFi: `/api/logs` and `/api/log?name=X.csv`. The ESP32 must be powered, so leave the key on. Neither works while recording, and starting a recording cuts a download off.
- 2.2.0 moved to newer web libraries, because AsyncTCP 3.3.2 crashed in the emulator when a phone hung up partway through a download.
- 2.0.0 could not record or start WiFi: log paths lacked the leading slash, and the password was one character too short.
- Ignition sense on GPIO6 closes the log when the key goes off. If power returns before the ESP32 dies, it carries on in a new file.
- The dashboard's buttons work, and readings go blank when data stops. Demo data needs `?demo`.
- Built with Arduino core 2.0.17, not with PlatformIO. In an emulator, every row matched the 2020 recording, also with lost bytes. WiFi, the SD card, the motion sensor and the ignition voltage were simulated, so none of those has been proven. Check on the bench that C1 holds power long enough for a real card to finish closing.

### Changed in firmware 1.3.2

- GPS: the 9600 baud fallback added in 1.3.1 often did not start. Text buffered before the baud change was taken for an answer at 115200, so the log had no position. In the simulator, 1.3.1 failed at 4 of 6 GPS start times with no wire from D18, and 1.3.2 at none. With that wire fitted, both work.

### Changed in firmware 1.3.1

Makes it easier to load onto a box wired for the old CarDuino sketches. Simulator only.

- SD card: tries CS on pin 53, then on pin 10, which is what the CarDuino sketches used
- GPS: if the module does not answer at 115200 baud (no wire from D18 to its RX pin), falls back to 9600 baud instead of logging no position

### Changed in firmware 1.3.0

Channel order and scales now come from the 2020-10-11 LogWorks recording, by matching its raw values to its displayed values. The recording is in Dropbox, not in this repo.

- Order was wrong. It is oil pressure, temperature, AFR, AFR, RPM, vacuum, then the SSI-4 Plus. Earlier versions swapped oil and temperature, and logged RPM as vacuum and vacuum as speed.
- RPM is logged, as a new last column.
- 1.2.0 and 1.2.1 rejected every packet when the SSI-4 Plus was in the chain, because they expected four analog channels instead of eight. Both layouts are now accepted.
- The oil scale is the MTX-D gauge's 0-145 psi. The 0-150 psi sender scale from 1.2.1 is gone.
- Tested in an ATmega2560 simulator with packets built from that recording, not on hardware. The ESP32 copy got the same order but was not compiled.

### Fixed (from CarDuino)
- ~~`readISP2()` random data~~ → real ISP2 parser with header sync, LC-1 AFR, and aux channel decoding
- ~~`firstGPSFix == 1`~~ → assignment `= 1`
- ~~`readGyroXYZ` Z-axis bug~~ → correct `&mRotz`
- ~~String concatenation~~ → `printRow()` with direct `print()` calls
- ~~`logFile.flush()` every 80ms~~ → every 1 second
- ~~MPU9250 `while(1)` halt~~ → graceful degradation
- ~~Loop timing drift~~ → fixed `nextSample += 80` interval
