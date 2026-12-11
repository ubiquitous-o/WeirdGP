// Web prototype: pick machines, and they run their trained policies in MuJoCo (WebAssembly)
// in this page, with no server and no Python. Rendering is three.js with the lab's glb
// models (collision shapes until a model has loaded). The course is a placeholder ring.
import * as THREE from 'three';
import { OrbitControls } from 'three/addons/controls/OrbitControls.js';
import { GLTFLoader } from 'three/addons/loaders/GLTFLoader.js';
import { RoomEnvironment } from 'three/addons/environments/RoomEnvironment.js';
import loadMujoco from '@mujoco/mujoco';
import { Machine } from './sim.js';

const $ = (id) => document.getElementById(id);
const err = $('err');
window.addEventListener('error', (e) => { err.textContent = String(e.message); });
window.addEventListener('unhandledrejection', (e) => { err.textContent = String(e.reason); });

const MAX_ENTRY = 12;
// MuJoCo is z up; three.js is y up: (x, y, z) -> (x, z, -y).
const toThree = (x, y, z) => new THREE.Vector3(x, z, -y);
const Z_UP = new THREE.Quaternion().setFromAxisAngle(new THREE.Vector3(1, 0, 0), -Math.PI / 2);

const mujoco = await loadMujoco();
const index = await (await fetch('./public/data/index.json')).json();

// -- scene ----------------------------------------------------------------------------
const renderer = new THREE.WebGLRenderer({ antialias: true });
renderer.setPixelRatio(Math.min(devicePixelRatio, 2));
renderer.shadowMap.enabled = true;
renderer.toneMapping = THREE.ACESFilmicToneMapping;
document.body.prepend(renderer.domElement);
const scene = new THREE.Scene();
scene.background = new THREE.Color(0x15151c);
scene.fog = new THREE.Fog(0x15151c, 12, 60);
// Metal parts are black without something to reflect: a neutral studio environment.
scene.environment = new THREE.PMREMGenerator(renderer).fromScene(new RoomEnvironment(), 0.04).texture;
scene.environmentIntensity = 0.9;
const camera = new THREE.PerspectiveCamera(45, 1, 0.01, 300);
const controls = new OrbitControls(camera, renderer.domElement);
controls.enableDamping = true;
controls.maxPolarAngle = Math.PI / 2 - 0.03;
scene.add(new THREE.HemisphereLight(0xffffff, 0x30303a, 0.5));
const sun = new THREE.DirectionalLight(0xffffff, 2.2);
sun.castShadow = true;
sun.shadow.mapSize.set(2048, 2048);
scene.add(sun);
const ground = new THREE.Mesh(new THREE.CircleGeometry(150, 64), new THREE.MeshStandardMaterial({ color: 0x2c7a3a, roughness: 1 }));
ground.rotation.x = -Math.PI / 2;
ground.receiveShadow = true;
scene.add(ground);
const world = new THREE.Group(); // MuJoCo frame (z up) inside the y-up scene: glb parts live here
world.quaternion.copy(Z_UP);
scene.add(world);
const courseGroup = new THREE.Group();
scene.add(courseGroup);

function geomMesh(model, g) {
  const type = model.geom_type[g], s = model.geom_size.subarray(3 * g, 3 * g + 3);
  const T = mujoco.mjtGeom;
  let geo;
  if (type === T.mjGEOM_BOX.value) geo = new THREE.BoxGeometry(2 * s[0], 2 * s[1], 2 * s[2]);
  else if (type === T.mjGEOM_SPHERE.value) geo = new THREE.SphereGeometry(s[0], 20, 14);
  else if (type === T.mjGEOM_CAPSULE.value) geo = new THREE.CapsuleGeometry(s[0], 2 * s[1], 6, 14).rotateX(Math.PI / 2);
  else if (type === T.mjGEOM_CYLINDER.value) geo = new THREE.CylinderGeometry(s[0], s[0], 2 * s[1], 20).rotateX(Math.PI / 2);
  else return null;
  const c = model.geom_rgba.subarray(4 * g, 4 * g + 4);
  const mesh = new THREE.Mesh(geo, new THREE.MeshStandardMaterial({ color: new THREE.Color(c[0], c[1], c[2]), roughness: 0.6 }));
  mesh.castShadow = true;
  return mesh;
}

// -- data, loaded once per machine ------------------------------------------------------
const defCache = new Map(), glbCache = new Map();
const loader = new GLTFLoader();
const loadDef = (name) => {
  if (!defCache.has(name)) defCache.set(name, fetch(`./public/data/${name}.json`).then((r) => r.json()));
  return defCache.get(name);
};
const loadGlb = (def) => {
  if (!glbCache.has(def.machine)) glbCache.set(def.machine, loader.loadAsync(`./${def.glb}`));
  return glbCache.get(def.machine);
};

// -- race -----------------------------------------------------------------------------
// Each machine is its own MuJoCo model (as in the game), so they do not collide. The course
// is a ring with one lane per machine, small machines inside; a machine aims at a point a
// little ahead on its lane, flat out.
let racers = [], showShapes = false, focus = 0, raceId = 0, simTime = 0;
const look = new THREE.Vector3();

function clearRace() {
  raceId++;
  for (const r of racers) {
    for (const [, mesh] of r.meshes) { scene.remove(mesh); mesh.geometry.dispose(); mesh.material.dispose(); }
    for (const [, node] of r.parts) world.remove(node);
    r.m.dispose();
  }
  racers = [];
  courseGroup.clear();
}

async function startRace(names) {
  clearRace();
  const id = raceId;
  const defs = (await Promise.all(names.map(loadDef))).sort((a, b) => a.body_length - b.body_length);
  if (id !== raceId) return;
  let radius = 3.0, outer = radius;
  racers = defs.map((def) => {
    const lane = Math.max(0.5, def.body_length * 1.6);
    radius += lane / 2;
    const m = new Machine(mujoco, def);
    const meshes = [];
    for (let g = 0; g < m.model.ngeom; g++) {
      if (m.model.geom_bodyid[g] === 0) continue; // the floor
      const mesh = geomMesh(m.model, g);
      if (mesh) { scene.add(mesh); meshes.push([g, mesh]); }
    }
    const r = { def, m, meshes, parts: [], radius, lane, angle: 0, dist: 0, speed: 0 };
    radius += lane / 2;
    outer = radius;
    if (def.glb) {
      loadGlb(def).then((gltf) => {
        if (id !== raceId) return;
        const copy = gltf.scene.clone(true);
        for (const node of [...copy.children]) {
          const b = def.bodies.indexOf(node.name);
          if (b < 1) continue;
          node.traverse((o) => { if (o.isMesh) { o.castShadow = true; o.receiveShadow = true; } });
          world.add(node);
          r.parts.push([b, node]);
        }
        for (const [, mesh] of r.meshes) mesh.visible = showShapes;
      }).catch((e) => { err.textContent = `${def.machine}.glb: ${e}`; });
    }
    return r;
  });
  const road = new THREE.Mesh(new THREE.RingGeometry(2.7, outer + 0.3, 128), new THREE.MeshStandardMaterial({ color: 0x4a4a50, roughness: 0.95 }));
  road.rotation.x = -Math.PI / 2; road.position.y = 0.001; road.receiveShadow = true;
  const line = new THREE.Mesh(new THREE.PlaneGeometry(outer + 0.3 - 2.7, 0.12), new THREE.MeshBasicMaterial({ color: 0xffffff }));
  line.rotation.x = -Math.PI / 2; line.position.set((outer + 0.3 + 2.7) / 2, 0.002, 0);
  courseGroup.add(road, line);
  const span = outer + 2;
  Object.assign(sun.shadow.camera, { left: -span, right: span, top: span, bottom: -span, near: 0.5, far: 4 * span });
  sun.shadow.camera.updateProjectionMatrix();
  sun.position.set(span * 0.4, span * 1.2, span * 0.5);
  restart();
  focus = racers.length - 1;
  const f = racers[focus], size = Math.max(0.3, f.def.body_length);
  look.copy(toThree(f.radius, 0, size / 2));
  camera.position.copy(look).add(new THREE.Vector3(size * 2.2, size * 1.6, size * 2.6));
  setScreen(false);
}

function restart() {
  simTime = 0;
  for (const r of racers) {
    r.m.place(r.radius, 0, Math.PI / 2); // on the line, facing along the lane (counter-clockwise)
    r.angle = 0; r.dist = 0; r.speed = 0;
  }
}

function stepRacer(r) {
  const q = r.m.data.qpos;
  const a = Math.atan2(q[1], q[0]);
  let d = a - (r.angle % (2 * Math.PI));
  d = ((d + 3 * Math.PI) % (2 * Math.PI)) - Math.PI; // progress since the last step
  r.angle += d;
  r.dist = r.angle * r.radius;
  // Aim at the lane about one body length ahead (at least 0.1 rad).
  const ahead = a + Math.max(0.1, Math.max(r.def.body_length, r.speed * 0.6) / r.radius);
  const tx = r.radius * Math.cos(ahead) - q[0], ty = r.radius * Math.sin(ahead) - q[1];
  const n = Math.hypot(tx, ty) || 1;
  r.m.step([r.def.speed_max * tx / n, r.def.speed_max * ty / n]); // flat out toward it
  r.speed = Math.hypot(r.m.vEma[0], r.m.vEma[1]);
}

const m4 = new THREE.Matrix4(), tq = new THREE.Quaternion();
function sync(r) {
  const d = r.m.data;
  if (showShapes || r.parts.length === 0) {
    const pos = d.geom_xpos, mat = d.geom_xmat;
    for (const [g, mesh] of r.meshes) {
      const o = 9 * g;
      m4.set(mat[o], mat[o + 1], mat[o + 2], 0, mat[o + 3], mat[o + 4], mat[o + 5], 0, mat[o + 6], mat[o + 7], mat[o + 8], 0, 0, 0, 0, 1);
      mesh.quaternion.copy(Z_UP).multiply(tq.setFromRotationMatrix(m4));
      mesh.position.copy(toThree(pos[3 * g], pos[3 * g + 1], pos[3 * g + 2]));
    }
  }
  const xp = d.xpos, xq = d.xquat;
  for (const [b, node] of r.parts) {
    node.position.set(xp[3 * b], xp[3 * b + 1], xp[3 * b + 2]);
    node.quaternion.set(xq[4 * b + 1], xq[4 * b + 2], xq[4 * b + 3], xq[4 * b]);
  }
}

// -- entry select ---------------------------------------------------------------------
const picked = new Set();
let cursor = 0, selecting = true;
const grid = $('grid');
const cards = index.map((e, i) => {
  const c = document.createElement('div');
  c.className = 'card';
  c.innerHTML = `<div class="en">${e.name}</div><div class="ja">${e.name_ja} — ${e.nick}</div>`
    + `<div class="sp">${e.speed.toFixed(2)} m/s &nbsp; ${e.body_length.toFixed(2)} m &nbsp; ${e.mass.toFixed(2)} kg</div>`;
  c.addEventListener('click', () => { cursor = i; toggle(e.machine); });
  grid.appendChild(c);
  return c;
});
function refresh() {
  cards.forEach((c, i) => {
    c.classList.toggle('on', picked.has(index[i].machine));
    c.classList.toggle('cur', i === cursor);
  });
  $('count').textContent = `ENTRY ${picked.size} / ${MAX_ENTRY}`;
  $('start').disabled = picked.size === 0;
}
function toggle(name) {
  if (picked.has(name)) picked.delete(name);
  else if (picked.size < MAX_ENTRY) picked.add(name);
  refresh();
}
function setScreen(select) {
  selecting = select;
  $('select').hidden = !select;
  for (const id of ['hud', 'keys', 'who']) $(id).hidden = select;
}
const go = () => { if (picked.size) startRace([...picked]); };
$('start').addEventListener('click', go);
$('clear').addEventListener('click', () => { picked.clear(); refresh(); });
$('random').addEventListener('click', () => {
  picked.clear();
  const pool = index.map((e) => e.machine);
  while (picked.size < Math.min(8, index.length)) picked.add(pool.splice(Math.floor(Math.random() * pool.length), 1)[0]);
  refresh();
});
refresh();

addEventListener('keydown', (e) => {
  if (selecting) {
    const cols = Math.max(1, Math.round(grid.clientWidth / cards[0].getBoundingClientRect().width));
    const move = { ArrowLeft: -1, ArrowRight: 1, ArrowUp: -cols, ArrowDown: cols }[e.code];
    if (move) { cursor = Math.min(index.length - 1, Math.max(0, cursor + move)); cards[cursor].scrollIntoView({ block: 'nearest' }); refresh(); }
    else if (e.code === 'Space') toggle(index[cursor].machine);
    else if (e.code === 'Enter' || e.code === 'Tab') go();
    else if (e.code === 'KeyR') { picked.clear(); refresh(); }
    else return;
    e.preventDefault();
    return;
  }
  if (e.code === 'KeyX') focus = (focus + 1) % racers.length;
  else if (e.code === 'KeyZ') focus = (focus + racers.length - 1) % racers.length;
  else if (e.code === 'KeyR') restart();
  else if (e.code === 'Escape') { clearRace(); setScreen(true); }
  else if (e.code === 'KeyG') { // collision shapes on / off
    showShapes = !showShapes;
    for (const r of racers) for (const [, mesh] of r.meshes) mesh.visible = showShapes || r.parts.length === 0;
  }
});

function resize() {
  renderer.setSize(innerWidth, innerHeight);
  camera.aspect = innerWidth / innerHeight;
  camera.updateProjectionMatrix();
}
addEventListener('resize', resize);
resize();

// -- loop -----------------------------------------------------------------------------
const DT = 0.02; // control period (def.dt), the same for every machine
const rows = $('rows'), stat = $('stat'), who = $('who');
let acc = 0, last = performance.now(), simMs = 0, frames = 0;
function frame(now) {
  requestAnimationFrame(frame);
  const elapsed = Math.min((now - last) / 1000, 0.1); // never more than 5 steps of catch-up
  last = now;
  if (!racers.length) { renderer.render(scene, camera); return; }
  acc += elapsed;
  const t0 = performance.now();
  while (acc >= DT) {
    for (const r of racers) stepRacer(r);
    acc -= DT; simTime += DT;
  }
  simMs += 0.1 * (performance.now() - t0 - simMs);
  for (const r of racers) sync(r);

  const f = racers[Math.min(focus, racers.length - 1)], q = f.m.data.qpos;
  const move = toThree(q[0], q[1], q[2]).sub(look).multiplyScalar(0.08); // smooth follow, like the game's focus cam
  look.add(move); camera.position.add(move);
  controls.target.copy(look);
  controls.update();
  renderer.render(scene, camera);

  if (frames++ % 10 === 0) {
    const order = [...racers].sort((a, b) => b.dist - a.dist);
    rows.innerHTML = order.map((r, i) => `<tr class="${r === f ? 'focus' : ''}"><td>${i + 1}</td><td>${r.def.name}</td>`
      + `<td class="n">${r.speed.toFixed(2)} m/s</td><td class="n">${Math.max(0, r.dist).toFixed(1)} m</td></tr>`).join('');
    stat.textContent = `t ${simTime.toFixed(1)} s   physics ${simMs.toFixed(2)} ms/frame   rollbacks ${racers.reduce((s, r) => s + r.m.rollbacks, 0)}`;
    who.querySelector('.en').textContent = `${order.indexOf(f) + 1}  ${f.def.name}`;
    who.querySelector('.ja').textContent = `${f.def.name_ja} — ${f.def.nick}   ${f.speed.toFixed(2)} m/s`;
  }
}
window.wgp = { get racers() { return racers; }, get simTime() { return simTime; } }; // for checks from the console
requestAnimationFrame(frame);
