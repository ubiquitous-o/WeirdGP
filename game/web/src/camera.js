// The watching camera: the port of game/desktop WgpRace.cpp's UpdateCameras / IntroPose /
// GridPose / FieldFrontPose / UpdateWatchInput. Maths is in the MuJoCo frame (z up, metres,
// azimuth counter-clockwise from +x), converted to three.js (y up) at the end.
import * as THREE from 'three';
import { INTRO_SHOT, INTRO_FLY, WATCH_START_HOLD, START_BLEND } from './race.js';

const CAM_DISTANCE_BL = 9.0, CAM_ELEVATION = -30.0, FLOOR_MARGIN_BL = 40.0, STRAIGHT_LAPS = 5;
export const FOV_H = 70; // degrees, horizontal (Unreal's)
const rad = (d) => d * Math.PI / 180, deg = (r) => r * 180 / Math.PI;
const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
const lerp = (a, b, t) => a + (b - a) * t;
const unwind = (d) => ((((d + 180) % 360) + 360) % 360) - 180;
const smooth5 = (u) => u * u * u * (u * (u * 6 - 15) + 10);
export const toThree = (p, out = new THREE.Vector3()) => out.set(p[0], p[2], -p[1]);
const dirOf = (az, el) => [Math.cos(el) * Math.cos(az), Math.cos(el) * Math.sin(az), Math.sin(el)];
const M = new THREE.Matrix4(), UP = new THREE.Vector3(0, 1, 0);
function lookQuat(eye, look, out = new THREE.Quaternion()) { // both MuJoCo frame
  return out.setFromRotationMatrix(M.lookAt(toThree(eye), toThree(look), UP));
}

/** World box of a machine from its collision geoms: { c: centre [x,y,z], r: half diagonal } (m). */
export function bounds(machine) {
  const m = machine.model, d = machine.data;
  const aabb = m.geom_aabb, pos = d.geom_xpos, mat = d.geom_xmat, bid = m.geom_bodyid;
  const lo = [Infinity, Infinity, Infinity], hi = [-Infinity, -Infinity, -Infinity];
  for (let g = 0; g < m.ngeom; g++) {
    if (bid[g] === 0) continue;
    const a = 6 * g, o = 9 * g, p = 3 * g;
    for (let k = 0; k < 8; k++) {
      const x = aabb[a] + (k & 1 ? 1 : -1) * aabb[a + 3], y = aabb[a + 1] + (k & 2 ? 1 : -1) * aabb[a + 4], z = aabb[a + 2] + (k & 4 ? 1 : -1) * aabb[a + 5];
      for (let i = 0; i < 3; i++) {
        const v = pos[p + i] + mat[o + 3 * i] * x + mat[o + 3 * i + 1] * y + mat[o + 3 * i + 2] * z;
        if (v < lo[i]) lo[i] = v;
        if (v > hi[i]) hi[i] = v;
      }
    }
  }
  if (!Number.isFinite(lo[0])) return null;
  return { lo, hi, c: [(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2], r: Math.hypot(hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]) / 2 };
}

export class WatchCamera {
  constructor(race) {
    this.race = race;
    this.followAzimuth = deg(race.startYaw) + 180; // looks back at the field
    this.followVel = [0, 0];
    this.reset();
    this.watchInit = false;
    this.watchLook = [0, 0, 0];
    this.watchBl = 0.2;
    this.introFrames = null;
    this.startShot = null; // the grid shot as GO shows it
    this.prevMode = false; this.prevReset = false;
    this.pos = new THREE.Vector3();
    this.quat = new THREE.Quaternion();
    this.free = false;
    this.freePos = [0, 0, 1]; this.freeYaw = 0; this.freePitch = 0;
  }

  reset() { this.free = false; this.orbitDeg = 0; this.tiltDeg = CAM_ELEVATION; this.zoomMul = 1; }

  /** Root of racer r between its last two steps. */
  root(r, alpha) {
    return [lerp(r.prevRoot[0], r.curRoot[0], alpha), lerp(r.prevRoot[1], r.curRoot[1], alpha), lerp(r.prevRoot[2], r.curRoot[2], alpha)];
  }

  frame(r, alpha) {
    const root = this.root(r, alpha);
    const look = [root[0], root[1], 0.4 * r.bodyLength];
    let bl = r.bodyLength;
    const b = bounds(r.m);
    if (b) { look[2] = Math.max(look[2], b.c[2]); bl = Math.max(bl, 1.3 * b.r); }
    return { look, bl };
  }

  gridPose() {
    const { race } = this, c = race.course;
    const p0 = c.point(0), tg = c.tangent(0), nn = [-tg[1], tg[0]], w = c.halfWidth;
    let aMin = 0, bSum = 0, maxBl = 0;
    race.racers.forEach((r, i) => {
      const dx = r.pos[0] - p0[0], dy = r.pos[1] - p0[1], a = dx * tg[0] + dy * tg[1];
      aMin = i === 0 ? a : Math.min(aMin, a);
      bSum += dx * nn[0] + dy * nn[1];
      maxBl = Math.max(maxBl, r.bodyLength);
    });
    const b = race.racers.length ? bSum / race.racers.length : 0;
    const gateA = -0.05 * w, back = Math.max(2.5 * w, gateA - aMin + 4 * maxBl);
    return {
      eye: [p0[0] + tg[0] * (gateA - back) + nn[0] * b, p0[1] + tg[1] * (gateA - back) + nn[1] * b, 0.5 * w + 0.4 * maxBl],
      look: [p0[0] + tg[0] * gateA + nn[0] * b, p0[1] + tg[1] * gateA + nn[1] * b, 0.6 * w],
    };
  }

  fieldFrontPose() {
    const { race } = this;
    let cx = 0, cy = 0, maxBl = 0;
    for (const r of race.racers) { cx += r.pos[0]; cy += r.pos[1]; maxBl = Math.max(maxBl, r.bodyLength); }
    cx /= Math.max(race.racers.length, 1); cy /= Math.max(race.racers.length, 1);
    let spread = 0;
    for (const r of race.racers) spread = Math.max(spread, Math.hypot(r.pos[0] - cx, r.pos[1] - cy));
    const tg = race.course.tangent(race.course.nearest([cx, cy]).arc);
    const dist = Math.max(2 * spread + 2 * maxBl, 5 * maxBl);
    return { eye: [cx + tg[0] * dist, cy + tg[1] * dist, 0.35 * dist + 0.5 * maxBl], look: [cx, cy, 0.4 * maxBl] };
  }

  /** Intro / countdown pose, or null once the race runs. Returns { eye, look } or { eye, quat }. */
  introPose() {
    const { race } = this;
    if (race.phase !== 'countdown' || !race.racers.length) return null;
    const g = this.gridPose();
    if (!race.intro) { // countdown: the grid shot, pushing in a little towards GO
      const u = clamp(1 - race.countdown / 4, 0, 1), k = 0.12 * u * u * (3 - 2 * u);
      return { eye: g.eye.map((v, i) => lerp(v, g.look[i], k)), look: g.look };
    }
    const tg = race.course.tangent(0), head = deg(Math.atan2(tg[1], tg[0]));
    const shot = (k, u) => {
      const r = race.racers[race.introOrder[k]];
      const e = u * u * (3 - 2 * u), side = k % 2 === 0 ? 1 : -1;
      const az = rad(head + side * (-55 + 100 * e)), el = rad(lerp(10, 20, e));
      const f = this.introFrames?.[race.introOrder[k]] || { c: [r.pos[0], r.pos[1], 0.45 * r.bodyLength], r: 0.5 * r.bodyLength };
      const dist = Math.max(lerp(3.4, 2.4, e) * r.bodyLength, lerp(3.6, 2.8, e) * f.r, 0.15);
      const d = dirOf(az, el);
      return { eye: [f.c[0] + d[0] * dist, f.c[1] + d[1] * dist, f.c[2] + d[2] * dist], look: f.c.slice() };
    };
    const n = race.racers.length, t = race.introTime;
    if (t < n * INTRO_SHOT) {
      const k = clamp(Math.floor(t / INTRO_SHOT), 0, n - 1);
      return shot(k, (t - k * INTRO_SHOT) / INTRO_SHOT);
    }
    // Flight: from the last machine's shot up and over to behind the grid.
    const s = shot(n - 1, 1);
    const e = smooth5(clamp((t - n * INTRO_SHOT) / INTRO_FLY, 0, 1));
    const eye = s.eye.map((v, i) => lerp(v, g.eye[i], e));
    eye[2] += Math.sin(Math.PI * e) * 0.35 * race.course.halfWidth;
    return { eye, quat: lookQuat(s.eye, s.look).slerp(lookQuat(g.eye, g.look), e) };
  }

  /** keys: (code) => 0 | 1 held; pressed: (code) => true on the frame it went down. */
  input(dt, keys, pressed) {
    const { race } = this, n = race.racers.length;
    if (pressed('KeyX') || pressed('BracketRight') || (!this.free && pressed('ArrowRight'))) { race.followIndex = race.racerAtRank(race.rankOf(race.followIndex) % n + 1); race.leaderPicked = true; this.free = false; }
    if (pressed('KeyZ') || pressed('BracketLeft') || (!this.free && pressed('ArrowLeft'))) { race.followIndex = race.racerAtRank((race.rankOf(race.followIndex) + n - 2) % n + 1); race.leaderPicked = true; this.free = false; }
    const d = Math.min(dt, 0.1);
    // Space (or C) switches the view; not while the intro plays, where Space skips it.
    const mode = keys('KeyC') > 0 || (race.phase === 'running' && keys('Space') > 0), resetKey = keys('KeyV') > 0;
    if (resetKey && !this.prevReset) this.reset();
    else if (mode && !this.prevMode) {
      this.free = !this.free;
      if (this.free) { // start flying from where the follow camera is
        const f = new THREE.Vector3(0, 0, -1).applyQuaternion(this.quat); // three -> MuJoCo: (x, -z, y)
        this.freePos = [this.pos.x, -this.pos.z, this.pos.y];
        this.freeYaw = deg(Math.atan2(-f.z, f.x));
        this.freePitch = deg(Math.asin(clamp(f.y, -1, 1)));
      }
    }
    this.prevMode = mode; this.prevReset = resetKey;
    if (this.free) {
      const mx = keys('KeyD') - keys('KeyA'), my = keys('KeyW') - keys('KeyS');
      const lookX = keys('ArrowRight') - keys('ArrowLeft'), lookY = keys('ArrowUp') - keys('ArrowDown');
      const lift = keys('KeyE') - keys('KeyQ'), fast = keys('ShiftLeft') > 0 || keys('ShiftRight') > 0;
      this.freeYaw -= lookX * 90 * d; // MuJoCo azimuth is counter-clockwise: looking right turns it down
      this.freePitch = clamp(this.freePitch + lookY * 70 * d, -89, 89);
      const c = race.course;
      const speed = Math.max(c.length / (c.straight ? 12 * STRAIGHT_LAPS : 12), 0.5) * (fast ? 3 : 1);
      const y = rad(this.freeYaw), fwd = [Math.cos(y), Math.sin(y)], right = [Math.sin(y), -Math.cos(y)];
      const len = Math.hypot(mx, my) || 1, k = Math.min(1, Math.hypot(mx, my)) / len;
      this.freePos[0] += (fwd[0] * my * k + right[0] * mx * k) * speed * d;
      this.freePos[1] += (fwd[1] * my * k + right[1] * mx * k) * speed * d;
      this.freePos[2] += clamp(lift, -1, 1) * speed * d;
      // Stay above the floor and well inside it, so its edge never comes into view.
      const ex = c.extent()[0] + 0.4 * FLOOR_MARGIN_BL * race.courseBl, ey = c.extent()[1] + 0.4 * FLOOR_MARGIN_BL * race.courseBl;
      this.freePos[0] = clamp(this.freePos[0], -ex, ex);
      this.freePos[1] = clamp(this.freePos[1], -ey, ey);
      this.freePos[2] = clamp(this.freePos[2], 0.02, 0.5 * FLOOR_MARGIN_BL * race.courseBl);
    } else {
      const orbit = keys('KeyD') - keys('KeyA'); // (the arrows switch machine)
      const tilt = keys('KeyR') - keys('KeyF');
      const zoom = keys('KeyW') - keys('KeyS') + keys('ArrowUp') - keys('ArrowDown');
      this.orbitDeg = unwind(this.orbitDeg + clamp(orbit, -1, 1) * 120 * d);
      this.tiltDeg = clamp(this.tiltDeg - clamp(tilt, -1, 1) * 60 * d, -85, -2);
      this.zoomMul = clamp(this.zoomMul * Math.exp(-clamp(zoom, -1, 1) * 0.8 * d), 0.25, 4);
    }
  }

  /** Right-drag mouse look in the free camera (pixels). */
  mouseLook(dx, dy) {
    if (!this.free) return;
    this.freeYaw -= dx * 0.25;
    this.freePitch = clamp(this.freePitch - dy * 0.25, -89, 89);
  }

  /** Sets this.pos / this.quat (three.js) for this frame. */
  update(dt, alpha) {
    const { race } = this;
    // The intro's framing of each machine: its bounds, followed slowly (the dance flexes them
    // a few times a second); the size grows quickly and shrinks slowly, so a flex never crops it.
    if (race.intro && race.phase === 'countdown') {
      const first = !this.introFrames;
      if (first) this.introFrames = race.racers.map(() => null);
      const kPos = first ? 1 : 1 - Math.exp(-1.5 * dt);
      race.racers.forEach((r, i) => {
        const b = bounds(r.m);
        if (!b) return;
        const radius = Math.max(0.5 * r.bodyLength, b.r);
        const f = this.introFrames[i];
        if (!f) { this.introFrames[i] = { c: b.c, r: radius }; return; }
        const kRad = 1 - Math.exp(-(radius > f.r ? 3 : 0.5) * dt);
        f.c = f.c.map((v, k) => lerp(v, b.c[k], kPos));
        f.r = lerp(f.r, radius, kRad);
      });
    }
    const set = (eye, look) => { toThree(eye, this.pos); lookQuat(eye, look, this.quat); };
    const intro = this.introPose();
    if (intro) {
      toThree(intro.eye, this.pos);
      if (intro.quat) this.quat.copy(intro.quat); else lookQuat(intro.eye, intro.look, this.quat);
      this.watchInit = false;
      this.startShot = { pos: this.pos.clone(), quat: this.quat.clone() };
      return;
    }
    if (this.free) {
      const d = dirOf(rad(this.freeYaw), rad(this.freePitch));
      set(this.freePos, this.freePos.map((v, i) => v + d[i]));
      return;
    }
    const r = race.racers[race.followIndex];
    if (!r) return;
    // Ahead of the machine looking back at it, along the way it is actually going: its
    // velocity, smoothed, and the course direction when it is slow.
    const c = race.course, t = c.tangent(c.nearest(r.pos).arc);
    const kv = dt > 0 ? 1 - Math.exp(-1.5 * dt) : 1;
    this.followVel[0] += (r.vel[0] - this.followVel[0]) * kv;
    this.followVel[1] += (r.vel[1] - this.followVel[1]) * kv;
    const sp = Math.hypot(this.followVel[0], this.followVel[1]);
    const wv = clamp((sp / Math.max(r.speedMax, 1e-3) - 0.08) / 0.22, 0, 1);
    let hx = t[0] * (1 - wv) + (sp > 0 ? this.followVel[0] / sp : 0) * wv, hy = t[1] * (1 - wv) + (sp > 0 ? this.followVel[1] / sp : 0) * wv;
    if (Math.hypot(hx, hy) < 1e-6) { hx = t[0]; hy = t[1]; }
    this.followAzimuth += unwind(deg(Math.atan2(hy, hx)) + 180 - this.followAzimuth) * kv;
    const f = this.frame(r, alpha);
    // A smooth track, not the machine's every lurch: the point looked at coasts along on the
    // machine's smoothed velocity and is only gently pulled onto the machine itself.
    if (dt > 0 && this.watchInit) {
      const kPos = 1 - Math.exp(-2 * dt);
      this.watchLook[0] += this.followVel[0] * dt;
      this.watchLook[1] += this.followVel[1] * dt;
      this.watchLook[0] += (f.look[0] - this.watchLook[0]) * kPos;
      this.watchLook[1] += (f.look[1] - this.watchLook[1]) * kPos;
      this.watchLook[2] += (f.look[2] - this.watchLook[2]) * (1 - Math.exp(-1.2 * dt)); // hops: slower still
      this.watchBl += (f.bl - this.watchBl) * (1 - Math.exp(-0.8 * dt));                // its average size
    } else { this.watchLook = f.look.slice(); this.watchBl = f.bl; }
    this.watchInit = true;
    const d = dirOf(rad(this.followAzimuth + this.orbitDeg), rad(this.tiltDeg));
    const dist = this.zoomMul * CAM_DISTANCE_BL * this.watchBl;
    set(this.watchLook.map((v, i) => v - d[i] * dist), this.watchLook);
    // After GO: the whole field from in front as it comes off the line, then a glide onto the leader.
    if (this.startShot && race.phase === 'running' && race.raceTime < WATCH_START_HOLD + START_BLEND) {
      const ff = this.fieldFrontPose();
      const e = smooth5(clamp((race.raceTime - WATCH_START_HOLD) / START_BLEND, 0, 1));
      const p = toThree(ff.eye), q = lookQuat(ff.eye, ff.look);
      this.pos.copy(p.lerp(this.pos, e));
      this.quat.copy(q.slerp(this.quat, e));
    }
  }
}
