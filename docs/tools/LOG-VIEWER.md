# Log viewer

`tools/log-viewer.html` is one file with no dependencies. Double-click it and drop a log on it. It replaces LogWorks for reading logs, and is meant to replace `tools/log-analyzer.html`.

## Modes

All four share the time bar at the bottom. Zooming there, or in Timeline, changes what Timeline, Fuel and Map show. Overview always covers the whole drive.

| Mode | Question it answers |
|---|---|
| Overview | What needs a look in this drive, and which sensors worked? |
| Timeline | What was everything doing at this moment? |
| Fuel | Where is it rich or lean against the targets, by RPM and vacuum, and in each full-throttle pull? |
| Map | Where on the road did it happen, and with what G-forces? |

Keys: space plays, arrows step 1 s (shift: 10 s), 1 to 4 switch mode, Ctrl+wheel zooms the Timeline.

## Files it opens

- Firmware 1.3.x and 2.x CSV (27 columns), and the older 25-column files
- LogWorks CSV exports, with several sessions, and MegaLogViewer `.msl` text files
- CLOG1/CLOG2 from the 2020 CarDuino sketch. Its engine columns are random numbers, so they are hidden

LogWorks `.log` and `.dif` files are binary: export them as CSV first.

## How data is treated

- Vacuum is shown as a positive number, whichever sign the file uses.
- RPM is only ever the logged value, never estimated from speed.
- Gauge or GPS readings flagged as lost are gaps, not zeros.
- An AFR sensor that draws a dead straight line for 20 s is treated as failed and left out.
- A reading of 7.35 AFR is a sensor warming up and is left out. Readings of 20 and up are left out of the table and state averages.
- AFR 1 and AFR 2 are the sensors' order in the gauge chain (LC-2, then DLG-1). Which bank each is on has not been confirmed.
- The `coolant` column is labelled oil temp, because that is what the gauge on it measures.

Default AFR targets and vacuum limits are in `STATES` at the top of the script. Targets can be changed in Fuel, and the browser remembers them.

## Gear

The gear comes from the ratio of logged RPM to speed, using the ratios, axle and tire in Car setup (defaults from `docs/tuning/tuning-log.md`). It needs both channels. Wheel speed is used if it agrees with GPS, otherwise GPS speed, corrected for its delay. A steady ratio within 7% of a gear counts as that gear. Clutch in, neutral and shifts show as no gear. If the whole drive sits a few percent off the setup, Overview says so: usually a tire size.

Coasting in neutral near 1200 rpm at a speed that happens to fit a gear can still show that gear.

Checked against a made-up drive with known gears: over 97% of the gears shown were right, and at least 93% of the time in gear was found. Not yet checked against a real drive with speed.

## Engine sound

Off until switched on. Firing order 1-8-4-3-6-5-7-2 split over two banks, pitch from logged RPM, load from vacuum, with crackle on a closed throttle.

## Tests

`node --test tools/tests/log-viewer.test.js`

`csv/simulated_all_sensors.csv` is a made-up drive in the current firmware format, from `scripts/make-viewer-demo.js`.

## Not built yet

Comparing two drives, and opening logs straight from the ESP32.
