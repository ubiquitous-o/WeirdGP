// One race: the port of game/desktop WgpRace.cpp's rules (watching only: every machine is
// driven by its policy). Course size, grid, NPC driver, laps and checkpoints, respawns,
// finish and ranking. No rendering here: main.js draws what this holds.
import { Course } from './course.js';
import { Machine } from './sim.js';

export const DT = 0.02;
const LOOKAHEAD_BL = 3.0;
const OFF_COURSE_RESPAWN_S = 3.0, FALLEN_RESPAWN_S = 3.0, STUCK_RESPAWN_S = 6.0;
const TARGET_LAP_S = 30.0, STRAIGHT_LAPS = 5, NUM_CHECKPOINTS = 8;
export const GRID_PER_ROW = 4;
export const INTRO_SHOT = 2.6, INTRO_FLY = 2.2; // seconds on each machine; last machine -> behind the grid
export const WATCH_START_HOLD = 3.0, START_BLEND = 1.6;

export class Race {
  /** defs: public/data/<machine>.json objects in grid order. kind: 'circuit' | 'oval' | 'straight'. */
  constructor(mujoco, defs, kind = 'circuit', { intro = true, demo = false } = {}) {
    this.demo = demo; // the title's attract run: off at once, no countdown, laps for ever
    this.kind = kind;
    let maxBl = 0, minRef = Infinity;
    for (const d of defs) {
      maxBl = Math.max(maxBl, d.body_length);
      minRef = Math.min(minRef, d.speed_max * 0.6);
    }
    this.maxBl = maxBl;
    // Everything is real size: a fixed 2.4 m wide road, wider only for a field too big to
    // line up abreast on it.
    const halfWidth = Math.max(1.2, 0.75 * Math.min(defs.length, GRID_PER_ROW) * maxBl);
    const targetLength = TARGET_LAP_S * Math.max(minRef, 0.05);
    if (kind === 'straight') {
      const lap = Math.max(targetLength, 10 * maxBl);
      this.course = Course.straightRun(STRAIGHT_LAPS * lap, halfWidth);
      this.courseBl = Math.max(lap / 80, maxBl);
    } else if (kind === 'circuit') {
      const unit = Math.max(targetLength / 100, halfWidth / 3);
      this.course = Course.circuitOf(unit, halfWidth);
      this.courseBl = Math.max(unit, maxBl);
    } else {
      const radius = Math.max(targetLength / (4 + 2 * Math.PI), 1.5 * halfWidth);
      this.course = Course.oval(radius, 2 * radius, halfWidth);
      this.courseBl = Math.max(radius / 8, maxBl);
    }
    const course = this.course;
    this.totalLaps = demo ? 1000000 : kind === 'straight' ? 1 : kind === 'circuit' ? 2 : 3;

    // Start: up to GRID_PER_ROW abreast just behind s = 0, further rows behind.
    const start = course.point(0), fwd = course.tangent(0), left = [-fwd[1], fwd[0]];
    this.startYaw = Math.atan2(fwd[1], fwd[0]);
    const n = defs.length, perRow = Math.min(Math.max(n, 1), GRID_PER_ROW), rowGap = 1.8 * maxBl;
    this.gridBack = rowGap * Math.floor((n - 1) / perRow);
    this.gridDepth = 0.7 * maxBl;
    this.gridSpots = [];
    this.racers = defs.map((def, i) => {
      const row = Math.floor(i / perRow), inRow = Math.min(perRow, n - row * perRow);
      const spacing = 1.6 * course.halfWidth / perRow;
      const lateral = (i % perRow - (inRow - 1) / 2) * spacing;
      const back = 0.7 * maxBl + row * rowGap;
      const p = [start[0] - fwd[0] * back + left[0] * lateral, start[1] - fwd[1] * back + left[1] * lateral];
      this.gridSpots.push(p);
      const m = new Machine(mujoco, def);
      m.place(p[0], p[1], this.startYaw);
      const s = course.nearest(p).arc;
      const progress = course.wrapDelta(s);
      return {
        def, m, index: i, name: def.name, speedMax: def.speed_max, bodyLength: def.body_length,
        pos: p.slice(), vel: [0, 0], cmd: [0, 0], up: 1,
        prevPos: Float64Array.from(m.data.xpos), curPos: Float64Array.from(m.data.xpos),
        prevQuat: Float64Array.from(m.data.xquat), curQuat: Float64Array.from(m.data.xquat),
        prevRoot: [p[0], p[1], def.spawn_height], curRoot: [p[0], p[1], def.spawn_height],
        progress, total: 0, lastS: s, dev: 0, nextCheckpoint: 1, laps: 0, lapTimes: [], lapStart: 0,
        finished: false, finishTime: 0, respawns: 0, offTimer: 0, fallTimer: 0, stuckTimer: 0, stuckRef: progress,
      };
    });

    this.phase = 'countdown'; // 'countdown' | 'running' | 'done'
    this.countdown = 4.0;     // "READY?" for a second, then 3-2-1
    this.intro = intro && !demo && n > 0;
    this.introTime = 0;
    this.raceTime = 0;
    this.doneDelay = -1;
    this.followIndex = 0;
    this.leaderPicked = false;
    this.events = []; // 'cheer', 'count3'..'count1', 'go', 'music', 'done': main.js plays them
    this.stepOnce();
    if (demo) { this.phase = 'running'; this.countdown = 0; this.raceTime = 0; }
    // Intro order: back row first; within a row, as they were placed.
    const p0 = start;
    const along = (r) => (r.pos[0] - p0[0]) * fwd[0] + (r.pos[1] - p0[1]) * fwd[1];
    this.introOrder = this.racers.map((r) => r.index).sort((a, b) => {
      const da = along(this.racers[a]), db = along(this.racers[b]);
      return Math.abs(da - db) > 1e-3 ? da - db : b - a;
    });
  }

  dispose() { for (const r of this.racers) r.m.dispose(); this.racers = []; }

  npcCommand(r) {
    const c = this.course;
    const s = c.nearest(r.pos).arc;
    const t = c.point(s + LOOKAHEAD_BL * r.bodyLength);
    const dx = t[0] - r.pos[0], dy = t[1] - r.pos[1], n = Math.hypot(dx, dy) || 1;
    // Stoic NPCs go flat out on straights and cruise through corners.
    const corner = c.inCorner(s) || c.inCorner(s + 2 * LOOKAHEAD_BL * r.bodyLength);
    const speed = corner ? 0.7 * r.speedMax : r.speedMax;
    return [speed * dx / n, speed * dy / n];
  }

  stepOnce() {
    const running = this.phase === 'running';
    // Before GO the policies are off. While the intro shows the machines, each flexes its
    // joints on the spot, a beat after the one before; from the flight to the grid they rest.
    const dance = this.intro && this.introTime < this.racers.length * INTRO_SHOT;
    this.racers.forEach((r, i) => {
      if (running && !r.finished) {
        r.cmd = this.npcCommand(r);
        r.m.step(r.cmd);
      } else if (running) {
        r.cmd = [0, 0];
        r.m.step(r.cmd);
      } else {
        const since = this.introTime - 0.29 * i;
        r.m.scriptedStep(dance && since >= 0 ? since : null);
      }
      const q = r.m.data.qpos;
      // body poses of the last two steps, for drawing between them
      r.prevPos.set(r.curPos); r.prevQuat.set(r.curQuat);
      r.curPos.set(r.m.data.xpos); r.curQuat.set(r.m.data.xquat);
      r.prevRoot = r.curRoot; r.curRoot = [q[0], q[1], q[2]];
      r.pos = [q[0], q[1]];
      r.vel = r.m.vEma.slice();
      r.up = r.m.upDot();
      if (running) this.updateRace(r);
    });
    if (running) {
      this.raceTime += DT;
      // Once the start has sorted itself out, follow the leader (unless the viewer chose).
      if (!this.leaderPicked && this.raceTime >= WATCH_START_HOLD) {
        this.leaderPicked = true;
        this.followIndex = this.racerAtRank(1);
      }
      this.checkDone();
    }
  }

  updateRace(r) {
    if (r.finished) return;
    const c = this.course;
    const near = c.nearest(r.pos);
    r.dev = near.dist;
    const maxStep = Math.max(10 * r.speedMax * DT, 0.5 * r.bodyLength);
    const delta = Math.min(maxStep, Math.max(-maxStep, c.wrapDelta(near.arc - r.lastS)));
    r.lastS = near.arc;
    r.progress += delta;
    r.total += delta;
    const cpLen = c.length / NUM_CHECKPOINTS;
    while (r.nextCheckpoint < NUM_CHECKPOINTS && r.progress >= r.nextCheckpoint * cpLen) r.nextCheckpoint++;
    if (r.nextCheckpoint >= NUM_CHECKPOINTS && r.progress >= c.length) {
      r.lapTimes.push(this.raceTime - r.lapStart);
      r.lapStart = this.raceTime;
      r.progress -= c.length;
      r.nextCheckpoint = 1;
      r.laps++;
      if (r.laps >= this.totalLaps) { this.finish(r); return; }
    }
    // Guards: off the course, fallen over, or not getting anywhere -> back on the centre line.
    r.offTimer = r.dev > c.halfWidth ? r.offTimer + DT : 0;
    r.fallTimer = r.up < 0.2 ? r.fallTimer + DT : 0;
    if (r.total > r.stuckRef + 0.5 * r.bodyLength) { r.stuckRef = r.total; r.stuckTimer = 0; }
    else r.stuckTimer += DT;
    if (r.offTimer > OFF_COURSE_RESPAWN_S || r.fallTimer > FALLEN_RESPAWN_S || r.stuckTimer > STUCK_RESPAWN_S) this.respawn(r);
  }

  respawn(r) {
    // Back on the centre line next to where it is; never ahead of the progress it has earned.
    const c = this.course;
    const here = c.nearest(r.pos).arc;
    const cp = r.progress + Math.min(c.wrapDelta(here - r.progress), 0);
    const cpLen = c.length / NUM_CHECKPOINTS;
    r.nextCheckpoint = Math.min(NUM_CHECKPOINTS, Math.max(1, Math.min(r.nextCheckpoint, Math.floor(cp / cpLen) + 1)));
    const p = c.point(cp), t = c.tangent(cp);
    r.m.place(p[0], p[1], Math.atan2(t[1], t[0]));
    this._snap(r);
    r.total += cp - r.progress;
    r.progress = cp;
    r.lastS = cp;
    r.pos = p;
    r.offTimer = r.fallTimer = r.stuckTimer = 0;
    r.stuckRef = r.total;
    r.respawns++;
  }

  returnToGrid() {
    this.racers.forEach((r, i) => {
      const p = this.gridSpots[i];
      r.m.place(p[0], p[1], this.startYaw);
      r.pos = p.slice();
      this._snap(r);
      const s = this.course.nearest(p).arc;
      r.lastS = s;
      r.progress = this.course.wrapDelta(s);
      r.stuckRef = r.progress;
    });
  }

  _snap(r) { // after a teleport: no glide between the old pose and the new
    const d = r.m.data, q = d.qpos;
    r.curPos.set(d.xpos); r.prevPos.set(d.xpos); r.curQuat.set(d.xquat); r.prevQuat.set(d.xquat);
    r.curRoot = [q[0], q[1], q[2]]; r.prevRoot = r.curRoot;
  }

  finish(r) {
    const first = !this.racers.some((x) => x.finished);
    r.finished = true;
    r.finishTime = this.raceTime;
    if (first) this.events.push('cheer');
  }

  checkDone() {
    if (this.doneDelay >= 0) return;
    let leader = -1;
    for (const r of this.racers) {
      if (r.finished && (leader < 0 || r.finishTime < leader)) leader = r.finishTime;
    }
    // The race ends 5 s after the first machine is home, whoever is still out (they are placed
    // by how far they got).
    if (leader >= 0) this.doneDelay = Math.max(5 - (this.raceTime - leader), 0.01);
  }

  _better(a, b) {
    if (a.finished !== b.finished) return a.finished;
    if (a.finished) return a.finishTime < b.finishTime;
    return a.laps * 1e6 + a.progress > b.laps * 1e6 + b.progress;
  }

  rankOf(index) {
    const rs = this.racers;
    let rank = 1;
    for (let i = 0; i < rs.length; i++) {
      if (i !== index && (this._better(rs[i], rs[index]) || (!this._better(rs[index], rs[i]) && i < index))) rank++;
    }
    return rank;
  }

  racerAtRank(rank) {
    for (let i = 0; i < this.racers.length; i++) if (this.rankOf(i) === rank) return i;
    return Math.min(Math.max(this.followIndex, 0), Math.max(this.racers.length - 1, 0));
  }

  results() {
    return this.racers.map((r, i) => i).sort((a, b) => this.rankOf(a) - this.rankOf(b)).map((i) => {
      const r = this.racers[i];
      return { index: i, def: r.def, finished: r.finished, time: r.finished ? r.finishTime : this.raceTime,
        laps: r.laps, bestLap: r.lapTimes.length ? Math.min(...r.lapTimes) : 0 };
    });
  }

  introIndex() { // which racer the intro shows now (-1: flying to the grid, or no intro)
    if (!this.intro) return -1;
    const k = Math.floor(this.introTime / INTRO_SHOT);
    return k < this.introOrder.length ? this.introOrder[k] : -1;
  }

  skipIntro() { // to the flight over the grid (not the press that started the race)
    const shots = this.racers.length * INTRO_SHOT;
    if (this.phase === 'countdown' && this.intro && this.introTime > 0.4 && this.introTime < shots) this.introTime = shots - 1e-9;
  }

  /** Advance by frame time dt (s). Returns the fraction of a step left over (for blending). */
  tick(dt) {
    if (this.phase === 'done') return 0;
    this.accum = (this.accum || 0) + Math.min(dt, 0.1);
    if (this.phase === 'countdown' && this.intro) {
      const shots = this.racers.length * INTRO_SHOT, wasShots = this.introTime < shots;
      this.introTime += dt;
      if (wasShots && this.introTime >= shots) {
        this.returnToGrid();                     // the dance may have shuffled them: back on their spots, unseen from up high
        this.events.push('introEnd', 'music');   // the intro sounds fade under the flight as the race music comes in
        this.musicStarted = true;
      }
      if (this.introTime >= shots + INTRO_FLY) this.intro = false;
    } else if (this.phase === 'countdown') {
      const before = Math.ceil(this.countdown);
      this.countdown -= dt;
      const now = Math.ceil(this.countdown);
      if (now !== before && now >= 1 && now <= 3) this.events.push(`count${now}`);
      if (this.countdown <= 0) { this.phase = 'running'; this.raceTime = 0; this.events.push('go'); if (!this.musicStarted) { this.musicStarted = true; this.events.push('music'); } }
    }
    while (this.accum >= DT) {
      this.stepOnce();
      this.accum -= DT;
    }
    if (this.doneDelay >= 0) {
      this.doneDelay -= dt;
      if (this.doneDelay <= 0) { this.phase = 'done'; this.events.push('done'); }
    }
    return this.accum / DT;
  }
}
