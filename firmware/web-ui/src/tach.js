/**
 *  Analog Bridge — Tachometer band and shift light strip
 *
 *  The shift light follows the newest reading at once. Only the tach band is
 *  smoothed between readings, so it moves like a needle.
 */
import { limits } from './limits.js';

const LAMPS = 14;
const SHIFT_HYSTERESIS = 100; // rpm, so it doesn't flicker at the shift point
const PEAK_HOLD_MS = 2000;
const BARS = 60;

const strip = document.getElementById('shift');
const panel = document.getElementById('tach');
const canvas = document.getElementById('tach-canvas');
const ctx = canvas.getContext('2d');

for (let i = 0; i < LAMPS; i++) {
  const lamp = document.createElement('i');
  const pair = Math.min(i, LAMPS - 1 - i); // 0 at the ends, 6 in the middle
  lamp.style.setProperty('--c', `var(--${pair < 3 ? 'go' : pair < 5 ? 'near' : 'red'})`);
  strip.append(lamp);
}
const lamps = [...strip.children];

let target = null, shown = 0, peak = 0, peakAt = 0, shifting = false, testing = false, running = false, lastT = 0;

function setLamps(rpm) {
  const pairs = LAMPS / 2;
  shifting = rpm !== null && rpm >= limits.shift - (shifting ? SHIFT_HYSTERESIS : 0);
  const lit = rpm === null || rpm < limits.lights ? 0
    : Math.min(pairs, 1 + Math.floor((rpm - limits.lights) / (limits.shift - limits.lights) * pairs));
  lamps.forEach((lamp, i) => lamp.classList.toggle('on', Math.min(i, LAMPS - 1 - i) < lit));
  strip.classList.toggle('now', shifting);
}

/** rpm, or null when there is no reading */
export function setRpm(rpm) {
  target = rpm;
  if (rpm === null) { shown = 0; peak = 0; }
  else if (rpm >= peak) { peak = rpm; peakAt = performance.now(); }
  if (!testing) {
    setLamps(rpm);
    if (panel.classList.toggle('now', shifting) !== running) { running = shifting; draw(); }
  }
  wake();
}

/** Runs the lamps only. The tach and the digits keep showing the real reading. */
export function testLamps(done) {
  if (testing) return;
  testing = true;
  const t0 = performance.now(), sweep = 1800, hold = 1000;
  (function step(now) {
    const t = Math.max(0, now - t0);
    if (t > sweep + hold) { testing = false; shifting = false; setLamps(target); done(); return; }
    setLamps(limits.lights - 200 + Math.min(1, t / sweep) * (limits.shift - limits.lights + 200));
    requestAnimationFrame(step);
  })(t0);
}

let raf = 0;
function wake() { if (!raf) { lastT = performance.now(); raf = requestAnimationFrame(tick); } }
function tick(now) {
  raf = 0;
  const goal = target ?? 0, dt = Math.max(0, now - lastT);
  lastT = now;
  shown += (goal - shown) * (1 - Math.exp(-dt / 50));
  if (Math.abs(goal - shown) < 5) shown = goal;
  const holding = peak > goal + 5;
  if (holding && now - peakAt > PEAK_HOLD_MS) peak = Math.max(goal, peak - dt * 3);
  draw();
  if (shown !== goal || holding) raf = requestAnimationFrame(tick);
}

// Height of the band: low on the left, where the digits sit, full height
// from about three quarters of the scale. A wide screen has less height, so the
// low part is thinner but can end sooner.
function rise(f, wide) {
  const from = wide ? 0.24 : 0.34, low = wide ? 0.14 : 0.2;
  const t = Math.min(1, Math.max(0, (f - from) / (0.76 - from)));
  return low + (1 - low) * t * t * (3 - 2 * t);
}

export function draw() {
  const w = canvas.clientWidth, h = canvas.clientHeight;
  if (!w || !h) return;
  const dpr = window.devicePixelRatio || 1;
  if (canvas.width !== Math.round(w * dpr) || canvas.height !== Math.round(h * dpr)) {
    canvas.width = Math.round(w * dpr);
    canvas.height = Math.round(h * dpr);
  }
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, w, h);
  const css = getComputedStyle(document.documentElement), color = n => css.getPropertyValue('--' + n);
  const now = panel.classList.contains('now');
  const ink = now ? '#fff' : color('ink'), off = now ? '#0003' : color('off'), offRed = now ? '#0003' : color('off-red');
  const near = now ? '#fff' : color('near'), red = now ? '#fff' : color('red');

  const wide = w > h * 4;
  const base = h - 24, top = 6, lean = 9, left = 6, right = w - 8 - lean;
  const x = rpm => left + rpm / limits.top * (right - left);
  const pitch = (right - left) / BARS, thick = pitch * 0.68;
  const slab = (x0, wide, height) => {
    ctx.beginPath();
    ctx.moveTo(x0, base); ctx.lineTo(x0 + wide, base);
    ctx.lineTo(x0 + wide + lean * height, base - (base - top) * height);
    ctx.lineTo(x0 + lean * height, base - (base - top) * height);
    ctx.fill();
  };
  for (let i = 0; i < BARS; i++) {
    const rpm = i / BARS * limits.top, lit = shown > rpm + 1;
    ctx.fillStyle = rpm >= limits.red ? (lit ? red : offRed) : !lit ? off : rpm >= limits.lights ? near : ink;
    slab(left + i * pitch, thick, rise(i / BARS, wide));
  }
  ctx.fillStyle = now ? '#fff' : color('shift'); // the shift point
  slab(x(limits.shift) - 2, 4, rise(limits.shift / limits.top, wide));
  if (peak > shown + 60) {
    ctx.fillStyle = ink;
    slab(x(Math.min(peak, limits.top)), 3, rise(Math.min(1, peak / limits.top), wide));
  }
  ctx.font = '700 19px "Nova Dash", sans-serif';
  ctx.textBaseline = 'alphabetic';
  for (let k = 0; k <= limits.top; k += 1000) {
    ctx.fillStyle = now ? '#fff' : k >= limits.red ? red : color('dim');
    ctx.textAlign = k === 0 ? 'left' : k === limits.top ? 'right' : 'center';
    ctx.fillText(k / 1000, x(k), h - 5);
  }
}

new ResizeObserver(draw).observe(canvas);
document.fonts?.ready.then(draw);
