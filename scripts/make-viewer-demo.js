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
// Real streets out of Potrero Hill (OpenStreetMap), driven at the logged speed so the route sits on the map
const ROAD = [[37.76113,-122.39921],[37.761,-122.40121],[37.76228,-122.40133],[37.76223,-122.40234],[37.7635,-122.40246],[37.76339,-122.40439],[37.76335,-122.40478],[37.7633,-122.4049],[37.76322,-122.40496],[37.76283,-122.40511],[37.7626,-122.40524],[37.76236,-122.40541],[37.76224,-122.4056],[37.76167,-122.40596],[37.76118,-122.40619],[37.76079,-122.40628],[37.76053,-122.4063],[37.76027,-122.40629],[37.75989,-122.40622],[37.75952,-122.40608],[37.75916,-122.40587],[37.75894,-122.40569],[37.75864,-122.40538],[37.75783,-122.40429],[37.75753,-122.40394],[37.75709,-122.40356],[37.75685,-122.40341],[37.75661,-122.4033],[37.75623,-122.40317],[37.7557,-122.40309],[37.75308,-122.40284],[37.75229,-122.40285],[37.75176,-122.40292],[37.75111,-122.40308],[37.74523,-122.40494],[37.74478,-122.40512],[37.74432,-122.40536],[37.74389,-122.40566],[37.74212,-122.4071],[37.74151,-122.40746],[37.74098,-122.40768],[37.74034,-122.40787],[37.73968,-122.40798],[37.73902,-122.40801],[37.73837,-122.40796],[37.7378,-122.40787],[37.73741,-122.40777],[37.7369,-122.40759],[37.7364,-122.40736],[37.73579,-122.40703],[37.73436,-122.40615],[37.73306,-122.40538],[37.73218,-122.40489],[37.73073,-122.40416],[37.73026,-122.40389],[37.73049,-122.40392],[37.73159,-122.4044],[37.73165,-122.40439],[37.73176,-122.40431],[37.73185,-122.4041],[37.73295,-122.40467],[37.73367,-122.40351]];
const MI = (p, q) => Math.hypot((q[0] - p[0]) * 69.09, (q[1] - p[1]) * 54.7);
let leg = 0, along = 0;
function move(miles) {
  along += miles;
  while (leg < ROAD.length - 2 && along > MI(ROAD[leg], ROAD[leg + 1])) along -= MI(ROAD[leg], ROAD[++leg]) || 0;
  const [p, q] = [ROAD[leg], ROAD[leg + 1]], f = Math.min(1, along / MI(p, q));
  return [p[0] + (q[0] - p[0]) * f, p[1] + (q[1] - p[1]) * f];
}
const out = ['12/24/2026 9:00:00 SIMULATED', lines[0] + ',isp2Stale,rpm', lines[1] + ',(flag),(rpm)'];
for (const l of lines.slice(2)) {
  const c = l.split(','), t = +c[0], running = +c[col('oilp')] > 0, lost = t > 60 && t < 63;
  const [lat, lon] = move(+c[col('speed')] * 0.08 / 3600);
  c[col('lat')] = lat.toFixed(7); c[col('lon')] = lon.toFixed(7);
  c[col('map')] = (-c[col('map')]).toFixed(2);
  if (running && +c[col('vss')] < 2) c[col('map')] = (-11 - (t * 7 % 1)).toFixed(2);   // this cam idles near 11 inHg
  if (lost) c[col('afr')] = c[col('afr1')] = '0.00';
  c.push(lost ? 1 : 0, running ? Math.round(nextRpm(+c[col('speed')]) / 10) * 10 : 0);
  out.push(c.join(','));
}
fs.writeFileSync(path.join(root, 'csv/simulated_all_sensors.csv'), out.join('\r\n') + '\r\n');
console.log(`${out.length - 3} rows`);
