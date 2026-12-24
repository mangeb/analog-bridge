/**
 *  Analog Bridge — Shift light and warning limits
 *
 *  PLACEHOLDERS. Nobody has given limits for this engine, so the dash says
 *  "Limits not set" until the driver accepts or changes them in Setup. They
 *  are kept in the phone's own storage, not in the logger.
 */
export const FIELDS = [
  // key, label, unit, placeholder, step, min, max, decimals
  ['lights', 'Shift lights begin', 'rpm', 4500, 100, 1000, 9000, 0],
  ['shift', 'Shift now', 'rpm', 5500, 100, 1500, 9500, 0],
  ['red', 'Redline (rev limiter)', 'rpm', 6000, 100, 2000, 9500, 0], // Magnus thinks the limiter is at 6000
  ['top', 'Tach full scale', 'rpm', 7000, 500, 3000, 10000, 0],
  ['oilIdle', 'Low oil pressure', 'psi', 10, 1, 0, 80, 0],
  ['oilRun', 'Low oil pressure at speed', 'psi', 30, 1, 0, 100, 0],
  ['oilRpm', '"At speed" is above', 'rpm', 3000, 100, 1000, 8000, 0],
  ['temp', 'High oil temperature', '°F', 260, 5, 150, 350, 0],
  ['lean', 'Lean under load, above', 'AFR', 14, 0.1, 11, 18, 1],
  ['load', '"Under load" is vacuum below', 'inHg', 5, 0.5, 0, 20, 1],
  ['volts', 'Low battery, engine running', 'V', 12, 0.1, 9, 15, 1],
];
const KEY = 'nova-dash';

const read = () => { try { return JSON.parse(localStorage.getItem(KEY)) || {}; } catch { return {}; } };
const stored = read();

export const limits = { set: stored.set === true, mode: stored.mode === 'day' ? 'day' : 'night' };
for (const [key, , , placeholder, , min, max] of FIELDS) {
  const v = stored[key];
  limits[key] = typeof v === 'number' && v >= min && v <= max ? v : placeholder;
}
if (stored.shift && !stored.red) limits.red = Math.max(limits.red, limits.shift); // saved before there was a redline
order();

// Keep lights < shift <= redline < full scale. The redline only moves when it
// is changed itself, because it stands for the engine's rev limiter.
function order(changed) {
  if (changed === 'lights') limits.shift = Math.max(limits.shift, limits.lights + 200);
  limits.shift = Math.min(limits.shift, limits.red);
  limits.lights = Math.min(limits.lights, limits.shift - 200);
  limits.top = Math.max(limits.top, Math.ceil((limits.red + 500) / 500) * 500);
}

export function save() {
  try { localStorage.setItem(KEY, JSON.stringify(limits)); } catch { /* private browsing: lasts until reload */ }
}

export function nudge(key, direction) {
  const [, , , , step, min, max] = FIELDS.find(f => f[0] === key);
  limits[key] = Math.min(max, Math.max(min, Math.round((limits[key] + direction * step) * 10) / 10));
  order(key);
  save();
}

export function resetLimits() {
  for (const [key, , , placeholder] of FIELDS) limits[key] = placeholder;
  limits.set = false;
  save();
}
