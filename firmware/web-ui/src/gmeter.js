/**
 *  Analog Bridge — G meter
 *
 *  Three layers: an outline around the hardest the car has pulled in every
 *  direction since the last reset, a trail of the last few seconds that fades
 *  out, and a dot for now. Up is acceleration, right is a pull to the right.
 */
const TRAIL_MS = 4000;
const FULL_SCALE = 1.2; // g at the edge

const canvas = document.getElementById('g-canvas');
const known = v => typeof v === 'number' && Number.isFinite(v);
let trail = [], outline = [];

// Smallest outline around all points (Andrew's monotone chain)
function hull(points) {
  const sorted = [...points].sort((a, b) => a.x - b.x || a.y - b.y);
  if (sorted.length < 3) return sorted;
  const turn = (o, a, b) => (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
  const half = list => {
    const side = [];
    for (const p of list) {
      while (side.length > 1 && turn(side.at(-2), side.at(-1), p) <= 0) side.pop();
      side.push(p);
    }
    return side.slice(0, -1);
  };
  return [...half(sorted), ...half(sorted.reverse())];
}

/** Call for every reading, also while the meter is not on screen. ax is forward, ay is right. */
export function addG(ax, ay) {
  if (!known(ax) || !known(ay)) { trail = []; return; } // no line across a gap in the data
  const now = performance.now();
  trail.push({ x: ay, y: ax, t: now });
  while (now - trail[0].t > TRAIL_MS) trail.shift();
  outline = hull([...outline, { x: ay, y: ax }]);
}

export function resetG() { trail = []; outline = []; }

export function drawG() {
  const w = canvas.clientWidth, h = canvas.clientHeight, dpr = window.devicePixelRatio || 1;
  if (!w || !h) return;
  canvas.width = Math.round(w * dpr);
  canvas.height = Math.round(h * dpr);
  const c = canvas.getContext('2d'), css = getComputedStyle(document.documentElement);
  const color = name => css.getPropertyValue('--' + name);
  c.scale(dpr, dpr);
  const cx = w / 2, cy = h / 2, radius = Math.min(w / 2 - 46, h / 2 - 24), scale = radius / FULL_SCALE;
  const place = ({ x, y }) => { // past full scale it stays on the edge
    const far = Math.max(1, Math.hypot(x, y) / FULL_SCALE);
    return [cx + x / far * scale, cy - y / far * scale];
  };

  c.strokeStyle = color('line');
  c.lineWidth = 2;
  c.beginPath();
  c.moveTo(cx - radius, cy); c.lineTo(cx + radius, cy);
  c.moveTo(cx, cy - radius); c.lineTo(cx, cy + radius);
  c.stroke();
  for (const g of [0.5, 1]) { c.beginPath(); c.arc(cx, cy, g * scale, 0, 7); c.stroke(); }
  c.fillStyle = color('dim');
  c.font = '500 14px "Nova Dash", sans-serif';
  c.textAlign = 'left';
  c.textBaseline = 'alphabetic';
  for (const g of [0.5, 1]) c.fillText(g === 1 ? '1 g' : '0.5', cx + g * scale * 0.71 + 4, cy + g * scale * 0.71 + 10);

  if (outline.length > 2) {
    c.beginPath();
    outline.forEach(p => c.lineTo(...place(p)));
    c.closePath();
    c.fillStyle = c.strokeStyle = color('shift');
    c.globalAlpha = 0.28; c.fill();
    c.globalAlpha = 1; c.lineJoin = 'round'; c.stroke();
  }

  const now = performance.now();
  c.strokeStyle = c.fillStyle = color('ink');
  c.lineCap = 'round';
  for (let i = 1; i < trail.length; i++) {
    const age = Math.min(1, (now - trail[i].t) / TRAIL_MS);
    c.globalAlpha = (1 - age) * 0.8;
    c.lineWidth = 2 + 5 * (1 - age);
    c.beginPath(); c.moveTo(...place(trail[i - 1])); c.lineTo(...place(trail[i])); c.stroke();
  }
  c.globalAlpha = 1;
  if (trail.length) { c.beginPath(); c.arc(...place(trail.at(-1)), 10, 0, 7); c.fill(); }

  // The peak in each direction, at the end of its axis
  const most = pick => (outline.length ? Math.max(0, ...outline.map(pick)).toFixed(2) : '--');
  c.font = '700 21px "Nova Dash", sans-serif';
  c.textAlign = 'center';
  c.fillText(most(p => p.y), cx, cy - radius - 6);
  c.fillText(most(p => -p.y), cx, cy + radius + 20);
  c.textBaseline = 'middle';
  c.textAlign = 'right';
  c.fillText(most(p => -p.x), cx - radius - 6, cy);
  c.textAlign = 'left';
  c.fillText(most(p => p.x), cx + radius + 6, cy);
}
