# Loading the logger firmware onto the Mega

Not yet tried on the real box. Do the first two steps before uploading anything.

## 1. See what is on it now

Plug in USB, open the Arduino Serial Monitor at 115200 baud, and save what it prints. Opening the port restarts the board, so don't do it during a recording.

| First lines | What it means |
|---|---|
| `INF: Debug Port - Configured` | Old CarDuino sketch. SD chip select is on pin 10, GPS runs at 9600, and the engine columns are random numbers |
| `Analog Bridge  v1.x` and `Board: Mega 2560` | A build from this repo. Same pins as 1.3.1 |
| Anything else | Stop and work out what it is first |

## 2. Back it up

Copy the SD card. Then read the board's memory (use your own COM port, with the Serial Monitor closed):

```
avrdude -p m2560 -c wiring -P COM5 -b 115200 -D -U flash:r:nova-backup.hex:i -U eeprom:r:nova-eeprom.hex:i
```

Read it twice and compare the files. The result is the compiled program, not the source. It can be written back to a Mega 2560, but not edited.

To go back:

```
avrdude -p m2560 -c wiring -P COM5 -b 115200 -D -U flash:w:nova-backup.hex:i
```

The backup also holds the bootloader area, which can't be rewritten over USB, so the final verify may complain there. The restore has not been tested.

## 3. Pins

| Signal | CarDuino sketch | Firmware 1.3.1 | Change needed |
|---|---|---|---|
| Record button | D2, high when pressed | same | none |
| Button LED | D3 | same | none |
| Motion sensor | I2C, D20/D21 | same | none |
| SD data | D50, D51, D52 | same | none |
| SD chip select | 10 | 53, then 10 | none. 1.3.0 tried only 53 |
| GPS TX to Mega | D19 | same | none |
| Mega to GPS RX | D18, used only on command | D18, used at every boot | Without it, GPS runs at 1 Hz instead of 5 Hz. 1.3.0 got no GPS at all |
| Gauges | not read | D17, through the MAX3232 | Add this wire if it isn't there |

The CarDuino column assumes the sketch was built for a Mega. On an Uno the pins differ and this firmware does not fit.

## 4. Upload

Arduino IDE: board "Arduino Mega or Mega 2560", processor "ATmega2560". Libraries: SD, NeoGPS, FaBo 9Axis MPU9250.

Then type `v` in the Serial Monitor for the status, and make a short recording. `gpsStale` and `isp2Stale` should both be 0.
