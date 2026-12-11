// The course's centre line, MuJoCo frame, metres: the port of game/desktop WgpOval.cpp.
// A stadium (counter-clockwise), a straight along +x, or the winding circuit.

const SEGS = [ // the circuit in course units: [length, radius, degrees, free]
  [16, 0, 0, 0],   // main straight (start line at its first third)
  [0, 8, 90, 0],   // turn 1, left
  [4, 0, 0, 0],
  [0, 8, 45, 0],   // the esses: left, right, then a tight left
  [0, 8, -90, 0],
  [0, 7, 135, 0],
  [0, 0, 0, 1],    // back straight
  [0, 8, 90, 0],
  [0, 0, 0, 2],
  [0, 8, -45, 0],  // kink right, then the last corner onto the main straight
  [0, 7, 135, 0],
  [10, 0, 0, 0],
];

function trace(a, b, step, out, curv) {
  let x = 0, y = 0, h = 0;
  for (const [len0, radius, deg, free] of SEGS) {
    const len = free === 1 ? a : free === 2 ? b : radius > 0 ? radius * Math.abs(deg) * Math.PI / 180 : len0;
    const n = Math.max(1, Math.round(len / step));
    const k = radius > 0 ? Math.sign(deg) / radius : 0;
    for (let i = 0; i < n; i++) {
      if (out) { out.push([x, y]); curv.push(k); }
      const d = len / n, h1 = h + k * d;
      x += Math.cos(0.5 * (h + h1)) * d;
      y += Math.sin(0.5 * (h + h1)) * d;
      h = h1;
    }
  }
  return [x, y];
}

export class Course {
  constructor() {
    this.R = 0; this.S = 0; this.halfWidth = 0; this.length = 0;
    this.straight = false; this.circuit = false;
    this.pts = []; this.curv = []; this.half = [0, 0];
  }

  static oval(r, s, halfWidth) {
    const c = new Course();
    c.R = r; c.S = s; c.halfWidth = halfWidth;
    c.length = 2 * s + 2 * Math.PI * r;
    const n = 2000;
    for (let i = 0; i < n; i++) c.pts.push(c.point(i * c.length / n));
    return c;
  }

  static straightRun(length, halfWidth) {
    const c = new Course();
    c.straight = true; c.S = length; c.length = length; c.halfWidth = halfWidth;
    return c;
  }

  /** About 150 units a lap, corners no tighter than 7 units. Centred on the origin. */
  static circuitOf(unit, halfWidth) {
    const c = new Course();
    c.circuit = true; c.halfWidth = halfWidth;
    const step = 0.05; // the end is linear in the two free lengths: solve for a closed loop
    const e0 = trace(0, 0, step), ea = trace(1, 0, step), eb = trace(0, 1, step);
    const ax = ea[0] - e0[0], ay = ea[1] - e0[1], bx = eb[0] - e0[0], by = eb[1] - e0[1];
    const det = ax * by - ay * bx;
    const A = (-e0[0] * by + e0[1] * bx) / det, B = (-ax * e0[1] + ay * e0[0]) / det;
    const p = [], curv = [];
    trace(A, B, step, p, curv);
    let lo = [Infinity, Infinity], hi = [-Infinity, -Infinity], len = 0;
    for (let i = 0; i < p.length; i++) {
      const q = p[(i + 1) % p.length];
      len += Math.hypot(q[0] - p[i][0], q[1] - p[i][1]);
      lo = [Math.min(lo[0], p[i][0]), Math.min(lo[1], p[i][1])];
      hi = [Math.max(hi[0], p[i][0]), Math.max(hi[1], p[i][1])];
    }
    const mid = [(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2];
    c.pts = p.map((q) => [(q[0] - mid[0]) * unit, (q[1] - mid[1]) * unit]);
    c.curv = curv.map((k) => k / unit);
    c.length = len * unit;
    c.half = [(hi[0] - lo[0]) / 2 * unit, (hi[1] - lo[1]) / 2 * unit];
    c.R = 7 * unit;
    return c;
  }

  /** Corners as arc-length spans { from, to, turn } (+1 left, -1 right). */
  corners() {
    if (this.straight) return [];
    if (!this.circuit) {
      const piR = Math.PI * this.R;
      return [{ from: this.S, to: this.S + piR, turn: 1 }, { from: 2 * this.S + piR, to: 2 * this.S + 2 * piR, turn: 1 }];
    }
    const out = [], ds = this.length / this.pts.length;
    for (let i = 0; i < this.curv.length;) {
      if (this.curv[i] === 0) { i++; continue; }
      const turn = Math.sign(this.curv[i]);
      let j = i;
      while (j < this.curv.length && Math.sign(this.curv[j]) === turn) j++;
      out.push({ from: i * ds, to: j * ds, turn });
      i = j;
    }
    return out;
  }

  _mod(arc) { const a = arc % this.length; return a < 0 ? a + this.length : a; }

  point(arc) {
    if (this.straight) return [-this.S / 2 + arc, 0];
    let a = this._mod(arc);
    if (this.circuit) {
      const n = this.pts.length, f = a / this.length * n, i = Math.min(Math.floor(f), n - 1), t = f - i;
      const p = this.pts[i], q = this.pts[(i + 1) % n];
      return [p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t];
    }
    const { R, S } = this;
    if (a < S) return [-S / 2 + a, -R];
    a -= S;
    if (a < Math.PI * R) { const g = -Math.PI / 2 + a / R; return [S / 2 + R * Math.cos(g), R * Math.sin(g)]; }
    a -= Math.PI * R;
    if (a < S) return [S / 2 - a, R];
    a -= S;
    const g = Math.PI / 2 + a / R;
    return [-S / 2 + R * Math.cos(g), R * Math.sin(g)];
  }

  tangent(arc) {
    if (this.straight) return [1, 0];
    const p = this.point(arc), q = this.point(arc + 0.01);
    const n = Math.hypot(q[0] - p[0], q[1] - p[1]) || 1;
    return [(q[0] - p[0]) / n, (q[1] - p[1]) / n];
  }

  /** { arc, dist } of the closest point on the centre line. */
  nearest(p) {
    if (this.straight) return { arc: p[0] + this.S / 2, dist: Math.abs(p[1]) };
    let best = 0, bestD2 = Infinity;
    const pts = this.pts;
    for (let i = 0; i < pts.length; i++) {
      const dx = pts[i][0] - p[0], dy = pts[i][1] - p[1], d2 = dx * dx + dy * dy;
      if (d2 < bestD2) { bestD2 = d2; best = i; }
    }
    return { arc: best * this.length / pts.length, dist: Math.sqrt(bestD2) };
  }

  inCorner(arc) {
    if (this.straight) return false;
    const a = this._mod(arc);
    if (this.circuit) return this.curv[Math.min(Math.floor(a / this.length * this.curv.length), this.curv.length - 1)] !== 0;
    const corner = Math.PI * this.R;
    return (a >= this.S && a < this.S + corner) || a >= 2 * this.S + corner;
  }

  wrapDelta(d) {
    if (this.straight) return d;
    let w = (d + this.length / 2) % this.length;
    if (w < 0) w += this.length;
    return w - this.length / 2;
  }

  /** Half size of the centre line's bounding box (x, y), centred on the origin. */
  extent() { return this.circuit ? this.half : this.straight ? [this.S / 2, 0] : [this.S / 2 + this.R, this.R]; }
}
