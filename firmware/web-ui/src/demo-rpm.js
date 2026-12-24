/**
 *  Engine speed for the demo drive, whose CSV has none. Worked out from road
 *  speed with the car's gearing in docs/tuning/tuning-log.md. The shift points
 *  are made up.
 */
const GEARS = [2.87, 1.89, 1.28, 1.0, 0.64];
const RPM_PER_MPH = 5280 / 60 / 7.316 * 3.73; // in 1:1

/** rows: [{ mph, oil, vac }] in order. vac is inHg of vacuum, positive. Returns rpm per row. */
export function demoRpm(rows) {
  let gear = 0;
  return rows.map(({ mph, oil, vac }, i) => {
    if (oil < 5) return 0;
    if (mph < 3) gear = 0;
    const at = g => mph * RPM_PER_MPH * GEARS[g];
    if (gear < 4 && at(gear) > (vac < 8 ? 5850 : 2700)) gear++;
    else if (gear > 0 && at(gear) < 1300) gear--;
    const wobble = Math.sin(i * 1.7) * 12;
    return Math.round(Math.max(vac < 8 ? 2200 : 900, at(gear)) + wobble);
  });
}
