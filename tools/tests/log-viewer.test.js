// Run: node --test tools/tests/log-viewer.test.js
// Runs the viewer's own Core script, taken straight out of the page.
const test = require('node:test'), assert = require('node:assert/strict'), fs = require('fs'), path = require('path'), vm = require('vm');
const root = path.resolve(__dirname, '../..');
const html = fs.readFileSync(path.join(root, 'tools/log-viewer.html'), 'utf8');
const code = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map(m => m[1]).find(s => s.includes('const Core ='));
const Core = vm.runInNewContext(code + '\nCore;', {});
const T = Core.defaultTargets(), near = (a, b, e = .05) => assert.ok(Math.abs(a - b) <= e, `${a} is not ${b}`);
const has = (log, re) => log.notes.some(n => re.test(n.text));
const HEAD = 'time,lat,lon,speed,alt,dir,sats,accx,accy,accz,rotx,roty,rotz,magx,magy,magz,imuTemp,afr,afr1,vss,map,oilp,coolant,gpsStale,keyframe,isp2Stale,rpm';
const UNITS = '(s),(deg),(deg),(mph),(ft),(deg),(#),(g),(g),(g),(dps),(dps),(dps),(uT),(uT),(uT),(C),(afr),(afr),(mph),(inHgVac),(psig),(F),(flag),(#),(flag),(rpm)';
const wob = (i, k = 1) => Math.sin(i * k) * .3;
const firmware = (n, f) => ['12/24/2026', HEAD, UNITS, ...Array.from({ length: n }, (_, i) => {
  const r = { time: (i * .08).toFixed(3), lat: 37.7 + i * 1e-5, lon: -122.4, speed: 40 + wob(i), alt: 100, dir: 0, sats: 9, accx: wob(i) / 10, accy: 0, accz: -1, rotx: 0, roty: 0, rotz: 0, magx: 0, magy: 0, magz: 0, imuTemp: 28, afr: 13.8 + wob(i), afr1: 13.9 + wob(i, 1.3), vss: 40 + wob(i, 2), map: -10, oilp: 50, coolant: 190, gpsStale: 0, keyframe: 0, isp2Stale: 0, rpm: 2000, ...f?.(i) };
  return HEAD.split(',').map(k => r[k]).join();
})].join('\r\n') + '\r\n';

test('firmware log: negative vacuum, logged RPM, marks and date', () => {
  const [l] = Core.parse(firmware(200, i => ({ keyframe: i === 50 ? 1 : 0 })), 'a.csv');
  assert.equal(l.date, '12/24/2026'); assert.equal(l.ch.vac[0], 10); assert.equal(l.ch.rpm[0], 2000);
  assert.equal(l.state[100], 'mod'); assert.equal(l.marks.length, 1); assert.equal(l.marks[0].i, 50);
});
test('lost gauges and lost GPS become gaps, not zeros', () => {
  const [l] = Core.parse(firmware(200, i => i >= 50 && i < 100 ? { isp2Stale: 1, afr: 0, afr1: 0, gpsStale: 1, speed: 0 } : {}));
  for (const k of ['afr1', 'rpm', 'vac', 'oilp', 'speed']) assert.ok(Number.isNaN(l.ch[k][70]), k);
  assert.ok(Number.isNaN(l.lat[70])); assert.ok(has(l, /gauges were not sending for 25%/)); assert.ok(has(l, /GPS had no position for 25%/));
});
test('full-throttle pull is found and judged against the target', () => {
  const text = firmware(400, i => i >= 100 && i < 150 ? { map: -1, rpm: 3000 + i * 10, afr: 14.6 + wob(i) / 3, afr1: 12.5 + wob(i) / 3 } : {});
  const [l] = Core.parse(text), [p, ...rest] = Core.pulls(l, 0, l.n - 1, T);
  assert.equal(rest.length, 0); near(p.t, 8); near(p.dur, 3.92); assert.equal(p.side, 1); near(p.afr.afr1, 14.6); near(p.afr.afr2, 12.5);
  assert.match(Core.findings(l, T)[0].title, /Lean at full throttle in 1 of 1 pull/);
});
test('a lean spike is reported even when the pull averages on target', () => {
  const [l] = Core.parse(firmware(400, i => i >= 100 && i < 200 ? { map: -1, rpm: 3000, afr: (i < 110 ? 17 : 12) + wob(i) / 3, afr1: 12.5 + wob(i) / 3 } : {}));
  const [p] = Core.pulls(l, 0, l.n - 1, T); assert.equal(p.side, 0); near(p.spike, .8);
  assert.ok(Core.findings(l, T).some(f => /Lean spike in a pull/.test(f.title)));
});
test('LogWorks export: sessions split, sensors in chain order, stuck speed hidden', () => {
  const rows = (t0, mph) => Array.from({ length: 100 }, (_, i) => `${(i * .08192).toFixed(5)},50,200,${(14 + wob(i)).toFixed(2)},${(12 + wob(i, 2)).toFixed(2)},1900,-14.2,${i % 2 ? mph : 0}`).join('\r\n');
  const h = 'time,OIL_P,COOLANT,AFR1,AFR,RPM,MAP,MPH\r\n(sec),(PSIa),(degF),(AFR),(AFR),(RPM),(inHgVac),(mph)\r\n';
  const logs = Core.parse(`Session: Session 1,,,,,,,\r\n${h}${rows(0, 100)}\r\nSession: Session 2,,,,,,,\r\n${h}${rows(0, 50)}\r\n`);
  assert.equal(logs.length, 2); const l = logs[1];
  assert.equal(l.n, 100); near(l.ch.afr1[0], 14); near(l.ch.afr2[0], 12); near(l.ch.vac[0], 14.2); assert.equal(l.ch.vss, undefined); assert.ok(has(l, /range is set wrong/));
});
test('old CLOG file: random engine columns are hidden, mislabelled speed stays mph', () => {
  let s = 7; const rnd = () => (s = s * 16807 % 2147483647) / 2147483647, step = 50 * .44704 * .08 / 111195;
  const rows = Array.from({ length: 1000 }, (_, i) => [(i * .08).toFixed(3), (37 + i * step).toFixed(7), -122, 50, 400, 0, .01, 0, -1, 0, 0, 0, 11 + Math.floor(rnd() * 3), 11 + Math.floor(rnd() * 3), Math.floor(950 + rnd() * 4000), -9, 35, 190].join());
  const [l] = Core.parse('time,lat,lon,speed,alt,dir,accx,accy,accz,rotx,roty,rotz,afr,afr1,rpm,map,oilp,coolant\r\n(s),(deg),(deg),(m/s),(m),(deg),(g),(g),(g),(deg/s),(deg/s),(deg/s),(afr),(afr),(rpm),(inHgVac),(psig),(f)\r\n' + rows.join('\r\n'), 'CLOG1.CSV');
  assert.equal(l.ch.afr1, undefined); assert.equal(l.ch.rpm, undefined); assert.equal(l.ch.speed[10], 50); assert.ok(has(l, /placeholder/));
});
test('a sensor that drifts in a straight line is left out and reported', () => {
  const [l] = Core.parse(firmware(1500, i => i < 700 ? { afr1: (13.9 + i * .0005).toFixed(3) } : {}));
  assert.ok(Number.isNaN(l.ch.afr2[300])); assert.ok(l.ch.afr2[900] > 13); assert.equal(l.stuck.length, 1);
  assert.ok(Core.findings(l, T).some(f => /AFR 2 stopped responding/.test(f.title)));
});
test('damaged rows are skipped and counted', () => {
  const lines = firmware(100).split('\r\n'); lines[20] = lines[20].slice(0, 30); lines[40] = 'garbage';
  const [l] = Core.parse(lines.join('\r\n')); assert.equal(l.n, 98); assert.ok(has(l, /2 damaged rows/));
});
test('files that cannot be read say why', () => {
  assert.throws(() => Core.parse(''), /empty/); assert.throws(() => Core.parse('\0\x01LogWorks'), /export it as CSV/);
  assert.throws(() => Core.parse('hello\nthere'), /header row/); assert.throws(() => Core.parse(HEAD + '\n' + UNITS + '\n'), /no readings/);
});
test('both committed demo logs open with vacuum the right way round', () => {
  for (const f of ['potrero_280_portola_demo.csv', 'simulated_all_sensors.csv']) {
    const [l] = Core.parse(fs.readFileSync(path.join(root, 'csv', f), 'utf8'), f);
    assert.equal(l.n, 1405, f); assert.ok(l.ch.vac.every(v => !(v < -1)), f); assert.equal(Core.pulls(l, 0, l.n - 1, T).some(p => p.side > 0), false, f);
  }
});

// ── Gears: a made-up manual drive where the true gear is known at every row
function manualDrive({ lag = .4, scale = 1, seed = 3, wheel = false } = {}) {
  let s = seed; const rnd = () => (s = s * 16807 % 2147483647) / 2147483647, G = [2.87, 1.89, 1.28, 1, .64], K = 88 * 3.73 / 7.316, dt = .08;
  const truth = [], rows = [], V = []; let v = 0, g = 1, rpm = 900, target = 30, hold = 0, clutch = 0, coast = false;
  for (let i = 0; i < 9000; i++) {
    if (hold <= 0) { target = [0, 15, 30, 45, 65, 75, 35][Math.floor(rnd() * 7)]; hold = 8 + rnd() * 20; coast = rnd() < .25; }
    hold -= dt; const a = Math.max(-7, Math.min(6, target - v)); v = Math.max(0, v + a * dt * (clutch > 0 ? .1 : 1));
    const road = v * K * G[g - 1];
    if (clutch <= 0) { const want = road > (a > 3 ? 4800 : 2600) && g < 5 ? g + 1 : road < 1300 && g > 1 ? g - 1 : g; if (want !== g) { g = want; clutch = .7; } }
    const engaged = clutch <= 0 && v > 3 && !(coast && a < -1 && v < 40);
    rpm = Math.max(850, engaged ? v * K * G[g - 1] : rpm + ((clutch > 0 ? Math.max(900, v * K * G[g - 1] * .8) : 900) - rpm) * .12); clutch -= dt;
    V.push(v); truth.push(engaged ? g : 0);
    const gps = i % 3 && i ? rows[i - 1][1] : V[Math.max(0, i - Math.round(lag / dt))] / scale + rnd() * .4 - .2;
    rows.push([(i * dt).toFixed(3), gps, Math.round(rpm * (1 + (rnd() - .5) * .01) / 10) * 10, wheel ? v / scale + rnd() * .4 : 0]);
  }
  return { truth, log: Core.parse('time,speed,rpm,vss\n(s),(mph),(rpm),(mph)\n' + rows.map(r => r.join()).join('\n'))[0] };
}
test('gears match the true gear, through GPS delay and a wrong tire size', () => {
  for (const o of [{}, { lag: .8 }, { lag: 0 }, { scale: 1.05 }, { scale: .93, seed: 9 }, { wheel: true }]) {
    const { truth, log } = manualDrive(o), r = Core.gears(log, Core.defaultCar()); let shown = 0, right = 0, inGear = 0, out = 0, wrong = 0;
    truth.forEach((g, i) => { if (r.gear[i]) { shown++; if (r.gear[i] === g) right++; } if (g) inGear++; else { out++; if (r.gear[i]) wrong++; } });
    const name = JSON.stringify(o); assert.ok(right / shown > .97, name + ' shown right'); assert.ok(right / inGear > .93, name + ' found'); assert.ok(wrong / out < .1, name + ' out of gear');
    near(r.fit, (o.scale || 1) - 1, .015); assert.equal(r.source, o.wheel ? 'wheel speed' : 'GPS speed');
  }
});
test('no gear is guessed without RPM or without speed', () => {
  const [l] = Core.parse(firmware(200)), car = Core.defaultCar();
  assert.match(Core.gears({ ...l, ch: { rpm: l.ch.rpm } }, car).why, /no usable speed/); assert.match(Core.gears({ ...l, ch: { speed: l.ch.speed } }, car).why, /no RPM/);
});
test('tire sizes', () => { near(Core.tireFeet('235/70R15'), 7.317, .005); near(Core.tireFeet('28'), 7.33, .005); assert.ok(Number.isNaN(Core.tireFeet('big'))); });
