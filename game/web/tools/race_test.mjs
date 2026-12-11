// Headless race under Node: runs a whole race (no intro) as fast as it goes and prints the
// result, to check the rules without a browser.   node tools/race_test.mjs [kind] [machine ...]
import { readFileSync } from 'node:fs';
import loadMujoco from '@mujoco/mujoco';
import { Race, DT } from '../src/race.js';

const [kind = 'circuit', ...names] = process.argv.slice(2);
const dir = new URL('../public/data/', import.meta.url);
const pick = names.length ? names : ['ph_binoculars', 'ph_toolbox', 'sf_ender3', 'ph_laptop', 'sf_turntable', 'ph_vice'];
const defs = pick.map((n) => JSON.parse(readFileSync(new URL(`${n}.json`, dir))));
const mujoco = await loadMujoco();
const race = new Race(mujoco, defs, kind, { intro: false });
const c = race.course;
console.log(`${kind}: length ${c.length.toFixed(1)} m, half width ${c.halfWidth.toFixed(2)} m, laps ${race.totalLaps}, unit ${race.courseBl.toFixed(2)}`);
const t0 = performance.now();
let steps = 0;
while (race.phase !== 'done' && steps < 60 * 30 / DT) { race.tick(DT); steps++; }
console.log(`sim ${(steps * DT).toFixed(0)} s in ${((performance.now() - t0) / 1000).toFixed(1)} s real, events: ${[...new Set(race.events)].join(' ')}`);
for (const [k, r] of race.results().entries()) {
  const x = race.racers[r.index];
  console.log(`${k + 1}. ${r.def.name.padEnd(14)} ${r.finished ? r.time.toFixed(2).padStart(7) + ' s' : '  DNF    '} laps ${r.laps} best ${r.bestLap.toFixed(2)} respawns ${x.respawns} rollbacks ${x.m.rollbacks}`);
}
