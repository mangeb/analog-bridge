# Analog Bridge Log Viewer

`tools/log-viewer.html` has no dependencies. Double-click it and drop one or more logs on it. Keep `log-viewer-map.js` in the same folder for the street map; without it the route is drawn on a plain background. It replaces LogWorks for reading logs, and is meant to replace `tools/log-analyzer.html`.

## Modes

The first four share the time bar at the bottom. Zooming there, or in Timeline, changes what Timeline, Fuel and Map show. Overview always covers the whole drive.

| Mode | Question it answers |
|---|---|
| Overview | What needs a look in this drive, and which sensors worked? |
| Timeline | What was everything doing at this moment? |
| Fuel | Where is it rich or lean against the targets, by RPM and vacuum, and in each full-throttle pull? |
| Map | Where on the road did it happen, and with what G-forces? |
| Compare | Which carburetor circuits got closer to target after a change? |

Keys: space plays, arrows step 1 s (shift: 10 s), 1 to 5 switch mode, Ctrl+wheel zooms the Timeline.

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

## Carburetor circuits

There is no throttle sensor, so the circuit is worked out from RPM and vacuum. Targets and limits can be changed in Fuel, and the browser remembers them. Defaults:

| Driving | When | Circuit | AFR target |
|---|---|---|---|
| Idle | under 1150 rpm | Idle mixture screws | 13.5 to 14.0 |
| Idle cruise | 12 to 18 inHg, under 2200 rpm | Transfer slots and idle feed | 13.5 to 14.5 |
| Cruise | 12 to 18 inHg, over 2200 rpm | Primary main jets | 14.2 to 14.7 |
| Part throttle | 4.5 to 12 inHg | Primary main jets | 13.5 to 14.0 |
| Tip-in | 1 s after vacuum drops 4 inHg | Accelerator pump and squirter | 11.5 to 12.8 |
| Under load | 3 to 4.5 inHg | Power valve and PVCR | 12.0 to 12.8 |
| Full throttle | under 3 inHg | Main jets, power valve, secondaries | 12.2 to 12.8 |
| Off throttle | over 18 inHg | Idle circuit, throttle closed | none |

The first match counts. These limits are starting values, not measured on the car. Set "under load" to the primary power valve rating.

## Colors

AFR, oil pressure and oil temperature are green, amber or red; everything else keeps one color. AFR is judged against the target of the circuit in use at that moment. The oil and temperature levels are in `LIMITS` in the script and are general rules of thumb.

## Comparing drives

Compare averages AFR per circuit in both drives, using only sensors that worked in both, and leaves out running with oil under 160 °F. "Closer" or "further" needs a move of more than 0.15 AFR relative to the target. A steady circuit needs 15 s in both drives, and tip-in, under load and full throttle need 8 s; otherwise it says too little data.

## Notes

"What did you change for this drive?" and notes at a moment are kept in the browser, and are written into the file by "Save log with notes", as lines on top of the CSV:

    # setup "Jets 80/86"
    # note 130.98 "Bog when I floor it"

Dictate shows only where the browser offers speech recognition. A phone keyboard's own microphone also works.

## Taking a drive to an AI chat

"Take it to an AI chat" makes one text file of about 20 KB: your question, the car, notes, AFR by circuit, every pull, the RPM and vacuum table, a comparison if chosen, and a summary of the drive. GPS positions are left out. Nothing is sent anywhere; paste or upload it yourself.

## Street map

`log-viewer-map.js` holds every street around San Francisco Bay and the main roads of California, so it works offline. `scripts/make-viewer-map.py` rebuilds it or covers another area. Data © OpenStreetMap contributors, Overture Maps Foundation, under the [ODbL](https://opendatacommons.org/licenses/odbl/).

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

Opening logs straight from the ESP32.
