/**
 *  Analog Bridge — Warnings
 *
 *  A gauge tile changes colour as soon as its reading is out of limits. The
 *  large warning needs the fault to last a moment, so one odd packet can't
 *  raise it. Tapping it hides it until that fault clears.
 */
import { limits } from './limits.js';

const RUNNING_RPM = 400;
const since = {}, hidden = {};

function lasts(key, bad, ms, now) {
  if (!bad) { delete since[key]; delete hidden[key]; return false; }
  since[key] ??= now;
  return now - since[key] >= ms && !hidden[key];
}

export const hideWarning = key => { hidden[key] = true; };
export const oilLimit = rpm => (rpm >= limits.oilRpm ? limits.oilRun : limits.oilIdle);
export const isRunning = rpm => rpm >= RUNNING_RPM;

/**
 * r: { stale, rpm, oil, temp, afr: [a, b], vac, volts }
 * Returns { tiles: {id: 'near'|'bad'}, plate: {key, title, text} | null }
 */
export function check(r, now = performance.now()) {
  const tiles = {}, plates = [];
  const running = !r.stale && isRunning(r.rpm);
  const add = (key, bad, ms, title, text) => { if (lasts(key, bad, ms, now)) plates.push({ key, title, text }); };

  // The tile goes red even with no RPM, in case it is only the RPM wire that
  // is off. The large warning needs a running engine.
  const oilMin = oilLimit(r.rpm);
  const oilLow = !r.stale && r.oil < oilMin;
  if (oilLow) tiles.oil = 'bad';
  add('oil', oilLow && running, 300, 'Low oil pressure', `${Math.round(r.oil)} psi, limit ${oilMin}`);

  const underLoad = running && r.vac < limits.load;
  r.afr.forEach((afr, i) => {
    // 0 is "no reading", which the sensor also sends when very lean
    const lean = underLoad && afr > limits.lean, lost = running && !(afr > 0);
    if (lean) tiles['afr' + (i + 1)] = 'bad';
    else if (lost) tiles['afr' + (i + 1)] = 'near';
    add('lean' + i, lean, 300, `Lean, sensor ${i + 1}`, `${afr?.toFixed(1)} AFR under load`);
    add('lost' + i, lost && underLoad, 600, `No AFR ${i + 1} reading`, 'Under load. Could be very lean');
  });

  const hot = !r.stale && r.temp >= limits.temp;
  if (hot) tiles.temp = 'bad';
  else if (!r.stale && r.temp >= limits.temp - 20) tiles.temp = 'near';
  add('temp', hot, 1000, 'Oil too hot', `${Math.round(r.temp)} °F, limit ${limits.temp}`);

  const flat = running && r.volts < limits.volts;
  if (flat) tiles.volt = 'near';
  add('volt', flat, 5000, 'Low battery', `${r.volts?.toFixed(1)} V with the engine running`);

  return { tiles, plate: plates[0] || null };
}
