// One machine stepped in the browser: the JavaScript port of the lab's runtime
// (lab/wgp/arcade.py Runner, lab/wgp/env.py MachineSpec.observe / drive_cmd / heading,
// lab/wgp/policy_np.py). Stoic mode only for now (no arcade assist force).
// Data comes from tools/export.py (public/data/<machine>.json).

const DRIVE_W_MAX = 0.8; // rad/s (env.py)
const DRIVE_K = 2.0;
const EMA_TAU = 0.4;
const QVEL_LIMIT = 200.0; // arcade.py Guard

function rot(q, v) { // body -> world, q = [w, x, y, z]
  const [w, x, y, z] = q;
  const tx = 2 * (y * v[2] - z * v[1]), ty = 2 * (z * v[0] - x * v[2]), tz = 2 * (x * v[1] - y * v[0]);
  return [v[0] + w * tx + (y * tz - z * ty), v[1] + w * ty + (z * tx - x * tz), v[2] + w * tz + (x * ty - y * tx)];
}
const rotInv = (q, v) => rot([q[0], -q[1], -q[2], -q[3]], v); // world -> body
const wrap = (a) => ((((a + Math.PI) % (2 * Math.PI)) + 2 * Math.PI) % (2 * Math.PI)) - Math.PI;

export class Policy {
  constructor(p) {
    this.mean = Float32Array.from(p.mean);
    this.std = Float32Array.from(p.std);
    this.layers = p.layers.map((l) => ({ rows: l.rows, cols: l.cols, w: Float32Array.from(l.w), b: Float32Array.from(l.b) }));
  }
  run(obs) {
    let x = new Float32Array(obs.length);
    for (let i = 0; i < obs.length; i++) x[i] = (obs[i] - this.mean[i]) / this.std[i];
    this.layers.forEach((l, k) => {
      const y = new Float32Array(l.rows);
      for (let r = 0; r < l.rows; r++) {
        let s = l.b[r];
        for (let c = 0, o = r * l.cols; c < l.cols; c++) s += l.w[o + c] * x[c];
        y[r] = k < this.layers.length - 1 && s <= 0 ? Math.expm1(s) : s; // ELU on hidden layers
      }
      x = y;
    });
    return x.map((v) => Math.min(1, Math.max(-1, v)));
  }
}

export class Machine {
  /** mujoco: the loaded @mujoco/mujoco module. def: public/data/<machine>.json. */
  constructor(mujoco, def) {
    this.mujoco = mujoco;
    this.def = def;
    this.model = mujoco.MjModel.from_xml_string(def.mjcf);
    this.data = new mujoco.MjData(this.model);
    this.policy = new Policy(def.policy);
    const m = this.model;
    this.nu = m.nu;
    this.nq = m.nq;
    this.nv = m.nv;
    const range = m.actuator_ctrlrange;
    this.mid = new Float64Array(this.nu);
    this.half = new Float64Array(this.nu);
    for (let i = 0; i < this.nu; i++) {
      this.mid[i] = (range[2 * i] + range[2 * i + 1]) / 2;
      this.half[i] = (range[2 * i + 1] - range[2 * i]) / 2;
    }
    this.rollbacks = 0;
    this.place(0, 0, 0);
  }

  heading() {
    const q = this.data.qpos.subarray(3, 7);
    const w = rot(q, this.def.drive_axis);
    const hx = -w[1], hy = w[0];
    if (Math.hypot(hx, hy) > 0.3) return Math.atan2(hy, hx);
    return Math.atan2(2 * (q[0] * q[3] + q[1] * q[2]), 1 - 2 * (q[2] * q[2] + q[3] * q[3]));
  }

  /** Spawn at (x, y) facing courseYaw along the way the machine can actually go. */
  place(x, y, courseYaw) {
    const { mujoco, model, data, def } = this;
    const yaw = courseYaw + def.spawn_yaw0;
    mujoco.mj_resetData(model, data);
    const q = data.qpos;
    q[0] = x; q[1] = y; q[2] = def.spawn_height;
    q[3] = Math.cos(yaw / 2); q[4] = 0; q[5] = 0; q[6] = Math.sin(yaw / 2);
    mujoco.mj_forward(model, data);
    this.prev = new Float32Array(this.nu);
    this.vEma = [0, 0];
    this.t = 0;
    this.dance = null;
  }

  observe(cmd) {
    const { data, def, nu } = this;
    const qpos = data.qpos, qvel = data.qvel;
    const q = qpos.subarray(3, 7);
    const o = [];
    o.push(...rotInv(q, [0, 0, -1]));
    o.push(...rotInv(q, [qvel[0], qvel[1], qvel[2]]).map((v) => v / def.speed_max));
    o.push(qvel[3] * 0.25, qvel[4] * 0.25, qvel[5] * 0.25);
    if (def.drive) o.push(cmd[0] / def.speed_max, cmd[1] / DRIVE_W_MAX, 0);
    else o.push(...rotInv(q, [cmd[0], cmd[1], 0]).map((v) => v / def.speed_max));
    for (let i = 0; i < nu; i++) o.push((qpos[7 + i] - this.mid[i]) / this.half[i]);
    for (let i = 0; i < nu; i++) o.push(qvel[6 + i] * 0.1);
    for (let i = 0; i < nu; i++) o.push(this.prev[i]);
    if (def.clock > 0) {
      const ph = 2 * Math.PI * def.clock * this.t;
      o.push(Math.sin(ph), Math.cos(ph));
    }
    return Float32Array.from(o, (v) => Math.min(10, Math.max(-10, v)));
  }

  /** One control step (def.dt seconds). cmdXY: target velocity in the world, m/s. */
  step(cmdXY) {
    const { mujoco, model, data, def } = this;
    const qpos = data.qpos, qvel = data.qvel;
    this.dance = null;
    const saved = { qpos: Float64Array.from(qpos), qvel: Float64Array.from(qvel), time: data.time };
    const x0 = qpos[0], y0 = qpos[1];
    let cmd = cmdXY;
    if (def.drive) { // world velocity -> [forward speed, yaw rate] (env.py drive_cmd)
      const speed = Math.hypot(cmdXY[0], cmdXY[1]);
      const err = speed > 0 ? wrap(Math.atan2(cmdXY[1], cmdXY[0]) - this.heading()) : 0;
      cmd = [speed * Math.max(Math.cos(err), 0), Math.min(DRIVE_W_MAX, Math.max(-DRIVE_W_MAX, DRIVE_K * err))];
    }
    const obs = this.observe(cmd);
    this.t += def.dt;
    const action = this.policy.run(obs);
    const ctrl = data.ctrl;
    for (let i = 0; i < this.nu; i++) ctrl[i] = this.mid[i] + action[i] * this.half[i];
    for (let i = 0; i < def.decimation; i++) mujoco.mj_step(model, data);

    let broken = false;
    for (let i = 0; i < this.nq && !broken; i++) broken = !Number.isFinite(qpos[i]);
    for (let i = 0; i < this.nv && !broken; i++) broken = !Number.isFinite(qvel[i]) || Math.abs(qvel[i]) > QVEL_LIMIT;
    if (broken) { // roll back to the last good state with the joints at rest (arcade.py Guard)
      this.rollbacks++;
      qpos.set(saved.qpos);
      qvel.fill(0);
      data.time = saved.time;
      mujoco.mj_forward(model, data);
      this.prev.fill(0);
      return;
    }
    this.prev = action;
    const k = def.dt / EMA_TAU;
    this.vEma[0] += k * ((qpos[0] - x0) / def.dt - this.vEma[0]);
    this.vEma[1] += k * ((qpos[1] - y0) / def.dt - this.vEma[1]);
  }
}

const UP_COS = 0.5; // env.py
const EMOTE_HZ = 1.3, EMOTE_AMP = 0.5; // wgp_server.py: the little dance
const DANCE_TILT = 12 * Math.PI / 180;
const mulQuat = (a, b) => [
  a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3],
  a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
  a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1],
  a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0]];
const AXES = [[1, 0, 0], [0, 1, 0], [0, 0, 1]];

/** cos of the tilt of the machine's up axis from world up (1 when it has no up axis). */
Machine.prototype.upDot = function upDot() {
  if (!this.def.up_axis) return 1;
  return rot(this.data.qpos.subarray(3, 7), this.def.up_axis)[2];
};
Machine.prototype.upFactor = function upFactor() {
  return Math.min(1, Math.max(0, (this.upDot() - UP_COS) / (1 - UP_COS)));
};

/** One control period without the policy (wgp_server.py scripted_step): joints held at the
 *  middle of their range (emoteS null) or flexing through it, a little dance on the spot.
 *  The policy's history is cleared, so it starts fresh afterwards. */
Machine.prototype.scriptedStep = function scriptedStep(emoteS) {
  const { mujoco, model, data, def } = this;
  const qpos = data.qpos, qvel = data.qvel, ctrl = data.ctrl;
  const dance = emoteS !== null && emoteS !== undefined;
  for (let i = 0; i < this.nu; i++) {
    let c = this.mid[i];
    if (dance) {
      const env = Math.min(1, emoteS / 0.25); // ease in
      c += def.show_mask[i] * env * EMOTE_AMP * Math.sin(2 * Math.PI * EMOTE_HZ * emoteS - 0.9 * i) * this.half[i];
    }
    ctrl[i] = c;
  }
  // A dance stays on its spot: the root is held where it began, across the ground and in
  // heading (it may still hop and tilt a little).
  if (!dance) this.dance = null;
  else if (!this.dance) {
    const q = Array.from(qpos.subarray(3, 7));
    const cols = AXES.map((e) => rot(q, e));
    let axis = 0;
    for (let k = 1; k < 3; k++) if (Math.abs(cols[k][2]) < Math.abs(cols[axis][2])) axis = k; // the body axis lying most level
    this.dance = { x: qpos[0], y: qpos[1], axis, head: Math.atan2(cols[axis][1], cols[axis][0]), quat: q };
  }
  const saved = { qpos: Float64Array.from(qpos), qvel: Float64Array.from(qvel), time: data.time };
  for (let s = 0; s < def.decimation; s++) {
    mujoco.mj_step(model, data);
    if (!dance) continue;
    const dn = this.dance;
    qpos[0] = dn.x; qpos[1] = dn.y; qvel[0] = 0; qvel[1] = 0;
    // never further than DANCE_TILT from how it stood (a tall 3D printer rocks, never topples)
    let q = Array.from(qpos.subarray(3, 7));
    const dot = q[0] * dn.quat[0] + q[1] * dn.quat[1] + q[2] * dn.quat[2] + q[3] * dn.quat[3];
    const c = Math.min(1, Math.abs(dot)), ang = 2 * Math.acos(c);
    if (ang > DANCE_TILT) {
      const sgn = dot >= 0 ? 1 : -1, t = DANCE_TILT / ang, th = Math.acos(c);
      const a = Math.sin((1 - t) * th) / Math.sin(th), b = Math.sin(t * th) / Math.sin(th);
      q = q.map((v, k) => a * dn.quat[k] + b * sgn * v);
      const n = Math.hypot(...q);
      q = q.map((v) => v / n);
      qvel[3] = 0; qvel[4] = 0; qvel[5] = 0;
    }
    // and its heading is held (tilting is left alone); spin about the vertical is stopped
    const v = rot(q, AXES[dn.axis]);
    if (Math.hypot(v[0], v[1]) > 0.2) {
      const turn = dn.head - Math.atan2(v[1], v[0]);
      q = mulQuat([Math.cos(turn / 2), 0, 0, Math.sin(turn / 2)], q);
      const n = Math.hypot(...q);
      q = q.map((x) => x / n);
    }
    for (let k = 0; k < 4; k++) qpos[3 + k] = q[k];
    const up = rotInv(q, [0, 0, 1]); // free-joint angular velocity is in body coordinates
    const w = qvel[3] * up[0] + qvel[4] * up[1] + qvel[5] * up[2];
    qvel[3] -= w * up[0]; qvel[4] -= w * up[1]; qvel[5] -= w * up[2];
  }
  let broken = false;
  for (let i = 0; i < this.nq && !broken; i++) broken = !Number.isFinite(qpos[i]);
  for (let i = 0; i < this.nv && !broken; i++) broken = !Number.isFinite(qvel[i]) || Math.abs(qvel[i]) > QVEL_LIMIT;
  if (broken) {
    this.rollbacks++;
    qpos.set(saved.qpos); qvel.fill(0); data.time = saved.time;
    mujoco.mj_forward(model, data);
  }
  this.prev = new Float32Array(this.nu);
  this.vEma = [0, 0];
  this.t = 0;
};

/** Free the WebAssembly-side model and data (they are not garbage collected). */
Machine.prototype.dispose = function dispose() {
  this.data.delete();
  this.model.delete();
};
