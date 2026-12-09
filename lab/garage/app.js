// WeirdGP garage: mesh -> machine (pieces -> parts -> joints -> body.json + glb).
// World frame is MuJoCo's: z up, meters. glTF (y up) is rotated on import.
import * as THREE from 'three';
import { OrbitControls } from 'three/addons/controls/OrbitControls.js';
import { GLTFLoader } from 'three/addons/loaders/GLTFLoader.js';
import { GLTFExporter } from 'three/addons/exporters/GLTFExporter.js';
import { RoomEnvironment } from 'three/addons/environments/RoomEnvironment.js';

const $ = (id) => document.getElementById(id);
const V3 = THREE.Vector3;
const MATERIALS = ['rubber', 'plastic', 'metal', 'felt'];
const PALETTE = ['#e6194b', '#3cb44b', '#4363d8', '#f58231', '#911eb4', '#42d4f4', '#f032e6',
  '#bfef45', '#fabed4', '#469990', '#dcbeff', '#9a6324'];
const MAX_HINGE = 359;

// ---------------------------------------------------------------- scene
THREE.Object3D.DEFAULT_UP.set(0, 0, 1);
const canvas = $('view');
const renderer = new THREE.WebGLRenderer({ canvas, antialias: true });
renderer.setPixelRatio(window.devicePixelRatio);
const scene = new THREE.Scene();
scene.background = new THREE.Color(0x2a2d31);
scene.environment = new THREE.PMREMGenerator(renderer).fromScene(new RoomEnvironment(), 0.04).texture;
const camera = new THREE.PerspectiveCamera(40, 1, 0.003, 200);
camera.position.set(0.8, -1.4, 0.9);
const controls = new OrbitControls(camera, canvas);
controls.target.set(0, 0, 0.2);
const sun = new THREE.DirectionalLight(0xffffff, 1.2);
sun.position.set(1, -2, 3);
scene.add(sun);
const grid = new THREE.GridHelper(4, 40, 0x666666, 0x3c3f44);
grid.rotation.x = Math.PI / 2;
scene.add(grid, new THREE.AxesHelper(0.1));
const model = new THREE.Group();
scene.add(model);
const cutPlane = new THREE.Mesh(new THREE.PlaneGeometry(1, 1),
  new THREE.MeshBasicMaterial({ color: 0xffaa33, transparent: true, opacity: 0.25, side: THREE.DoubleSide, depthWrite: false }));
cutPlane.visible = false;
scene.add(cutPlane);

function resize() {
  const w = canvas.clientWidth, h = canvas.clientHeight;
  renderer.setSize(w, h, false);
  camera.aspect = w / h;
  camera.updateProjectionMatrix();
}
new ResizeObserver(resize).observe(canvas);

// ---------------------------------------------------------------- state
let pieces = [];   // {id, name, geom (rest, world), mat, part, hidden, mesh}
let parts = [];    // {name, parent, material, collision, shrink, density, massOverride, color, joints}
let sel = new Set();
let curPart = null;
let nextId = 1;
let source = null; // {asset, gltf, scale}
let history = [];
let pickPivotFor = null; // joint waiting for a click
let sim = null;
const partGroups = new Map();

function status(msg, isErr = false) {
  $('status').textContent = msg;
  $('status').className = isErr ? 'err' : '';
}

// ---------------------------------------------------------------- geometry helpers
function nonIndexed(g) {
  return g.index ? g.toNonIndexed() : g;
}

function subset(g, tris) {
  const out = new THREE.BufferGeometry();
  for (const [name, attr] of Object.entries(g.attributes)) {
    const n = attr.itemSize;
    const arr = new attr.array.constructor(tris.length * 3 * n);
    let o = 0;
    for (const t of tris) {
      const start = t * 3 * n;
      for (let i = 0; i < 3 * n; i++) arr[o++] = attr.array[start + i];
    }
    out.setAttribute(name, new THREE.BufferAttribute(arr, n, attr.normalized));
  }
  out.computeBoundingBox();
  return out;
}

function triCentroids(g) {
  const p = g.attributes.position.array;
  const n = p.length / 9;
  const c = new Float32Array(n * 3);
  for (let t = 0; t < n; t++) {
    for (let k = 0; k < 3; k++) c[t * 3 + k] = (p[t * 9 + k] + p[t * 9 + 3 + k] + p[t * 9 + 6 + k]) / 3;
  }
  return c;
}

function components(g) {
  // Union-find over vertices welded by position.
  const p = g.attributes.position.array;
  const nv = p.length / 3;
  const key = new Map();
  const vid = new Int32Array(nv);
  for (let i = 0; i < nv; i++) {
    const k = `${Math.round(p[i * 3] * 1e5)},${Math.round(p[i * 3 + 1] * 1e5)},${Math.round(p[i * 3 + 2] * 1e5)}`;
    let id = key.get(k);
    if (id === undefined) { id = key.size; key.set(k, id); }
    vid[i] = id;
  }
  const parent = new Int32Array(key.size).map((_, i) => i);
  const find = (x) => { while (parent[x] !== x) { parent[x] = parent[parent[x]]; x = parent[x]; } return x; };
  const nt = nv / 3;
  for (let t = 0; t < nt; t++) {
    const a = find(vid[t * 3]), b = find(vid[t * 3 + 1]), c = find(vid[t * 3 + 2]);
    parent[b] = a; parent[find(c)] = a;
  }
  const groups = new Map();
  for (let t = 0; t < nt; t++) {
    const r = find(vid[t * 3]);
    if (!groups.has(r)) groups.set(r, []);
    groups.get(r).push(t);
  }
  return [...groups.values()];
}

function boxOf(geoms) {
  const b = new THREE.Box3();
  for (const g of geoms) { g.computeBoundingBox(); b.union(g.boundingBox); }
  return b;
}

// ---------------------------------------------------------------- pieces
function newPiece(name, geom, mat, part = null) {
  for (const [k, a] of Object.entries(geom.attributes)) {
    if (a.isInterleavedBufferAttribute) geom.setAttribute(k, a.clone()); // de-interleave for subset()
  }
  geom.computeBoundingBox();
  if (!geom.attributes.normal) geom.computeVertexNormals();
  return { id: nextId++, name, geom, mat, part, hidden: false, mesh: null };
}

function meshOf(p) {
  if (!p.mesh) {
    p.mesh = new THREE.Mesh(p.geom, p.mat.clone());
    p.mesh.userData.pieceId = p.id;
    p.baseMat = p.mesh.material;
  }
  return p.mesh;
}

function pushHistory() {
  history.push({ pieces: pieces.map((p) => ({ ...p })), sel: [...sel] });
  if (history.length > 50) history.shift();
}

function undo() {
  const h = history.pop();
  if (!h) return status('これ以上戻せません');
  pieces = h.pieces;
  sel = new Set(h.sel);
  rebuild();
}

function replacePiece(p, splits) {
  // splits: [[tris, suffix], ...] -> new pieces in p's place, same part.
  const g = nonIndexed(p.geom);
  const made = splits.filter(([t]) => t.length).map(([t, s]) => newPiece(`${p.name}${s}`, subset(g, t), p.mat, p.part));
  const i = pieces.indexOf(p);
  pieces.splice(i, 1, ...made);
  return made;
}

function selected() { return pieces.filter((p) => sel.has(p.id)); }

function splitComponents() {
  const targets = selected();
  if (!targets.length) return status('ピースを選んでください', true);
  pushHistory();
  const minPct = parseFloat($('minTris').value) || 0;
  const newSel = new Set();
  for (const p of targets) {
    const g = nonIndexed(p.geom);
    let comps = components(g).sort((a, b) => b.length - a.length);
    const nt = g.attributes.position.count / 3;
    const big = comps.filter((c) => c.length >= nt * minPct / 100);
    const small = comps.filter((c) => c.length < nt * minPct / 100);
    if (!big.length) { big.push(small.shift()); }
    if (small.length) {
      const cen = triCentroids(g);
      const centre = (c) => {
        const v = new V3();
        for (const t of c) v.add(new V3(cen[t * 3], cen[t * 3 + 1], cen[t * 3 + 2]));
        return v.divideScalar(c.length);
      };
      const bc = big.map(centre);
      for (const c of small) {
        const sc = centre(c);
        let best = 0;
        bc.forEach((v, i) => { if (v.distanceTo(sc) < bc[best].distanceTo(sc)) best = i; });
        big[best].push(...c);
      }
    }
    if (big.length < 2) continue;
    replacePiece(p, big.map((c, i) => [c, `.${i + 1}`])).forEach((q) => newSel.add(q.id));
  }
  sel = newSel;
  rebuild();
  status(`分割しました: ${newSel.size} ピース`);
}

function cutValue() {
  const ps = selected();
  if (!ps.length) return null;
  const b = boxOf(ps.map((p) => p.geom));
  const a = +$('cutAxis').value;
  const t = +$('cutPos').value;
  return { box: b, axis: a, value: b.min.getComponent(a) + t * (b.max.getComponent(a) - b.min.getComponent(a)) };
}

function updateCutPlane() {
  const c = cutValue();
  cutPlane.visible = !!c && !sim;
  if (!c) return;
  const size = c.box.getSize(new V3()).multiplyScalar(1.15);
  const ctr = c.box.getCenter(new V3());
  cutPlane.rotation.set(0, 0, 0);
  if (c.axis === 0) { cutPlane.rotation.y = Math.PI / 2; cutPlane.scale.set(size.z, size.y, 1); }
  if (c.axis === 1) { cutPlane.rotation.x = Math.PI / 2; cutPlane.scale.set(size.x, size.z, 1); }
  if (c.axis === 2) { cutPlane.scale.set(size.x, size.y, 1); }
  ctr.setComponent(c.axis, c.value);
  cutPlane.position.copy(ctr);
}

function planeCut() {
  const c = cutValue();
  if (!c) return status('ピースを選んでください', true);
  pushHistory();
  const newSel = new Set();
  for (const p of selected()) {
    const g = nonIndexed(p.geom);
    const cen = triCentroids(g);
    const lo = [], hi = [];
    for (let t = 0; t < cen.length / 3; t++) (cen[t * 3 + c.axis] < c.value ? lo : hi).push(t);
    if (!lo.length || !hi.length) { newSel.add(p.id); continue; }
    replacePiece(p, [[lo, '.a'], [hi, '.b']]).forEach((q) => newSel.add(q.id));
  }
  sel = newSel;
  rebuild();
}

function boxCut(rect) {
  const targets = sel.size ? selected() : pieces.filter((p) => !p.hidden);
  const cr = canvas.getBoundingClientRect();
  const inside = (v) => {
    const x = (v.x + 1) / 2 * cr.width, y = (1 - v.y) / 2 * cr.height;
    return v.z < 1 && x >= rect.x0 && x <= rect.x1 && y >= rect.y0 && y <= rect.y1;
  };
  pushHistory();
  model.updateMatrixWorld(true);
  const newSel = new Set();
  const v = new V3();
  for (const p of targets) {
    const g = nonIndexed(p.geom);
    const cen = triCentroids(g);
    const mw = meshOf(p).matrixWorld;
    const inT = [], outT = [];
    for (let t = 0; t < cen.length / 3; t++) {
      v.set(cen[t * 3], cen[t * 3 + 1], cen[t * 3 + 2]).applyMatrix4(mw).project(camera);
      (inside(v) ? inT : outT).push(t);
    }
    if (!inT.length) continue;
    if (!outT.length) { newSel.add(p.id); continue; }
    const [a, b] = replacePiece(p, [[outT, ''], [inT, '.cut']]);
    if (b) newSel.add(b.id); else if (a) newSel.add(a.id);
  }
  sel = newSel;
  rebuild();
  status(`囲んだ範囲: ${newSel.size} ピースを選択`);
}

// ---------------------------------------------------------------- parts / joints
function partByName(n) { return parts.find((p) => p.name === n); }

function orderedParts() {
  const out = [];
  const walk = (parent) => {
    for (const p of parts.filter((q) => (q.parent || null) === parent)) { out.push(p); walk(p.name); }
  };
  walk(null);
  for (const p of parts) if (!out.includes(p)) out.push(p); // orphans (bad parent)
  return out;
}

function descendants(name) {
  const out = new Set([name]);
  let grew = true;
  while (grew) {
    grew = false;
    for (const p of parts) if (p.parent && out.has(p.parent) && !out.has(p.name)) { out.add(p.name); grew = true; }
  }
  return out;
}

function addPart(name) {
  name = (name || '').trim();
  if (!/^[a-z0-9_]{1,30}$/.test(name)) return status('パーツ名は英小文字・数字・_ で', true);
  if (partByName(name)) return status('同名のパーツがあります', true);
  const root = parts.find((p) => !p.parent);
  parts.push({ name, parent: root ? (curPart || root.name) : null, material: 'plastic', collision: 'part',
    shrink: 1.0, density: 300, massOverride: null, color: parts.length % PALETTE.length, joints: [] });
  curPart = name;
  if (sel.size) assignSelected();
  rebuild();
}

function assignSelected() {
  if (!curPart) return status('先にパーツを選ぶか作ってください', true);
  if (!sel.size) return status('ピースを選んでください', true);
  pushHistory();
  for (const p of selected()) p.part = curPart;
  rebuild();
}

function deletePart(name) {
  const p = partByName(name);
  for (const q of parts) if (q.parent === name) q.parent = p.parent;
  for (const pc of pieces) if (pc.part === name) pc.part = null;
  parts = parts.filter((q) => q !== p);
  if (curPart === name) curPart = null;
  rebuild();
}

function partBoxes(part) {
  const ps = pieces.filter((p) => p.part === part.name && !p.hidden);
  const raw = part.collision === 'piece' ? ps.map((p) => boxOf([p.geom])) : (ps.length ? [boxOf(ps.map((p) => p.geom))] : []);
  return raw.map((b) => {
    const h = b.getSize(new V3()).multiplyScalar(0.5 * part.shrink);
    h.set(Math.max(h.x, 0.002), Math.max(h.y, 0.002), Math.max(h.z, 0.002));
    return { c: b.getCenter(new V3()), h };
  });
}

const boxVol = (b) => 8 * b.h.x * b.h.y * b.h.z;
// Volume enclosed by a piece's mesh (sum of signed tetrahedra about its centre). Open or
// paper-thin meshes give next to nothing, so it is floored at MIN_FILL of the piece's own
// bounding box. Same formula as lab/wgp/massfix.py, which applies it to saved machines.
const MIN_FILL = 0.02;
const volCache = new WeakMap();  // geometry -> volume (pieces are rebuilt, not edited in place)
function meshVolume(geom) {
  if (!volCache.has(geom)) volCache.set(geom, meshVolumeRaw(geom));
  return volCache.get(geom);
}
function meshVolumeRaw(geom) {
  const pos = geom.attributes.position, idx = geom.index;
  const n = idx ? idx.count : pos.count;
  const bb = boxOf([geom]); const c = bb.getCenter(new V3()); const sz = bb.getSize(new V3());
  const a = new V3(), b = new V3(), d = new V3();
  let v = 0;
  for (let i = 0; i + 2 < n; i += 3) {
    const i0 = idx ? idx.getX(i) : i, i1 = idx ? idx.getX(i + 1) : i + 1, i2 = idx ? idx.getX(i + 2) : i + 2;
    a.fromBufferAttribute(pos, i0).sub(c); b.fromBufferAttribute(pos, i1).sub(c); d.fromBufferAttribute(pos, i2).sub(c);
    v += a.dot(b.cross(d)) / 6;
  }
  const box = sz.x * sz.y * sz.z;  // an open mesh can give more than its box; cap it there
  return Math.min(Math.max(Math.abs(v), MIN_FILL * box), box);
}
// Part mass from what the part looks like (mesh volume x density), not from its collision
// boxes, so shrinking a box to avoid overlaps does not make the part weightless.
function autoMass(part) {
  return part.density * pieces.filter((p) => p.part === part.name && !p.hidden).reduce((s, p) => s + meshVolume(p.geom), 0);
}
function partMass(part) { return part.massOverride ?? autoMass(part); }

function subtreeMassCom(name) {
  let m = 0;
  const com = new V3();
  for (const n of descendants(name)) {
    const part = partByName(n);
    const boxes = partBoxes(part);
    const vol = boxes.reduce((s, b) => s + boxVol(b), 0) || 1;
    const pm = partMass(part);
    for (const b of boxes) { const bm = pm * boxVol(b) / vol; com.addScaledVector(b.c, bm); m += bm; }
  }
  return { m, com: m > 0 ? com.divideScalar(m) : com };
}

function estimateJoint(part, j) {
  const { m, com } = subtreeMassCom(part.name);
  const g = 9.81;
  let force, kp;
  if (j.type === 'hinge') {
    const axis = new V3(...j.axis).normalize();
    const r = com.clone().sub(new V3(...j.pivot));
    const lever = r.sub(axis.clone().multiplyScalar(r.dot(axis))).length();
    force = Math.max(0.2, 3 * m * g * lever);
    kp = force / 0.1; // ~0.03 rad sag under gravity
    j.armature = Math.max(0.002, +(0.2 * m * lever * lever).toFixed(4));
  } else {
    force = Math.max(0.5, 2 * m * g);
    kp = force / 0.03;
    j.armature = Math.max(0.002, +(0.2 * m).toFixed(4));
  }
  j.max_force = +force.toPrecision(3);
  j.kp = +kp.toPrecision(3);
  j.kv = +(kp * 0.02).toPrecision(3);
  j.damping = +(0.005 * force).toPrecision(2);
}

function addJoint(part) {
  if (!part.parent) return status('本体（親なし）には関節を付けられません', true);
  const ps = pieces.filter((p) => p.part === part.name);
  const c = ps.length ? boxOf(ps.map((p) => p.geom)).getCenter(new V3()) : new V3();
  const j = { name: `${part.name}_${part.joints.length + 1}`, type: 'hinge', axis: [0, 1, 0],
    pivot: c.toArray(), range: [-45, 45], kp: 20, kv: 0.4, max_force: 4, damping: 0.02, armature: 0.002, q: 0 };
  estimateJoint(part, j);
  part.joints.push(j);
  rebuild();
}

function jointMatrix(j) {
  const a = new V3(...j.axis).normalize();
  const q = j.q || 0;
  if (j.type === 'slide') return new THREE.Matrix4().makeTranslation(a.x * q, a.y * q, a.z * q);
  const [x, y, z] = j.pivot;
  return new THREE.Matrix4().makeTranslation(x, y, z)
    .multiply(new THREE.Matrix4().makeRotationAxis(a, THREE.MathUtils.degToRad(q)))
    .multiply(new THREE.Matrix4().makeTranslation(-x, -y, -z));
}

function updatePose() {
  if (sim) return;
  const M = new Map();
  for (const part of orderedParts()) {
    const m = (part.parent && M.get(part.parent)) ? M.get(part.parent).clone() : new THREE.Matrix4();
    for (const j of part.joints) m.multiply(jointMatrix(j));
    M.set(part.name, m);
    const g = partGroups.get(part.name);
    if (g) g.matrix.copy(m);
  }
  const u = partGroups.get('');
  if (u) u.matrix.identity();
}

// ---------------------------------------------------------------- scene rebuild
function groupFor(name) {
  let g = partGroups.get(name);
  if (!g) {
    g = new THREE.Group();
    g.matrixAutoUpdate = false;
    partGroups.set(name, g);
  }
  return g;
}

function rebuild(editor = true) {
  model.clear();
  for (const g of partGroups.values()) g.clear();
  partGroups.clear();
  const colorMode = $('partColors').checked;
  const size = boxOf(pieces.map((p) => p.geom)).getSize(new V3()).length() || 1;
  for (const p of pieces) {
    const m = meshOf(p);
    const part = p.part && partByName(p.part);
    if (p.part && !part) p.part = null;
    if (colorMode) {
      m.material = p.colorMat ||= new THREE.MeshStandardMaterial({ roughness: 0.7 });
      m.material.color.set(part ? PALETTE[part.color] : '#888888');
    } else {
      m.material = p.baseMat;
    }
    if (m.material.emissive) m.material.emissive.set(sel.has(p.id) ? 0x2255aa : 0x000000);
    m.visible = !p.hidden;
    groupFor(p.part || '').add(m);
  }
  const showBoxes = $('showBoxes').checked;
  for (const part of parts) {
    const g = groupFor(part.name);
    if (showBoxes) {
      for (const b of partBoxes(part)) {
        const e = new THREE.LineSegments(new THREE.EdgesGeometry(new THREE.BoxGeometry(b.h.x * 2, b.h.y * 2, b.h.z * 2)),
          new THREE.LineBasicMaterial({ color: PALETTE[part.color] }));
        e.position.copy(b.c);
        g.add(e);
      }
    }
    for (const j of part.joints) {
      const piv = new V3(...j.pivot);
      const ball = new THREE.Mesh(new THREE.SphereGeometry(size * 0.01), new THREE.MeshBasicMaterial({ color: 0xffdd00, depthTest: false }));
      ball.position.copy(piv);
      ball.renderOrder = 10;
      const arrow = new THREE.ArrowHelper(new V3(...j.axis).normalize(), piv, size * 0.15, j.type === 'hinge' ? 0xffdd00 : 0x00ddff);
      arrow.renderOrder = 10;
      arrow.traverse((o) => { if (o.material) o.material.depthTest = false; });
      g.add(ball, arrow);
    }
  }
  for (const g of partGroups.values()) model.add(g);
  updatePose();
  updateCutPlane();
  renderPieceList();
  renderPartList();
  if (editor) renderPartEditor();
  const bb = boxOf(pieces.map((p) => p.geom)).getSize(new V3());
  status(`${pieces.length} ピース / ${parts.length} パーツ / 大きさ ${(bb.x * 1000).toFixed(0)}×${(bb.y * 1000).toFixed(0)}×${(bb.z * 1000).toFixed(0)} mm`);
}

// ---------------------------------------------------------------- DOM helpers
function el(tag, attrs = {}, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (k.startsWith('on')) e.addEventListener(k.slice(2), v);
    else if (k === 'class') e.className = v;
    else if (k in e) e[k] = v;
    else e.setAttribute(k, v);
  }
  for (const kid of kids) if (kid != null) e.append(kid);
  return e;
}
const num = (value, on, step = 0.01) => el('input', { type: 'number', value, step, onchange: (e) => on(parseFloat(e.target.value)) });
function sel_(options, value, on) {
  const s = el('select', { onchange: (e) => on(e.target.value) });
  for (const [v, label] of options) s.append(el('option', { value: v, textContent: label, selected: v === value }));
  return s;
}
const r6 = (x) => +(+x).toFixed(6);

function renderPieceList() {
  const box = $('pieceList');
  box.replaceChildren();
  for (const p of pieces) {
    const part = p.part && partByName(p.part);
    const tris = (p.geom.index ? p.geom.index.count : p.geom.attributes.position.count) / 3;
    box.append(el('div', {
      class: 'item' + (sel.has(p.id) ? ' sel' : ''),
      onclick: (e) => { pick(p.id, e.ctrlKey || e.metaKey); },
    }, el('span', {}, el('button', {
        class: 'eye' + (p.hidden ? ' off' : ''), title: p.hidden ? '表示して書き出しに含める' : '非表示にして書き出しから外す',
        textContent: p.hidden ? '非表示' : '表示',
        onclick: (e) => { e.stopPropagation(); p.hidden = !p.hidden; sel.delete(p.id); rebuild(); },
      }), part ? el('span', { class: 'swatch', style: `background:${PALETTE[part.color]}` }) : null,
      p.name),
    el('span', { class: 'tag', textContent: `${part ? part.name : '未割当'} · ${tris}△` })));
  }
}

function renderPartList() {
  const box = $('partList');
  box.replaceChildren();
  for (const part of orderedParts()) {
    const depth = (() => { let d = 0, p = part; while (p.parent && (p = partByName(p.parent)) && d < 20) d++; return d; })();
    const n = pieces.filter((p) => p.part === part.name).length;
    box.append(el('div', { class: 'item' + (curPart === part.name ? ' sel' : ''), onclick: () => { curPart = part.name; renderPartList(); renderPartEditor(); } },
      el('span', {}, ' '.repeat(depth * 3), el('span', { class: 'swatch', style: `background:${PALETTE[part.color]}` }), part.name),
      el('span', { class: 'tag', textContent: `${n}ピース · ${partMass(part).toFixed(3)}kg · 関節${part.joints.length}` })));
  }
}

function renderPartEditor() {
  const box = $('partEditor');
  box.replaceChildren();
  const part = curPart && partByName(curPart);
  if (!part) return;
  const others = parts.filter((p) => !descendants(part.name).has(p.name));
  const refresh = () => rebuild();
  const soft = () => rebuild(false); // keep the form (and focus) as is
  box.append(
    el('label', {}, '親 ', sel_([['', '(なし = 本体)'], ...others.map((p) => [p.name, p.name])], part.parent || '', (v) => { part.parent = v || null; if (!part.parent) part.joints = []; refresh(); })),
    el('label', {}, '素材（摩擦） ', sel_(MATERIALS.map((m) => [m, m]), part.material, (v) => { part.material = v; })),
    el('label', {}, '当たり判定 ', sel_([['part', 'パーツで1箱'], ['piece', 'ピースごとに箱']], part.collision, (v) => { part.collision = v; refresh(); })),
    el('label', {}, '箱の縮小率 ', num(part.shrink, (v) => { part.shrink = v; soft(); }, 0.05)),
    el('label', {}, '密度 kg/m³ ', num(part.density, (v) => { part.density = v; soft(); }, 50)),
    el('label', {}, `質量 kg（空欄=自動 ${autoMass(part).toFixed(3)}） `,
      el('input', { type: 'number', step: 0.01, value: part.massOverride ?? '', onchange: (e) => { part.massOverride = e.target.value === '' ? null : parseFloat(e.target.value); refresh(); } })),
  );
  part.joints.forEach((j, ji) => {
    const fs = el('fieldset', {}, el('legend', { textContent: `関節 ${j.name}` }));
    const vec = (arr, on, step) => el('span', { class: 'vec' }, ...[0, 1, 2].map((i) => num(r6(arr[i]), (v) => { arr[i] = v; on(); }, step)));
    const range = j.type === 'hinge' ? [-MAX_HINGE, MAX_HINGE] : [-1, 1];
    const slider = el('input', { type: 'range', min: j.range[0], max: j.range[1], step: j.type === 'hinge' ? 1 : 0.001, value: j.q,
      oninput: (e) => { j.q = parseFloat(e.target.value); updatePose(); } });
    fs.append(
      el('label', {}, '名前 ', el('input', { value: j.name, onchange: (e) => { j.name = e.target.value.trim(); refresh(); } })),
      el('label', {}, '種類 ', sel_([['hinge', 'ヒンジ（回転）'], ['slide', 'スライド（直動）']], j.type, (v) => { j.type = v; j.range = v === 'hinge' ? [-45, 45] : [0, 0.1]; j.q = 0; estimateJoint(part, j); refresh(); })),
      el('div', { class: 'row' }, '軸 ', vec(j.axis, soft, 0.1),
        ...[['X', [1, 0, 0]], ['Y', [0, 1, 0]], ['Z', [0, 0, 1]]].map(([l, a]) => el('button', { textContent: l, onclick: () => { j.axis = [...a]; refresh(); } })),
        el('button', { textContent: '反転', onclick: () => { j.axis = j.axis.map((x) => -x); refresh(); } })),
      el('div', { class: 'row' }, '支点 ', vec(j.pivot, soft, 0.001)),
      el('div', { class: 'row' },
        el('button', { textContent: 'クリックで指定', onclick: () => { pickPivotFor = j; status('モデル上の支点をクリック（Esc で中止）'); } }),
        el('button', { textContent: '選択ピースの中心', onclick: () => {
          const ps = selected(); if (!ps.length) return status('ピースを選んでください', true);
          j.pivot = boxOf(ps.map((p) => p.geom)).getCenter(new V3()).toArray(); refresh(); } })),
      el('div', { class: 'row' }, `可動範囲 ${j.type === 'hinge' ? '°' : 'm'} `,
        num(j.range[0], (v) => { j.range[0] = Math.max(range[0], v); slider.min = j.range[0]; soft(); }, j.type === 'hinge' ? 5 : 0.005),
        num(j.range[1], (v) => { j.range[1] = Math.min(range[1], v); slider.max = j.range[1]; soft(); }, j.type === 'hinge' ? 5 : 0.005)),
      el('div', { class: 'row' }, '試す ', slider),
      el('div', { class: 'row' }, 'kp', num(j.kp, (v) => { j.kp = v; }, 1), 'kv', num(j.kv, (v) => { j.kv = v; }, 0.1)),
      el('div', { class: 'row' }, '最大力', num(j.max_force, (v) => { j.max_force = v; }, 0.5), '減衰', num(j.damping, (v) => { j.damping = v; }, 0.01)),
      el('div', { class: 'row' }, 'armature', num(j.armature, (v) => { j.armature = Math.max(0.002, v); }, 0.001)),
      el('div', { class: 'row' },
        el('button', { textContent: '力を質量から推定', onclick: () => { estimateJoint(part, j); refresh(); } }),
        el('button', { textContent: '関節を削除', onclick: () => { part.joints.splice(ji, 1); refresh(); } })),
    );
    box.append(fs);
  });
  box.append(el('div', { class: 'row' },
    part.parent ? el('button', { textContent: '関節を追加', onclick: () => addJoint(part) }) : el('span', { class: 'hint', textContent: '本体は関節なし（自由に動く）' }),
    el('button', { textContent: 'パーツを削除', onclick: () => deletePart(part.name) })));
}

// ---------------------------------------------------------------- picking
const raycaster = new THREE.Raycaster();
function rayHit(ev) {
  const r = canvas.getBoundingClientRect();
  const ndc = new THREE.Vector2(((ev.clientX - r.left) / r.width) * 2 - 1, -((ev.clientY - r.top) / r.height) * 2 + 1);
  raycaster.setFromCamera(ndc, camera);
  model.updateMatrixWorld(true);
  const meshes = pieces.filter((p) => !p.hidden).map(meshOf);
  return raycaster.intersectObjects(meshes, false)[0];
}

function pick(id, add) {
  if (!add) sel.clear();
  if (id != null) { if (add && sel.has(id)) sel.delete(id); else sel.add(id); }
  const p = pieces.find((q) => q.id === id);
  if (p && p.part && !add) curPart = p.part;
  rebuild();
}

let down = null;
canvas.addEventListener('pointerdown', (e) => {
  down = { x: e.clientX, y: e.clientY, shift: e.shiftKey };
  if (e.shiftKey) { controls.enabled = false; }
});
canvas.addEventListener('pointermove', (e) => {
  if (!down || !down.shift) return;
  const r = canvas.getBoundingClientRect();
  const s = $('selRect').style;
  s.display = 'block';
  s.left = `${Math.min(down.x, e.clientX) - r.left}px`; s.top = `${Math.min(down.y, e.clientY) - r.top}px`;
  s.width = `${Math.abs(e.clientX - down.x)}px`; s.height = `${Math.abs(e.clientY - down.y)}px`;
});
window.addEventListener('pointerup', (e) => {
  if (!down) return;
  const d = down;
  down = null;
  controls.enabled = true;
  $('selRect').style.display = 'none';
  const moved = Math.hypot(e.clientX - d.x, e.clientY - d.y);
  if (d.shift && moved > 4) {
    const r = canvas.getBoundingClientRect();
    return boxCut({ x0: Math.min(d.x, e.clientX) - r.left, x1: Math.max(d.x, e.clientX) - r.left,
      y0: Math.min(d.y, e.clientY) - r.top, y1: Math.max(d.y, e.clientY) - r.top });
  }
  if (moved > 4 || e.target !== canvas) return;
  const hit = rayHit(e);
  if (pickPivotFor) {
    if (!hit) return;
    // Pivot lives in the rest frame: undo the part's current pose.
    const inv = hit.object.parent.matrix.clone().invert();
    pickPivotFor.pivot = hit.point.clone().applyMatrix4(inv).toArray();
    pickPivotFor = null;
    return rebuild();
  }
  pick(hit ? hit.object.userData.pieceId : null, e.ctrlKey || e.metaKey);
});

window.addEventListener('keydown', (e) => {
  if (e.target.tagName === 'INPUT' || e.target.tagName === 'SELECT') return;
  if ((e.ctrlKey || e.metaKey) && e.key === 'z') { e.preventDefault(); undo(); }
  if (e.key === 'Escape') { pickPivotFor = null; sel.clear(); rebuild(); }
  if (e.key === 'h' && !e.shiftKey) hideSelected();
  if (e.key === 'H' && e.shiftKey) showAll();
});
function hideSelected() { for (const p of selected()) p.hidden = true; sel.clear(); rebuild(); }
function showAll() { for (const p of pieces) p.hidden = false; rebuild(); }
$('hideSelBtn').onclick = hideSelected;
$('showAllBtn').onclick = showAll;

// ---------------------------------------------------------------- import / open
const loader = new GLTFLoader();

function frame() {
  const b = boxOf(pieces.map((p) => p.geom));
  const c = b.getCenter(new V3());
  const s = b.getSize(new V3()).length() || 1;
  controls.target.copy(c);
  camera.position.copy(c).add(new V3(0.9, -1.6, 0.9).multiplyScalar(s * 0.9));
  camera.near = s * 0.005; camera.far = s * 100;
  camera.updateProjectionMatrix();
}

async function importAsset(asset, scale) {
  status('読み込み中...');
  const gltf = await loader.loadAsync(`/assets/${asset.id}/${asset.gltf}`);
  gltf.scene.updateMatrixWorld(true);
  const toZup = new THREE.Matrix4().makeRotationX(Math.PI / 2).multiply(new THREE.Matrix4().makeScale(scale, scale, scale));
  const made = [];
  gltf.scene.traverse((o) => {
    if (!o.isMesh) return;
    const g = o.geometry.clone().applyMatrix4(new THREE.Matrix4().multiplyMatrices(toZup, o.matrixWorld));
    const mats = Array.isArray(o.material) ? o.material : [o.material];
    made.push(newPiece(o.name || o.parent?.name || 'mesh', g, mats[0]));
  });
  const b = boxOf(made.map((p) => p.geom));
  const c = b.getCenter(new V3());
  for (const p of made) { p.geom.translate(-c.x, -c.y, -b.min.z); p.geom.computeBoundingBox(); }
  pieces = made; parts = []; sel = new Set(); curPart = null; history = [];
  $('selfCollision').checked = false;
  source = { asset: asset.id, gltf: asset.gltf, scale };
  stopSim();
  $('machineName').value = asset.id.toLowerCase().replace(/[^a-z0-9_]/g, '_').slice(0, 40);
  rebuild();
  frame();
}

async function openMachine(name) {
  status('読み込み中...');
  const body = await (await fetch(`/machines/${name}.json`)).json();
  const gar = await fetch(`/machines/${name}.garage.json`).then((r) => (r.ok ? r.json() : null));
  const gltf = await loader.loadAsync(`/machines/${name}.glb`);
  gltf.scene.updateMatrixWorld(true);
  const origin = new Map();
  const byName = Object.fromEntries(body.parts.map((p) => [p.name, p]));
  const originOf = (n) => {
    if (origin.has(n)) return origin.get(n);
    const P = byName[n];
    const o = P.parent ? originOf(P.parent).clone().add(new V3(...P.pos)) : new V3();
    origin.set(n, o);
    return o;
  };
  const gp = Object.fromEntries((gar?.parts || []).map((p) => [p.name, p]));
  // ballast_x/_y are hidden; the server puts them back on every save (garage.py finish_body)
  parts = body.parts.filter((P) => !P.name.startsWith('ballast_')).map((P, i) => {
    const o = originOf(P.name);
    const g = gp[P.name] || {};
    return {
      name: P.name, parent: P.parent || null, material: P.geoms[0].material || 'plastic',
      collision: g.collision || (P.geoms.length > 1 ? 'piece' : 'part'), shrink: g.shrink ?? 1,
      density: g.density ?? 300, massOverride: g.massOverride !== undefined ? g.massOverride : P.geoms.reduce((s, x) => s + x.mass, 0),
      color: g.color ?? i % PALETTE.length,
      joints: (P.joints || []).map((J) => ({ ...J, axis: [...J.axis], pivot: o.clone().add(new V3(...(J.pos || [0, 0, 0]))).toArray(), q: 0 })),
    };
  });
  const made = [];
  for (const node of gltf.scene.children) {
    node.traverse((o) => {
      if (!o.isMesh) return;
      made.push(newPiece(o.name || 'mesh', o.geometry.clone().applyMatrix4(o.matrixWorld), o.material, byName[node.name] ? node.name : null));
    });
  }
  pieces = made; sel = new Set(); curPart = parts[0]?.name ?? null; history = [];
  source = gar?.source || null;
  $('machineName').value = name;
  $('machineClass').value = body.class || 'middle';
  $('trainSpeed').value = body.train?.speed_max ?? 0.4;
  $('arcadeSpeed').value = body.arcade?.speed_max ?? 0.8;
  $('machineNote').value = body.note || '';
  $('selfCollision').checked = body.self_collision === true;
  stopSim();
  rebuild();
  frame();
}

// ---------------------------------------------------------------- export
function buildBody(strict) {
  const roots = parts.filter((p) => !p.parent);
  if (roots.length !== 1) throw new Error('本体（親なしのパーツ）はちょうど1つ必要です');
  const unassigned = pieces.filter((p) => !p.part && !p.hidden).length;
  if (strict && unassigned) throw new Error(`未割り当てのピースが ${unassigned} 個あります`);
  const origin = new Map();
  const out = [];
  for (const part of orderedParts()) {
    const boxes = partBoxes(part);
    if (!boxes.length) throw new Error(`${part.name}: ピースが割り当てられていません`);
    let o;
    if (!part.parent) o = new V3();
    else if (part.joints.length) o = new V3(...part.joints[0].pivot);
    else o = boxes[0].c.clone();
    origin.set(part.name, o);
    const vol = boxes.reduce((s, b) => s + boxVol(b), 0);
    const total = partMass(part);
    const rgba = [...new THREE.Color(PALETTE[part.color]).toArray().map((x) => r6(x)), 1];
    const P = {
      name: part.name,
      parent: part.parent || null,
      geoms: boxes.map((b) => ({
        type: 'box', size: b.h.toArray().map(r6), pos: b.c.clone().sub(o).toArray().map(r6),
        mass: r6(Math.max(1e-4, total * boxVol(b) / vol)), material: part.material, rgba,
      })),
    };
    if (part.parent) P.pos = o.clone().sub(origin.get(part.parent)).toArray().map(r6);
    if (part.joints.length) {
      P.joints = part.joints.map((j) => {
        const J = { name: j.name, type: j.type, axis: new V3(...j.axis).normalize().toArray().map(r6),
          range: j.range.map(r6), kp: j.kp, kv: j.kv, max_force: j.max_force, damping: j.damping, armature: j.armature };
        const jp = new V3(...j.pivot).sub(o);
        if (jp.length() > 1e-9) J.pos = jp.toArray().map(r6);
        return J;
      });
    }
    out.push(P);
  }
  const bb = boxOf(pieces.map((p) => p.geom)).getSize(new V3());
  const body = {
    schema: 1,
    name: $('machineName').value.trim() || 'untitled',
    class: $('machineClass').value,
    note: $('machineNote').value,
    self_collision: $('selfCollision').checked,
    arcade: { speed_max: parseFloat($('arcadeSpeed').value) },
    train: { speed_max: parseFloat($('trainSpeed').value), spawn_height: 0.02,
      body_length: r6(Math.max(bb.x, bb.y)), upright: [0, 0, 1] },
    parts: out,
  };
  return { body, origin };
}

async function buildGlb(origin) {
  const exp = new THREE.Scene();
  for (const part of orderedParts()) {
    const o = origin.get(part.name);
    const g = new THREE.Group();
    g.name = part.name;
    g.position.copy(o);
    for (const p of pieces.filter((q) => q.part === part.name && !q.hidden)) {
      const m = new THREE.Mesh(p.geom.clone().translate(-o.x, -o.y, -o.z), p.baseMat || p.mat);
      m.name = p.name;
      g.add(m);
    }
    exp.add(g);
  }
  const buf = await new GLTFExporter().parseAsync(exp, { binary: true });
  return await new Promise((res) => {
    const fr = new FileReader();
    fr.onload = () => res(fr.result.split(',')[1]);
    fr.readAsDataURL(new Blob([buf]));
  });
}

async function post(url, obj) {
  const r = await fetch(url, { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(obj) });
  const j = await r.json();
  if (j.error) throw new Error(j.error);
  return j;
}

async function save() {
  const log = $('saveLog');
  log.className = '';
  try {
    const { body, origin } = buildBody(true);
    log.textContent = '書き出し中...';
    const glb = await buildGlb(origin);
    const garage = { source, parts: parts.map((p) => ({ name: p.name, collision: p.collision, shrink: p.shrink,
      density: p.density, massOverride: p.massOverride, color: p.color })) };
    const r = await post('/api/save', { name: body.name, body, glb, garage });
    log.textContent = `保存しました: ${r.path}\n関節 ${body.parts.reduce((s, p) => s + (p.joints?.length || 0), 0)} / 総質量 ${parts.reduce((s, p) => s + partMass(p), 0).toFixed(3)} kg`;
    refreshLists();
  } catch (err) {
    log.className = 'err';
    log.textContent = err.message;
  }
}

// ---------------------------------------------------------------- physics preview
async function runSim() {
  try {
    const { body, origin } = buildBody(false);
    $('simInfo').textContent = '計算中...';
    const r = await post('/api/simulate', { body, seconds: 6 });
    sim = { ...r, origin, t0: performance.now() };
    cutPlane.visible = false;
    $('simInfo').textContent = `${r.unstable ? '⚠ 物理が破綻しました（関節の力や質量を見直して） / ' : ''}総質量 ${r.total_mass.toFixed(3)} kg / 最大速度 ${r.max_root_speed.toFixed(2)} m/s`;
    $('simInfo').className = r.unstable ? 'err' : '';
  } catch (err) {
    $('simInfo').textContent = err.message;
    $('simInfo').className = 'err';
  }
}

function stopSim() {
  sim = null;
  $('simInfo').textContent = '';
  updatePose();
  updateCutPlane();
}

const tmpM = new THREE.Matrix4();
function playSim(now) {
  if (!sim || !sim.frames.length) return;
  const k = Math.floor((now - sim.t0) / 1000 / sim.dt) % sim.frames.length;
  const f = sim.frames[k];
  sim.parts.forEach((name, i) => {
    const g = partGroups.get(name);
    if (!g) return;
    const [x, y, z, qw, qx, qy, qz] = f[i];
    const o = sim.origin.get(name);
    g.matrix.compose(new V3(x, y, z), new THREE.Quaternion(qx, qy, qz, qw), new V3(1, 1, 1))
      .multiply(tmpM.makeTranslation(-o.x, -o.y, -o.z));
  });
}

// ---------------------------------------------------------------- wiring
let listing = { assets: [], machines: [] };
async function refreshLists() {
  listing = await (await fetch('/api/list')).json();
  $('assetSel').replaceChildren(...listing.assets.map((a) => el('option', { value: a.id, textContent: a.name })));
  suggestScale();
  $('machineSel').replaceChildren(...listing.machines.filter((m) => m.glb).map((m) => el('option', { value: m.name, textContent: m.name })));
}

// source.json may carry "scale": the factor that brings the asset to meters (Sketchfab
// models come in cm, mm or arbitrary units). Picking the asset fills it in.
function suggestScale() {
  const a = listing.assets.find((x) => x.id === $('assetSel').value);
  $('importScale').value = a?.scale ?? 1;
}
$('assetSel').onchange = suggestScale;
$('importBtn').onclick = () => {
  const a = listing.assets.find((x) => x.id === $('assetSel').value);
  if (a) importAsset(a, parseFloat($('importScale').value) || 1).catch((e) => status(e.message, true));
};
$('openBtn').onclick = () => { const n = $('machineSel').value; if (n) openMachine(n).catch((e) => status(e.message, true)); };
$('splitCompBtn').onclick = splitComponents;
$('cutBtn').onclick = planeCut;
$('cutAxis').onchange = updateCutPlane;
$('cutPos').oninput = updateCutPlane;
$('undoBtn').onclick = undo;
$('partColors').onchange = rebuild;
$('showBoxes').onchange = rebuild;
$('addPartBtn').onclick = () => { addPart($('newPartName').value); $('newPartName').value = ''; };
$('newPartName').addEventListener('keydown', (e) => { if (e.key === 'Enter') $('addPartBtn').click(); });
$('assignBtn').onclick = assignSelected;
$('saveBtn').onclick = save;
$('simBtn').onclick = runSim;
$('simStop').onclick = stopSim;

renderer.setAnimationLoop((now) => {
  playSim(now);
  controls.update();
  renderer.render(scene, camera);
});
resize();
refreshLists().then(() => status('素材を選んで「素材を読み込む」'));
