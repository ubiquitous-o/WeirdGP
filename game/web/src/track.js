// The course as you see it: the port of game/desktop WgpRace.cpp BuildCourse. Grass, asphalt
// with white edge lines, red / white kerbs through the corners, a chequered start line and
// grid marks, striped barriers and the start gate. Visual only: the machines run on
// MuJoCo's flat floor. Everything is built in the MuJoCo frame and converted (x, z, -y).
import * as THREE from 'three';
import { GRID_PER_ROW } from './race.js';

export const FLOOR_MARGIN_BL = 40.0;
const STRAIGHT_LAPS = 5;
const P = (xy, z = 0) => [xy[0], z, -xy[1]];
const add = (a, b, k = 1) => [a[0] + b[0] * k, a[1] + b[1] * k];

/** Collects quads (given counter-clockwise seen from above / from the front) into one geometry. */
class Quads {
  constructor() { this.pos = []; this.uv = []; this.idx = []; }
  quad(a, b, c, d, uvs) {
    const base = this.pos.length / 3;
    for (const v of [a, b, c, d]) this.pos.push(...v);
    if (uvs) for (const u of uvs) this.uv.push(...u);
    this.idx.push(base, base + 1, base + 2, base, base + 2, base + 3);
  }
  /** Flat quad on the ground; UV is the world position over `tile` metres. */
  flat(a, b, c, d, z, tile = 1) {
    this.quad(P(a, z), P(b, z), P(c, z), P(d, z), [a, b, c, d].map((p) => [p[0] / tile, p[1] / tile]));
  }
  mesh(material, { shadow = true } = {}) {
    const g = new THREE.BufferGeometry();
    g.setAttribute('position', new THREE.Float32BufferAttribute(this.pos, 3));
    if (this.uv.length) g.setAttribute('uv', new THREE.Float32BufferAttribute(this.uv, 2));
    g.setIndex(this.idx);
    g.computeVertexNormals();
    const m = new THREE.Mesh(g, material);
    m.receiveShadow = shadow;
    return m;
  }
}

function canvasTexture(size, draw, { repeat = true, srgb = true } = {}) {
  const c = document.createElement('canvas');
  c.width = c.height = size;
  draw(c.getContext('2d'), size);
  const t = new THREE.CanvasTexture(c);
  if (repeat) t.wrapS = t.wrapT = THREE.RepeatWrapping;
  if (srgb) t.colorSpace = THREE.SRGBColorSpace;
  t.anisotropy = 8;
  return t;
}

function hash(a, b, seed) {
  let h = (Math.imul(a, 374761393) + Math.imul(b, 668265263) + Math.imul(seed, 2246822519)) >>> 0;
  h = Math.imul(h ^ (h >>> 13), 1274126177) >>> 0;
  return ((h ^ (h >>> 16)) & 0xffffff) / 0xffffff;
}

let grassTex, asphaltTex, asphaltBump, stripesTex, checkerTex;
function textures() {
  if (grassTex) return;
  // Grass: two greens of soft noise with mowing stripes.
  grassTex = canvasTexture(256, (g, n) => {
    const img = g.createImageData(n, n);
    for (let y = 0; y < n; y++) for (let x = 0; x < n; x++) {
      const cell = 42, fx = x / cell, fy = y / cell, x0 = Math.floor(fx), y0 = Math.floor(fy), tx = fx - x0, ty = fy - y0;
      const w = Math.ceil(n / cell), h00 = hash(x0 % w, y0 % w, 11), h10 = hash((x0 + 1) % w, y0 % w, 11), h01 = hash(x0 % w, (y0 + 1) % w, 11), h11 = hash((x0 + 1) % w, (y0 + 1) % w, 11);
      const sx = tx * tx * (3 - 2 * tx), sy = ty * ty * (3 - 2 * ty);
      const noise = (h00 * (1 - sx) + h10 * sx) * (1 - sy) + (h01 * (1 - sx) + h11 * sx) * sy;
      const v = (0.55 + 0.45 * (0.7 * noise + 0.3 * hash(x, y, 5))) * (Math.floor(y / 64) % 2 ? 1 : 0.86);
      const i = 4 * (y * n + x);
      img.data[i] = 60 * v; img.data[i + 1] = 122 * v; img.data[i + 2] = 48 * v; img.data[i + 3] = 255;
    }
    g.putImageData(img, 0, 0);
  });
  // Asphalt: stone chips of mixed size set in dark binder (a lighter take on the desktop's
  // 2048 px Voronoi tile), with a matching bump map.
  const N = 512, cells = 46, cell = N / cells;
  const height = new Float32Array(N * N), albedo = new Float32Array(N * N * 3);
  for (let y = 0; y < N; y++) for (let x = 0; x < N; x++) {
    const cx = Math.floor(x / cell), cy = Math.floor(y / cell);
    let d1 = 1e9, d2 = 1e9, gx = 0, gy = 0;
    for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) {
      const ix = ((cx + dx) % cells + cells) % cells, iy = ((cy + dy) % cells + cells) % cells;
      const px = (cx + dx + hash(ix, iy, 50)) * cell, py = (cy + dy + hash(ix, iy, 51)) * cell;
      const d = Math.hypot(x - px, y - py);
      if (d < d1) { d2 = d1; d1 = d; gx = ix; gy = iy; } else if (d < d2) d2 = d;
    }
    const grain = hash(x, y, 21), edge = d2 - d1, gap = 1.2 + 2.2 * hash(gx, gy, 52);
    let col = [0.014, 0.014, 0.015].map((v) => v * (0.8 + 0.5 * grain)), h = 0.08 * grain;
    if (hash(x, y, 31) > 0.97) col = [0.06, 0.058, 0.055];
    if (hash(gx, gy, 53) > 0.08 && edge > gap) {
      const t = hash(gx, gy, 57), v = hash(gx, gy, 58);
      const g0 = 0.022 + 0.035 * v;
      col = t < 0.05 ? [0.10, 0.08, 0.07].map((c) => c * (0.8 + 0.4 * v)) : t < 0.09 ? [0.085, 0.085, 0.085].map((c) => c * (0.8 + 0.4 * v)) : [g0, g0, g0 * 1.06];
      const rim = Math.min(1, (edge - gap) / 2.5);
      h = 0.3 + rim * (0.25 + 0.25 * hash(gx, gy, 55)) + 0.04 * grain;
    }
    const i = y * N + x;
    height[i] = h;
    albedo.set(col, 3 * i);
  }
  const toSrgb = (v) => 255 * Math.pow(Math.min(1, Math.max(0, v)), 1 / 2.2);
  asphaltTex = canvasTexture(N, (g) => {
    const img = g.createImageData(N, N);
    for (let i = 0; i < N * N; i++) { img.data[4 * i] = toSrgb(albedo[3 * i]); img.data[4 * i + 1] = toSrgb(albedo[3 * i + 1]); img.data[4 * i + 2] = toSrgb(albedo[3 * i + 2]); img.data[4 * i + 3] = 255; }
    g.putImageData(img, 0, 0);
  });
  asphaltBump = canvasTexture(N, (g) => {
    const img = g.createImageData(N, N);
    for (let i = 0; i < N * N; i++) { const v = 255 * Math.min(1, height[i]); img.data[4 * i] = img.data[4 * i + 1] = img.data[4 * i + 2] = v; img.data[4 * i + 3] = 255; }
    g.putImageData(img, 0, 0);
  }, { srgb: false });
  stripesTex = canvasTexture(64, (g, n) => { g.fillStyle = 'rgb(200,18,14)'; g.fillRect(0, 0, n, n); g.fillStyle = 'rgb(205,205,205)'; g.fillRect(n / 2, 0, n / 2, n); });
  checkerTex = canvasTexture(64, (g, n) => { g.fillStyle = 'rgb(240,240,240)'; g.fillRect(0, 0, n, n); g.fillStyle = 'rgb(15,15,15)'; g.fillRect(0, 0, n / 2, n / 2); g.fillRect(n / 2, n / 2, n / 2, n / 2); });
  stripesTex.magFilter = checkerTex.magFilter = THREE.NearestFilter;
}

const std = (color, roughness, map = null, extra = {}) => new THREE.MeshStandardMaterial({ color, roughness, map, metalness: 0, ...extra });

/** Returns { group, dims } for the race's course. dims: sizes other builders (lights, stands) need. */
export function buildTrack(race, loader) {
  textures();
  const c = race.course, L = c.length, W = c.halfWidth, bl = race.courseBl;
  const segs = c.circuit ? 720 : 240;
  const lineW = W * 0.05, kerbW = W * 0.16, wallGap = W * 0.75, wallH = Math.max(W * 0.22, 0.02);
  const z0 = 0.001 * Math.max(1, bl / 0.2); // a little above the floor
  const innerEdge = c.straight ? W + wallGap : Math.min(W + wallGap, 0.92 * c.R);
  const ribbonFrom = c.straight ? -3 * bl - race.gridDepth - race.gridBack : 0;
  const ribbonTo = c.straight ? L + 4 * bl : L;
  const group = new THREE.Group();

  const ribbon = (q, a, b, z, from, to, n, tile = 1) => {
    for (let i = 0; i < n; i++) {
      const s0 = from + i * (to - from) / n, s1 = from + (i + 1) * (to - from) / n;
      const c0 = c.point(s0), c1 = c.point(s1), t0 = c.tangent(s0), t1 = c.tangent(s1);
      const n0 = [-t0[1], t0[0]], n1 = [-t1[1], t1[0]];
      // a < b: left of travel is +n. Counter-clockwise from above: right edge first.
      q.flat(add(c0, n0, a), add(c1, n1, a), add(c1, n1, b), add(c0, n0, b), z, tile);
    }
  };
  const full = (q, a, b, z, tile) => ribbon(q, a, b, z, ribbonFrom, ribbonTo, c.straight ? 1 : segs, tile);

  // Grass (the ground all round) and the verge between kerb and barrier.
  const ex = c.extent()[0] + FLOOR_MARGIN_BL * bl, ey = c.extent()[1] + FLOOR_MARGIN_BL * bl;
  const grassMat = std(new THREE.Color(1.5, 1.5, 1.5), 0.95, grassTex);
  const grass = new Quads();
  grass.flat([-ex, -ey], [ex, -ey], [ex, ey], [-ex, ey], 0, 6 * bl);
  // The layers on the ground lie a millimetre or two apart, less than the depth buffer can
  // tell apart a few metres off: without help they swap places from frame to frame as the
  // camera moves (the lines and kerbs flicker). Each is pulled towards the camera in depth by
  // its place in the stack instead.
  const layer = (m, k) => { m.material.polygonOffset = true; m.material.polygonOffsetFactor = -k; m.material.polygonOffsetUnits = -8 * k; return m; };
  group.add(grass.mesh(grassMat));
  // Asphalt: the stones shrink for a field of small machines (the narrowest road).
  const tile = 1.2 * Math.min(1, Math.max(0.22, W / 5)) * 0.5; // the web tile holds about half the desktop's stones
  const road = new Quads();
  full(road, -W, W, z0, tile);
  group.add(layer(road.mesh(new THREE.MeshStandardMaterial({ map: asphaltTex, bumpMap: asphaltBump, bumpScale: 1.2, roughness: 0.86, color: new THREE.Color(1.6, 1.6, 1.6) })), 1));
  const verge = new Quads();
  full(verge, W + kerbW, innerEdge, z0, 6 * bl);
  full(verge, -W - wallGap, -W - kerbW, z0, 6 * bl);
  group.add(layer(verge.mesh(grassMat.clone()), 1));
  // White edge lines.
  const lines = new Quads();
  full(lines, W - lineW, W, z0 * 2);
  full(lines, -W, -W + lineW, z0 * 2);
  group.add(layer(lines.mesh(std(new THREE.Color(0.62, 0.62, 0.62), 0.7)), 2)); // white paint under floodlights: kept below the bloom threshold
  // Kerbs: red and white blocks just outside the lines, through every corner.
  const red = new Quads(), white = new Quads();
  const blockL = Math.max(kerbW * 2.5, 1e-3);
  const kerb = (from, to) => {
    const n = Math.max(1, Math.round((to - from) / blockL));
    for (let i = 0; i < n; i++) {
      const a = from + i * (to - from) / n, b = from + (i + 1) * (to - from) / n, q = i % 2 ? white : red;
      ribbon(q, W, W + kerbW, z0 * 2, a, b, 2);
      ribbon(q, -W - kerbW, -W, z0 * 2, a, b, 2);
    }
  };
  if (c.straight) {
    const kerbLen = 0.15 * L / STRAIGHT_LAPS;
    kerb(ribbonFrom, Math.min(ribbonFrom + kerbLen, L));
    kerb(Math.max(L - kerbLen, 0), ribbonTo);
  } else for (const k of c.corners()) kerb(k.from, k.to);
  group.add(layer(red.mesh(std(new THREE.Color(0.75, 0.05, 0.04), 0.6)), 2), layer(white.mesh(std(new THREE.Color(0.62, 0.62, 0.62), 0.6)), 2));
  // Chequered start line (and goal on the straight), and a white bar in front of each grid slot.
  const cellSize = 2 * W / 12;
  const chk = new Quads();
  const across = (s0, s1) => {
    const a = c.point(s0), b = c.point(s1), tg = c.tangent(s0), nn = [-tg[1], tg[0]];
    // UV along / across the line so the squares follow it whatever way the course points
    chk.quad(P(add(a, nn, -W), z0 * 4), P(add(b, nn, -W), z0 * 4), P(add(b, nn, W), z0 * 4), P(add(a, nn, W), z0 * 4), [[0, 0], [1, 0], [1, 6], [0, 6]]);
  };
  across(0, 2 * cellSize);
  if (c.straight) across(L, L + 2 * cellSize);
  group.add(layer(chk.mesh(std(new THREE.Color(0.62, 0.62, 0.62), 0.7, checkerTex)), 3));
  const marks = new Quads();
  const tg = c.tangent(0), nn = [-tg[1], tg[0]];
  const half = Math.min(0.8 * W / Math.min(Math.max(race.gridSpots.length, 1), GRID_PER_ROW), 0.45 * W);
  for (const p of race.gridSpots) {
    const f = add(p, tg, race.gridDepth * 0.9), f2 = add(f, tg, lineW * 1.5);
    marks.flat(add(f, nn, -half), add(f2, nn, -half), add(f2, nn, half), add(f, nn, half), z0 * 6);
  }
  group.add(layer(marks.mesh(std(new THREE.Color(0.9, 0.9, 0.9), 0.7)), 4));
  // Barriers: low walls with red / white stripes, both sides, standing back from the track.
  const walls = new Quads();
  const stripeL = Math.max(wallH * 3, 1e-3);
  const wall = (off) => {
    const count = c.straight ? 64 * STRAIGHT_LAPS : segs;
    for (let i = 0; i < count; i++) {
      const s0 = ribbonFrom + i * (ribbonTo - ribbonFrom) / count, s1 = ribbonFrom + (i + 1) * (ribbonTo - ribbonFrom) / count;
      const t0 = c.tangent(s0), t1 = c.tangent(s1);
      const a = add(c.point(s0), [-t0[1], t0[0]], off), b = add(c.point(s1), [-t1[1], t1[0]], off);
      walls.quad(P(a, 0), P(b, 0), P(b, wallH), P(a, wallH), [[s0 / stripeL, 0], [s1 / stripeL, 0], [s1 / stripeL, 1], [s0 / stripeL, 1]]);
    }
  };
  wall(innerEdge);
  wall(-W - wallGap);
  const wallMesh = walls.mesh(std(0xffffff, 0.6, stripesTex, { side: THREE.DoubleSide }));
  wallMesh.castShadow = true;
  group.add(wallMesh);

  // The start gate over the line: dark posts, a glowing red beam, the WEIRD GP sign on both faces.
  const gateP = c.point(-0.05 * W), yaw = Math.atan2(tg[1], tg[0]);
  const span = W + wallGap * 0.6, H = 1.25 * W, post = 0.12 * W, beamH = 0.28 * W;
  const gate = new THREE.Group();
  gate.position.set(...P(gateP, 0));
  gate.rotation.y = yaw; // local +x = along the course, local -z = to the left of travel
  const dark = std(new THREE.Color(0.02, 0.02, 0.025), 0.35);
  for (const side of [-1, 1]) {
    const m = new THREE.Mesh(new THREE.BoxGeometry(post, H, post), dark);
    m.position.set(0, H / 2, -side * span);
    m.castShadow = true;
    gate.add(m);
  }
  const beam = new THREE.Mesh(new THREE.BoxGeometry(post * 0.8, beamH, 2 * span + post),
    new THREE.MeshStandardMaterial({ color: 0x000000, emissive: new THREE.Color(0.9, 0.02, 0.03), emissiveIntensity: 1.5 }));
  beam.position.set(0, H - beamH / 2, 0);
  gate.add(beam);
  const sign = loader.load('./public/textures/gate_weirdgp.png');
  sign.colorSpace = THREE.SRGBColorSpace;
  sign.anisotropy = 8;
  for (const face of [-1, 1]) {
    const m = new THREE.Mesh(new THREE.PlaneGeometry(2 * span + post, beamH), new THREE.MeshBasicMaterial({ map: sign, transparent: true, toneMapped: false }));
    m.position.set(-face * (post * 0.4 + 0.004), H - beamH / 2, 0);
    m.rotation.y = -face * Math.PI / 2; // facing whoever looks at this face
    gate.add(m);
  }
  group.add(gate);

  return { group, dims: { W, L, bl, segs, lineW, kerbW, wallGap, wallH, z0, innerEdge, ribbonFrom, ribbonTo, ex, ey, gate: { span, H, post, beamH } } };
}

export { Quads, P, add, std, canvasTexture, hash };
