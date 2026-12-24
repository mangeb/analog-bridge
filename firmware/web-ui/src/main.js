/**
 *  Analog Bridge — Live Dash
 *
 *  Connects to ws://<host>/ws and shows each JSON frame from the logger
 *  (webBroadcast() in web_server.cpp).
 *
 *  When data stops, the readings go blank and it keeps trying to reconnect.
 *  Demo data (simulated Potrero Hill → Portola Valley route) only runs when
 *  asked for with ?demo, or when opened as a standalone file, and shows a
 *  banner the whole time.
 */
import { startDemo } from './demo.js';
import { FIELDS, limits, save, nudge, resetLimits } from './limits.js';
import { setRpm, testLamps, draw as drawTach } from './tach.js';
import { logsState, logsOpen } from './logs.js';
import { check, hideWarning, oilLimit, isRunning } from './warnings.js';

const $ = id => document.getElementById(id);
const make = (tag, props = {}, ...children) => {
  const e = Object.assign(document.createElement(tag), props);
  e.append(...children);
  return e;
};
const known = v => typeof v === 'number' && Number.isFinite(v);
const fmt = (v, digits = 0) => (known(v) ? v.toFixed(digits) : '--');

//----------------------------------------------------------------
// Gauge tiles
//----------------------------------------------------------------
const TILES = [
  // id, label, unit, decimals, bar from, bar to
  ['oil', 'Oil pressure', 'psi', 0, 0, 80],
  ['temp', 'Oil temp', '°F', 0, 120, 280],
  ['afr1', 'AFR 1', '', 1, 10, 18],
  ['afr2', 'AFR 2', '', 1, 10, 18],
  ['vac', 'Vacuum', 'inHg', 1, 0, 25],
  ['volt', 'Battery', 'V', 1, 10, 16],
];
const tiles = {};
for (const [id, label, unit, digits, from, to] of TILES) {
  const value = make('b', { textContent: '--' }), fill = make('i'), tick = make('u', { hidden: true });
  const box = make('section', { id, className: 'tile' + (['oil', 'afr1', 'vac'].includes(id) ? ' left' : '') },
    make('h2', { textContent: label }), make('p', {}, value, ' ' + unit), make('div', { className: 'bar' }, fill, tick));
  box.style.gridArea = id;
  $('view-drive').append(box);
  const percent = v => Math.min(100, Math.max(0, (v - from) / (to - from) * 100));
  tiles[id] = {
    box,
    show(v) { value.textContent = fmt(v, digits); fill.style.width = known(v) ? percent(v) + '%' : 0; },
    limit(v) { tick.hidden = false; tick.style.left = percent(v) + '%'; },
  };
}

function showLimitTicks(rpm) {
  tiles.oil.limit(oilLimit(rpm));
  tiles.temp.limit(limits.temp);
  tiles.afr1.limit(limits.lean);
  tiles.afr2.limit(limits.lean);
  tiles.volt.limit(limits.volts);
}

//----------------------------------------------------------------
// Centre: speed, or speed made small beside a warning or message
//----------------------------------------------------------------
let view = 'drive', plateKey = null;
function showPlate(plate, info = false) {
  if (!info && plate && plate.key !== plateKey && view !== 'drive') openView('drive'); // a new warning
  plateKey = info ? null : plate?.key ?? null;
  $('plate').hidden = !plate;
  $('speed').classList.toggle('warned', !!plate);
  if (!plate) return;
  $('plate').classList.toggle('info', info);
  $('plate-title').textContent = plate.title;
  $('plate-text').textContent = plate.text;
}
$('plate').addEventListener('click', () => {
  if (!plateKey) return;
  hideWarning(plateKey);
  showPlate(null);
});

//----------------------------------------------------------------
// Peaks, kept until reset or until the page is reloaded
//----------------------------------------------------------------
const PEAKS = [
  // key, label, unit, decimals, compare
  ['rpm', () => 'Highest rpm', '', 0, Math.max],
  ['spd', () => 'Top speed', 'mph', 0, Math.max],
  ['temp', () => 'Hottest oil', '°F', 0, Math.max],
  ['oil', () => `Lowest oil above ${limits.oilRpm} rpm`, 'psi', 0, Math.min],
  ['lean', () => 'Leanest AFR under load', '', 1, Math.max],
  ['accel', () => 'Acceleration', 'g', 2, Math.max],
  ['brake', () => 'Braking', 'g', 2, Math.max],
  ['side', () => 'Cornering', 'g', 2, Math.max],
];
let peaks = {};
const peakCells = {};
for (const [key] of PEAKS) {
  peakCells[key] = [make('dt'), make('dd')];
  $('peaks').append(make('div', {}, ...peakCells[key]));
}
function peak(key, v) {
  if (!known(v)) return;
  const compare = PEAKS.find(p => p[0] === key)[4];
  peaks[key] = key in peaks ? compare(peaks[key], v) : v;
}
function showPeaks() {
  for (const [key, label, unit, digits] of PEAKS) {
    peakCells[key][0].textContent = label();
    peakCells[key][1].textContent = `${fmt(peaks[key], digits)} ${unit}`;
  }
}
$('peaks-reset').addEventListener('click', () => { peaks = {}; showPeaks(); });

function drawG(ax, ay) {
  const c = $('g-canvas'), w = c.clientWidth, h = c.clientHeight, dpr = window.devicePixelRatio || 1;
  if (!w || !h) return;
  c.width = Math.round(w * dpr);
  c.height = Math.round(h * dpr);
  const g = c.getContext('2d'), css = getComputedStyle(document.documentElement);
  g.scale(dpr, dpr);
  const cx = w / 2, cy = h / 2, scale = (Math.min(w, h) / 2 - 12) / 1.2; // 1.2 g to the edge
  g.strokeStyle = css.getPropertyValue('--line');
  g.lineWidth = 2;
  g.beginPath();
  g.moveTo(cx - 1.2 * scale, cy); g.lineTo(cx + 1.2 * scale, cy);
  g.moveTo(cx, cy - 1.2 * scale); g.lineTo(cx, cy + 1.2 * scale);
  g.stroke();
  for (const r of [0.5, 1]) { g.beginPath(); g.arc(cx, cy, r * scale, 0, 7); g.stroke(); }
  g.fillStyle = css.getPropertyValue('--dim');
  g.font = '500 15px "Nova Dash", sans-serif';
  g.fillText('0.5', cx + 4, cy - 0.5 * scale - 4);
  g.fillText('1 g', cx + 4, cy - scale - 4);
  if (!known(ax) || !known(ay)) return;
  // right on screen = to the right, up = forward
  const far = Math.max(1, Math.hypot(ax, ay) / 1.2);
  g.fillStyle = css.getPropertyValue('--ink');
  g.beginPath(); g.arc(cx + ay / far * scale, cy - ax / far * scale, 11, 0, 7); g.fill();
}

//----------------------------------------------------------------
// One frame from the logger, or null when there is no current data
//----------------------------------------------------------------
const IMU = [['ax', 'Accel X', 2], ['ay', 'Accel Y', 2], ['az', 'Accel Z', 2], ['gx', 'Gyro X', 1], ['gy', 'Gyro Y', 1],
  ['gz', 'Gyro Z', 1], ['mx', 'Mag X', 0], ['my', 'Mag Y', 0], ['mz', 'Mag Z', 0], ['tmp', 'Temp °C', 1]];
const imuCells = IMU.map(([, label]) => {
  const value = make('b', { textContent: '--' });
  $('imu').append(make('span', {}, label + ' ', value));
  return value;
});

let recording = null, digitsAt = 0;

function update(d) {
  const eng = d && !d.eng.stale ? d.eng : null;
  const gps = d && !d.gps.stale ? d.gps : null;
  const imu = d?.imu;
  const afr = eng ? [eng.afr, eng.afr1] : [];
  const r = {
    stale: !eng, rpm: eng?.rpm, oil: eng?.oil, temp: eng?.clt, afr, volts: d?.ign,
    vac: eng ? Math.max(0, -eng.map) : undefined, // the logger sends vacuum as negative
  };

  setRpm(known(r.rpm) ? r.rpm : null);
  const now = performance.now();
  if (!known(r.rpm) || now - digitsAt > 150) { // slower than the tach, to stay readable
    digitsAt = now;
    $('rpm').textContent = known(r.rpm) ? Math.round(r.rpm / 10) * 10 : '--';
  }
  $('spd').textContent = fmt(gps?.spd);
  tiles.oil.show(r.oil);
  tiles.temp.show(r.temp > 0 ? r.temp : undefined);
  tiles.afr1.show(afr[0] > 0 ? afr[0] : undefined);
  tiles.afr2.show(afr[1] > 0 ? afr[1] : undefined);
  tiles.vac.show(r.vac);
  tiles.volt.show(r.volts);
  showLimitTicks(r.rpm);

  const result = check(r, now);
  for (const id in tiles) {
    tiles[id].box.classList.toggle('bad', result.tiles[id] === 'bad');
    tiles[id].box.classList.toggle('near', result.tiles[id] === 'near');
  }
  if (!d) showPlate({ title: 'No data', text: 'Trying to reach the logger' }, true);
  else if (!eng) showPlate({ title: 'Gauges silent', text: 'Nothing from the gauge chain' }, true);
  else showPlate(result.plate);

  $('gps').textContent = !d ? 'GPS --' : gps ? `GPS ${gps.sat} sats` : 'No GPS fix';
  $('gps').classList.toggle('bad', !!d && !gps);

  if (d) {
    peak('rpm', r.rpm);
    peak('spd', gps?.spd);
    peak('temp', r.temp);
    if (r.rpm >= limits.oilRpm) peak('oil', r.oil);
    if (isRunning(r.rpm) && r.vac < limits.load) for (const a of afr) if (a > 0) peak('lean', a);
    peak('accel', Math.max(0, imu.ax));
    peak('brake', Math.max(0, -imu.ax));
    peak('side', Math.abs(imu.ay));
  }
  if (view === 'peaks') {
    drawG(imu?.ax, imu?.ay);
    $('g-lat').textContent = fmt(imu && Math.abs(imu.ay), 2);
    $('g-fwd').textContent = fmt(imu?.ax, 2);
    showPeaks();
  }
  if (view === 'setup') IMU.forEach(([key, , digits], i) => { imuCells[i].textContent = fmt(imu?.[key], digits); });
  showRecording(d?.rec);
}

//----------------------------------------------------------------
// Recording. The button follows what the logger reports, not the tap.
//----------------------------------------------------------------
let waiting = null; // { on, timer } after a tap, until the logger reports it

function showRecording(rec) {
  recording = rec ? rec.on : null;
  if (waiting && recording === waiting.on) { clearTimeout(waiting.timer); waiting = null; }
  $('rec').classList.toggle('on', recording === true);
  if (recording !== null && !$('rec').classList.contains('failed')) {
    const s = Math.floor(rec.dur);
    $('rec-label').textContent = waiting ? (waiting.on ? 'Starting' : 'Stopping')
      : recording ? `Stop ${Math.floor(s / 60)}:${String(s % 60).padStart(2, '0')}` : 'Start';
  } else if (recording === null) $('rec-label').textContent = 'Start';
  $('mark').hidden = recording !== true;
  $('open-logs').hidden = recording === true;
  logsState(recording);
  $('rec-info').textContent = recording === null ? 'Not connected'
    : recording ? `${rec.file}, ${rec.rows} rows, ${rec.kf} keyframes` : 'Not recording';
}

function flash(button, cls) {
  button.classList.add(cls);
  setTimeout(() => button.classList.remove(cls), cls === 'failed' ? 2000 : 400);
}

function send(cmd, button) {
  const ok = !!ws && ws.readyState === WebSocket.OPEN;
  if (ok) ws.send(cmd);
  if (button) flash(button, ok ? 'sent' : 'failed');
  return ok;
}

$('rec').addEventListener('click', () => {
  if (waiting) return;
  const on = recording !== true;
  if (recording === null || !send(on ? 'r' : 's')) { flash($('rec'), 'failed'); return; }
  waiting = { on, timer: setTimeout(() => {
    waiting = null;
    $('rec-label').textContent = on ? 'Did not start' : 'Did not stop';
    flash($('rec'), 'failed');
  }, 3000) };
});
$('mark').addEventListener('click', () => send('k', $('mark')));

//----------------------------------------------------------------
// Views
//----------------------------------------------------------------
let lastFrame = null;
function openView(name) {
  view = name;
  for (const v of ['drive', 'peaks', 'logs', 'setup']) $('view-' + v).hidden = v !== name;
  document.querySelectorAll('nav button').forEach(b => b.setAttribute('aria-pressed', b.dataset.view === name));
  $('open-logs').setAttribute('aria-pressed', name === 'logs');
  logsOpen(name === 'logs');
}
function showView(name) {
  openView(name);
  if (name === 'setup') showLimits();
  update(lastFrame);
}
document.querySelectorAll('nav button').forEach(b => b.addEventListener('click', () => showView(b.dataset.view)));
$('open-logs').addEventListener('click', () => showView('logs'));
$('unset').addEventListener('click', () => showView('setup'));

//----------------------------------------------------------------
// Setup
//----------------------------------------------------------------
const outputs = {};
for (const [key, label, unit] of FIELDS) {
  outputs[key] = make('output');
  const button = (text, name, direction) => {
    const b = make('button', { type: 'button', textContent: text, ariaLabel: `${name} ${label}` });
    b.addEventListener('click', () => { nudge(key, direction); showLimits(); });
    return b;
  };
  $('limits').append(make('div', { className: 'limit' }, make('span', { textContent: `${label} (${unit})` }),
    button('−', 'Lower', -1), outputs[key], button('+', 'Raise', 1)));
}
function showLimits() {
  for (const [key, , , , , , , digits] of FIELDS) outputs[key].textContent = limits[key].toFixed(digits);
  $('unset').hidden = limits.set;
  $('limits-ok').hidden = limits.set;
  $('limits-ok').classList.toggle('need', !limits.set);
  $('limits-note').classList.toggle('unset', !limits.set);
  $('limits-note').textContent = limits.set ? 'These are the limits you set.'
    : 'These started as placeholders, not limits for your engine. Set each one, then tap Use these limits.';
  document.documentElement.dataset.mode = limits.mode;
  for (const m of ['night', 'day']) $('mode-' + m).setAttribute('aria-pressed', limits.mode === m);
  drawTach();
}
$('limits-ok').addEventListener('click', () => { limits.set = true; save(); showLimits(); });
$('limits-reset').addEventListener('click', () => { resetLimits(); showLimits(); });
$('lamp').addEventListener('click', () => {
  $('lamp').textContent = 'Testing';
  testLamps(() => { $('lamp').textContent = 'Test shift light'; });
});
for (const m of ['night', 'day']) $('mode-' + m).addEventListener('click', () => { limits.mode = m; save(); showLimits(); });

const COMMANDS = [['v', 'System status'], ['p', 'Snapshot'], ['d', 'Debug stream'], ['i', 'Gauge chain check'], ['g', 'Set up GPS again'],
  ['w', 'WiFi status'], ['c', 'Calibrate accelerometer'], ['m', 'Calibrate compass'], ['C', 'Show calibration'], ['E', 'Erase calibration']];
for (const [cmd, label] of COMMANDS) {
  const b = make('button', { type: 'button', textContent: label });
  let armed = cmd !== 'E'; // erasing takes a second tap
  b.addEventListener('click', () => {
    if (!armed) {
      armed = true;
      b.textContent = 'Tap again to erase';
      setTimeout(() => { armed = false; b.textContent = label; }, 3000);
      return;
    }
    send(cmd, b);
  });
  $('service').append(b);
}

// Browsers only allow this on https pages, so not on the logger's own WiFi
// address. Then the note in Setup stays.
async function stayAwake() {
  try { await navigator.wakeLock.request('screen'); $('wake-note').hidden = true; } catch { /* note stays */ }
}
if (navigator.wakeLock) {
  stayAwake();
  document.addEventListener('visibilitychange', () => { if (!document.hidden) stayAwake(); });
}

//----------------------------------------------------------------
// WebSocket connection with auto-reconnect
//----------------------------------------------------------------
let ws = null;
let lastFrameMs = 0;
const RECONNECT_MS = 2000;
const BLANK_MS = 1000;   // old readings must not look current
const NO_DATA_MS = 3000; // treat the link as dead

function setStatus(cls, text) {
  $('link').className = cls;
  $('link-text').textContent = text;
}

function receive(d) {
  lastFrame = d;
  lastFrameMs = Date.now();
  update(d);
}

// Nothing on screen may look live while no data is coming in
function blank() {
  lastFrame = null;
  update(null);
}

function connect() {
  const sock = new WebSocket(`ws://${location.host}/ws`);
  ws = sock;

  sock.onopen = () => { lastFrameMs = Date.now(); };

  sock.onclose = () => {
    if (ws !== sock) return; // already given up on
    setStatus('', 'No connection, retrying');
    blank();
    setTimeout(connect, RECONNECT_MS);
  };

  sock.onerror = () => {
    sock.close();
  };

  sock.onmessage = (event) => {
    if (ws !== sock) return;
    let d;
    try {
      d = JSON.parse(event.data);
    } catch (e) {
      return; // Ignore parse errors
    }
    setStatus('ok', 'Connected');
    receive(d);
  };
}

// A phone that walks out of range can keep a dead socket "open" for minutes,
// and closing it can hang as long, so drop it and start a new one.
function checkLink() {
  const quiet = Date.now() - lastFrameMs;
  if (ws.readyState !== WebSocket.OPEN || quiet <= BLANK_MS) return;
  if (lastFrame) { setStatus('', 'No data, waiting'); blank(); }
  if (quiet <= NO_DATA_MS) return;
  const dead = ws;
  setStatus('', 'No data, retrying');
  connect();
  dead.close();
}

showLimits();
showPeaks();
update(null);
if (location.protocol === 'file:' || new URLSearchParams(location.search).has('demo')) {
  setStatus('demo', 'Demo');
  $('demo-banner').hidden = false;
  startDemo(receive);
} else {
  connect();
  setInterval(checkLink, 250);
}
