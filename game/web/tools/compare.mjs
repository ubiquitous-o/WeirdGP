// Runs src/sim.js under Node with the same WebAssembly MuJoCo the browser uses and compares
// it with the Python reference in public/data/<machine>.json (tools/export.py).
//   node tools/compare.mjs
import { readFileSync } from 'node:fs';
import loadMujoco from '@mujoco/mujoco';
import { Machine } from '../src/sim.js';

const mujoco = await loadMujoco();
const dir = new URL('../public/data/', import.meta.url);
const index = JSON.parse(readFileSync(new URL('index.json', dir)));
for (const e of index) {
  const def = JSON.parse(readFileSync(new URL(`${e.machine}.json`, dir)));
  const m = new Machine(mujoco, def);
  const ref = def.ref.qpos;
  let firstDiff = -1, err1 = 0, err50 = 0;
  const t0 = performance.now();
  for (let i = 0; i < ref.length; i++) {
    m.step(def.ref.cmd);
    const q = m.data.qpos;
    let e2 = 0;
    for (let k = 0; k < 7; k++) e2 = Math.max(e2, Math.abs(q[k] - ref[i][k]));
    if (i === 0) err1 = e2;
    if (i === 49) err50 = e2;
    if (firstDiff < 0 && e2 > 1e-3) firstDiff = i;
  }
  const ms = (performance.now() - t0) / ref.length;
  const q = m.data.qpos, end = ref[ref.length - 1];
  const dj = Math.hypot(q[0], q[1]), dp = Math.hypot(end[0], end[1]);
  console.log(`${e.machine.padEnd(14)} web x=${q[0].toFixed(3)} y=${q[1].toFixed(3)} | python x=${end[0].toFixed(3)} y=${end[1].toFixed(3)}`
    + ` | distance ${dj.toFixed(3)} vs ${dp.toFixed(3)} m | max err step1 ${err1.toExponential(1)}, step50 ${err50.toExponential(1)},`
    + ` apart (>1 mm) from step ${firstDiff} | ${ms.toFixed(3)} ms/step, rollbacks ${m.rollbacks}`);
}
