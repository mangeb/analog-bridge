/**
 *  Analog Bridge — Live Dashboard WebSocket Client
 *
 *  Connects to ws://<host>/ws, receives JSON at 5Hz,
 *  updates all gauge elements and the G-force canvas.
 *
 *  When the connection drops, the readings go blank and it keeps trying to
 *  reconnect. Demo data (simulated Potrero Hill → Portola Valley route) only
 *  runs when asked for with ?demo, or when opened as a standalone file, and
 *  shows a banner the whole time.
 */

import { startDemo } from './demo.js';

// DOM element cache
const el = {
  wsDot:    document.getElementById('ws-dot'),
  wsStatus: document.getElementById('ws-status'),
  demoBanner: document.getElementById('demo-banner'),
  recBadge: document.getElementById('rec-badge'),
  gpsSats:  document.getElementById('gps-sats'),
  heap:     document.getElementById('heap'),
  // AFR
  afrCard:  document.getElementById('afr-card'),
  afrAvg:   document.getElementById('afr-avg-val'),
  afr1:     document.getElementById('afr1-val'),
  afr2:     document.getElementById('afr2-val'),
  // Engine vitals
  oilCard:  document.getElementById('oil-card'),
  oil:      document.getElementById('oil-val'),
  cltCard:  document.getElementById('clt-card'),
  clt:      document.getElementById('clt-val'),
  cltC:     document.getElementById('clt-c-val'),
  // Engine speed + vacuum, road speed
  rpm:      document.getElementById('rpm-val'),
  vss:      document.getElementById('vss-val'),
  gpsSpd:   document.getElementById('gps-spd-val'),
  map:      document.getElementById('map-val'),
  // G-force
  gCanvas:  document.getElementById('g-canvas'),
  gLat:     document.getElementById('g-lat'),
  gFwd:     document.getElementById('g-fwd'),
  // IMU detail
  ax: document.getElementById('imu-ax'), ay: document.getElementById('imu-ay'), az: document.getElementById('imu-az'),
  gx: document.getElementById('imu-gx'), gy: document.getElementById('imu-gy'), gz: document.getElementById('imu-gz'),
  mx: document.getElementById('imu-mx'), my: document.getElementById('imu-my'), mz: document.getElementById('imu-mz'),
  tmp: document.getElementById('imu-tmp'),
  // Recording
  recInfo:  document.getElementById('rec-info'),
  recFile:  document.getElementById('rec-file'),
  recRows:  document.getElementById('rec-rows'),
  recDur:   document.getElementById('rec-dur'),
  recKf:    document.getElementById('rec-kf'),
};

const gCtx = el.gCanvas.getContext('2d');

//----------------------------------------------------------------
// AFR color coding
//----------------------------------------------------------------
function afrClass(val) {
  if (val <= 0) return 'afr-stoich';
  if (val < 12.0) return 'afr-rich';
  if (val <= 13.5) return 'afr-target';
  if (val <= 15.0) return 'afr-stoich';
  return 'afr-lean';
}

//----------------------------------------------------------------
// Oil temp color coding. The JSON key is still "clt" (and the CSV column
// "coolant"), but the sender is the MTX-D oil gauge's, which reads 120-280 F.
//----------------------------------------------------------------
const OIL_TEMP_ALARM_F = 260;

function cltClass(val) {
  if (val >= OIL_TEMP_ALARM_F) return 'clt-hot';
  if (val >= 240) return 'clt-warm';
  if (val >= 180) return 'clt-normal';
  return 'clt-cold';
}

//----------------------------------------------------------------
// G-force canvas drawing
//----------------------------------------------------------------
function drawGForce(ax, ay) {
  const w = el.gCanvas.width;
  const h = el.gCanvas.height;
  const cx = w / 2;
  const cy = h / 2;
  const scale = w / 4; // 2g full scale

  gCtx.clearRect(0, 0, w, h);

  // Background grid
  gCtx.strokeStyle = '#1e293b';
  gCtx.lineWidth = 1;

  // Crosshair
  gCtx.beginPath();
  gCtx.moveTo(cx, 0); gCtx.lineTo(cx, h);
  gCtx.moveTo(0, cy); gCtx.lineTo(w, cy);
  gCtx.stroke();

  // 1g circle
  gCtx.beginPath();
  gCtx.arc(cx, cy, scale, 0, Math.PI * 2);
  gCtx.stroke();

  // G dot (lateral = right on screen, forward = up on screen)
  const dotX = cx + ay * scale;  // ay = lateral (right positive)
  const dotY = cy - ax * scale;  // ax = forward (up positive)

  // Trail shadow
  gCtx.fillStyle = 'rgba(79, 195, 247, 0.15)';
  gCtx.beginPath();
  gCtx.arc(dotX, dotY, 8, 0, Math.PI * 2);
  gCtx.fill();

  // Dot
  gCtx.fillStyle = '#4fc3f7';
  gCtx.beginPath();
  gCtx.arc(dotX, dotY, 4, 0, Math.PI * 2);
  gCtx.fill();
}

//----------------------------------------------------------------
// Update UI from JSON frame
//----------------------------------------------------------------
function update(d) {
  updateEngine(d.eng);

  // Speed — GPS is primary (big), VSS is secondary (small)
  el.gpsSpd.textContent = d.gps.stale ? '--' : d.gps.spd.toFixed(0);

  // GPS
  el.gpsSats.textContent = d.gps.sat + ' sat' + (d.gps.stale ? '!' : '');
  el.gpsSats.className = d.gps.stale ? 'text-red-400' : 'text-slate-500';

  // G-force
  drawGForce(d.imu.ax, d.imu.ay);
  el.gLat.textContent = d.imu.ay.toFixed(2);
  el.gFwd.textContent = d.imu.ax.toFixed(2);

  // IMU detail
  el.ax.textContent = d.imu.ax.toFixed(2);
  el.ay.textContent = d.imu.ay.toFixed(2);
  el.az.textContent = d.imu.az.toFixed(2);
  el.gx.textContent = d.imu.gx.toFixed(1);
  el.gy.textContent = d.imu.gy.toFixed(1);
  el.gz.textContent = d.imu.gz.toFixed(1);
  el.mx.textContent = d.imu.mx.toFixed(0);
  el.my.textContent = d.imu.my.toFixed(0);
  el.mz.textContent = d.imu.mz.toFixed(0);
  el.tmp.textContent = d.imu.tmp.toFixed(1);

  // Recording
  if (d.rec.on) {
    el.recBadge.classList.remove('hidden');
    el.recInfo.classList.remove('hidden');
    el.recFile.textContent = d.rec.file;
    el.recRows.textContent = d.rec.rows;
    el.recDur.textContent = d.rec.dur.toFixed(1);
    el.recKf.textContent = d.rec.kf;
  } else {
    el.recBadge.classList.add('hidden');
    el.recInfo.classList.add('hidden');
  }
}

//----------------------------------------------------------------
// Gauge readings. eng.stale means nothing valid has come from the gauges for
// a moment, so the last values are old and must not look current.
//----------------------------------------------------------------
function updateEngine(eng) {
  if (eng.stale) {
    for (const e of [el.afrAvg, el.afr1, el.afr2, el.oil, el.clt, el.cltC, el.rpm, el.map, el.vss]) {
      e.textContent = '--';
    }
    el.afrAvg.className = 'gauge-value afr-stoich';
    el.oil.className = 'gauge-value';
    el.clt.className = 'gauge-value clt-cold';
    for (const c of [el.afrCard, el.oilCard, el.cltCard]) c.classList.remove('alarm-active');
    return;
  }

  // AFR — combined average is the big number, banks are smaller
  const afr1 = eng.afr;
  const afr2 = eng.afr1;
  const hasAfr1 = afr1 > 0;
  const hasAfr2 = afr2 > 0;
  let afrAvg = 0;
  if (hasAfr1 && hasAfr2) afrAvg = (afr1 + afr2) / 2;
  else if (hasAfr1) afrAvg = afr1;
  else if (hasAfr2) afrAvg = afr2;

  const afrNoData = afrAvg <= 0;
  const afrLean = afrAvg > 14.7;
  const afrAlarm = afrNoData || afrLean;
  el.afrAvg.textContent = afrNoData ? '--' : afrAvg.toFixed(1);
  el.afrAvg.className = 'gauge-value ' + (afrNoData ? 'warn-oil' : afrClass(afrAvg));
  el.afrCard.classList.toggle('alarm-active', afrAlarm);
  el.afr1.textContent = hasAfr1 ? afr1.toFixed(1) : '--';
  el.afr2.textContent = hasAfr2 ? afr2.toFixed(1) : '--';

  // Oil pressure — alarm if under 5 psi (including 0 = engine off)
  const oilVal = eng.oil;
  el.oil.textContent = Math.round(oilVal);
  const oilAlarm = oilVal < 5;
  el.oil.className = 'gauge-value' + (oilAlarm ? ' warn-oil' : '');
  el.oilCard.classList.toggle('alarm-active', oilAlarm);

  // Oil temperature — color gradient + alarm
  const cltVal = eng.clt;
  el.clt.textContent = cltVal > 0 ? Math.round(cltVal) : '--';
  const cltAlarm = cltVal >= OIL_TEMP_ALARM_F;
  el.clt.className = 'gauge-value ' + (cltVal > 0 ? cltClass(cltVal) : 'clt-cold');
  el.cltC.textContent = cltVal > 0 ? Math.round((cltVal - 32) * 5 / 9) : '--';
  el.cltCard.classList.toggle('alarm-active', cltAlarm);

  el.rpm.textContent = eng.rpm !== undefined ? Math.round(eng.rpm) : '--';
  el.map.textContent = eng.map !== undefined ? eng.map.toFixed(1) : '--';
  el.vss.textContent = eng.vss > 0 ? eng.vss.toFixed(0) : '0';
}

//----------------------------------------------------------------
// Serial command buttons — send single-char over WebSocket
//----------------------------------------------------------------
document.querySelectorAll('.cmd-btn').forEach(btn => {
  btn.addEventListener('click', () => {
    const cmd = btn.dataset.cmd;
    if (ws && ws.readyState === WebSocket.OPEN) {
      ws.send(cmd);
      // Brief visual feedback
      btn.classList.add('!bg-sky-900');
      setTimeout(() => btn.classList.remove('!bg-sky-900'), 200);
    } else {
      // Flash red if not connected
      btn.classList.add('!bg-red-900');
      setTimeout(() => btn.classList.remove('!bg-red-900'), 300);
    }
  });
});

//----------------------------------------------------------------
// WebSocket connection with auto-reconnect
//----------------------------------------------------------------
let ws = null;
let lastFrameMs = 0;
const RECONNECT_MS = 2000;
const NO_DATA_MS = 3000; // 15 missed frames: treat the link as dead

function setStatus(dot, text) {
  el.wsDot.className = `w-2 h-2 rounded-full ${dot} transition-colors`;
  el.wsStatus.textContent = text;
}

// Nothing on screen may look live while no data is coming in
function blankReadings() {
  updateEngine({ stale: true });
  el.gpsSpd.textContent = '--';
  el.gpsSats.textContent = '-- sat';
  for (const e of [el.gLat, el.gFwd, el.ax, el.ay, el.az, el.gx, el.gy, el.gz, el.mx, el.my, el.mz, el.tmp]) {
    e.textContent = '--';
  }
  drawGForce(0, 0);
  el.recBadge.classList.add('hidden');
  el.recInfo.classList.add('hidden');
}

function connect() {
  const sock = new WebSocket(`ws://${location.host}/ws`);
  ws = sock;

  sock.onopen = () => {
    lastFrameMs = Date.now();
    setStatus('bg-green-500', 'Connected');
  };

  sock.onclose = () => {
    if (ws !== sock) return; // already given up on
    setStatus('bg-red-500', 'No connection to logger, retrying');
    blankReadings();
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
    lastFrameMs = Date.now();
    update(d);
  };
}

// A phone that walks out of range can keep a dead socket "open" for minutes,
// and closing it can hang as long, so drop it and start a new one.
function checkLink() {
  if (ws.readyState !== WebSocket.OPEN || Date.now() - lastFrameMs <= NO_DATA_MS) return;
  const dead = ws;
  setStatus('bg-red-500', 'No data from logger, retrying');
  blankReadings();
  connect();
  dead.close();
}

if (location.protocol === 'file:' || new URLSearchParams(location.search).has('demo')) {
  setStatus('bg-amber-500', 'Demo');
  el.demoBanner.classList.remove('hidden');
  startDemo(update);
} else {
  connect();
  setInterval(checkLink, 1000);
}
