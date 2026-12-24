/**
 *  Analog Bridge — Demo Mode Replay
 *
 *  Parses the embedded demo CSV (Potrero Hill → Portola Valley) and
 *  replays it through the same update() function used by the live
 *  WebSocket feed. Runs only with ?demo in the address or when the page is
 *  opened via file://, never in place of a lost connection.
 *
 *  Replay rate: 80ms (12.5Hz), one CSV row per tick, matching WS_BROADCAST_MS.
 */

import { DEMO_CSV } from './demo-data.js';
import { demoRpm } from './demo-rpm.js';

let demoRows = null;
let demoIdx = 0;
let maxKf = 0;

const REPLAY_MS = 80;

/**
 * Parse the CSV string into an array of WebSocket-format JSON objects.
 * Column order must match sd_logger.cpp:
 *   time,lat,lon,speed,alt,dir,sats,accx,accy,accz,rotx,roty,rotz,
 *   magx,magy,magz,imuTemp,afr,afr1,vss,map,oilp,coolant,gpsStale,keyframe
 */
function parseDemoData() {
  const lines = DEMO_CSV.trim().split('\n');
  const rows = [];

  // Skip header (line 0) and units (line 1)
  for (let i = 2; i < lines.length; i++) {
    const c = lines[i].split(',');
    if (c.length < 25) continue;

    rows.push({
      t:   parseFloat(c[0]),
      gps: {
        lat:   parseFloat(c[1]),
        lon:   parseFloat(c[2]),
        spd:   parseFloat(c[3]),
        alt:   parseFloat(c[4]),
        dir:   parseFloat(c[5]),
        sat:   parseInt(c[6], 10),
        stale: c[23] === '1',
      },
      imu: {
        ax:  parseFloat(c[7]),
        ay:  parseFloat(c[8]),
        az:  parseFloat(c[9]),
        gx:  parseFloat(c[10]),
        gy:  parseFloat(c[11]),
        gz:  parseFloat(c[12]),
        mx:  parseFloat(c[13]),
        my:  parseFloat(c[14]),
        mz:  parseFloat(c[15]),
        tmp: parseFloat(c[16]),
      },
      eng: {
        afr:  parseFloat(c[17]),
        afr1: parseFloat(c[18]),
        vss:  parseFloat(c[19]),
        map:  -parseFloat(c[20]), // the logger sends vacuum as negative
        oil:  parseFloat(c[21]),
        clt:  parseFloat(c[22]),
      },
      ign: parseFloat(c[21]) < 5 ? 12.4 : 14.1,
      rec: {
        on:   true,
        file: 'potrero_280_portola_demo.csv',
        rows: i - 1,
        dur:  parseFloat(c[0]),
        kf:   parseInt(c[24], 10) || 0,
      },
    });
  }

  // Not in the demo CSV either
  const rpm = demoRpm(rows.map(r => ({ mph: r.gps.spd, oil: r.eng.oil, vac: -r.eng.map })));
  rows.forEach((r, i) => { r.eng.rpm = rpm[i]; });
  return rows;
}

/**
 * Start demo replay, calling updateFn with each frame at 12.5Hz.
 * Loops until the page is closed.
 */
export function startDemo(updateFn) {
  if (!demoRows) demoRows = parseDemoData();
  demoIdx = 0;
  maxKf = 0;

  setInterval(() => {
    if (demoIdx >= demoRows.length) {
      // Loop — brief visual reset
      demoIdx = 0;
      maxKf = 0;
    }

    const row = demoRows[demoIdx];

    // Track cumulative keyframe count (rec.kf in WS is running total)
    if (row.rec.kf > 0 && row.rec.kf > maxKf) maxKf = row.rec.kf;
    row.rec.kf = maxKf;
    row.rec.rows = demoIdx;

    updateFn(row);
    demoIdx++;
  }, REPLAY_MS);
}
