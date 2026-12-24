#!/usr/bin/env node
/**
 *  Turns the simulated Potrero Hill drive into a log exactly as firmware 1.3.2 and
 *  2.1.0 write it: 27 columns, negative vacuum, logged RPM, and the gauge-lost flag.
 *  It adds three seconds of lost gauges so the viewer's gaps can be seen.
 *
 *  Usage:  node scripts/make-viewer-demo.js   ->  csv/simulated_all_sensors.csv
 */
const fs = require('fs'), path = require('path');
const root = path.resolve(__dirname, '..');
const lines = fs.readFileSync(path.join(root, 'csv/potrero_280_portola_demo.csv'), 'utf8').trim().split(/\r?\n/);
const head = lines[0].split(','), col = n => head.indexOf(n);

// TKO 600 gears, 3.73 axle, 7.316 ft tyre (docs/tuning/tuning-log.md)
const GEARS = [2.87, 1.89, 1.28, 1.0, 0.64], UP = [28, 45, 62, 90];
const inGear = (mph, g) => mph * 88 * 3.73 * GEARS[g] / 7.316;
let gear = 0, clutch = 0, rpm = 900;
function nextRpm(mph) {          // a manual box: half a second of clutch per shift, neutral when nearly stopped
  const want = mph > UP[gear] ? gear + 1 : gear && mph < UP[gear - 1] - 8 ? gear - 1 : gear;
  if (want !== gear) { gear = want; clutch = 6; }
  const road = inGear(mph, gear);
  if (clutch > 0 || road < 900) { clutch--; rpm += (Math.max(900, road * 0.85) - rpm) * 0.35; } else rpm = road;
  return rpm;
}
const out = ['12/24/2026 9:00:00 SIMULATED', lines[0] + ',isp2Stale,rpm', lines[1] + ',(flag),(rpm)'];
for (const l of lines.slice(2)) {
  const c = l.split(','), t = +c[0], running = +c[col('oilp')] > 0, lost = t > 60 && t < 63;
  c[col('map')] = (-c[col('map')]).toFixed(2);
  if (running && +c[col('vss')] < 2) c[col('map')] = (-11 - (t * 7 % 1)).toFixed(2);   // this cam idles near 11 inHg
  if (lost) c[col('afr')] = c[col('afr1')] = '0.00';
  c.push(lost ? 1 : 0, running ? Math.round(nextRpm(+c[col('speed')]) / 10) * 10 : 0);
  out.push(c.join(','));
}
fs.writeFileSync(path.join(root, 'csv/simulated_all_sensors.csv'), out.join('\r\n') + '\r\n');
console.log(`${out.length - 3} rows`);
