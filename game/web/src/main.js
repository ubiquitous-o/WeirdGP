// WEIRD GP in the browser: the desktop game's watching mode (STOIC) with the same flow, course,
// cameras, screens and sound. MuJoCo (WebAssembly) steps every machine and its policy here in
// the page; three.js draws. Title -> entry select -> intro -> countdown -> race -> results.
import * as THREE from 'three';
import { GLTFLoader } from 'three/addons/loaders/GLTFLoader.js';
import { RoomEnvironment } from 'three/addons/environments/RoomEnvironment.js';
import { EffectComposer } from 'three/addons/postprocessing/EffectComposer.js';
import { RenderPass } from 'three/addons/postprocessing/RenderPass.js';
import { UnrealBloomPass } from 'three/addons/postprocessing/UnrealBloomPass.js';
import { OutputPass } from 'three/addons/postprocessing/OutputPass.js';
import { ShaderPass } from 'three/addons/postprocessing/ShaderPass.js';
import loadMujoco from '@mujoco/mujoco';
import { Machine } from './sim.js';
import { Race, INTRO_SHOT, WATCH_START_HOLD } from './race.js';
import { WatchCamera, FOV_H, bounds } from './camera.js';
import { buildTrack } from './track.js';
import { buildScenery, buildLights } from './scenery.js';
import { playBgm, playSe, unlock, tickAudio, IntroSound } from './audio.js';

const MAX_RACERS = 12;
const $ = (id) => document.getElementById(id);
const q = (sel) => document.querySelector(sel);
const err = $('err');
// Japanese for a Japanese browser, English for everyone else (?lang=ja / ?lang=en overrides).
const JA = (new URLSearchParams(location.search).get('lang') || navigator.language || 'en').toLowerCase().startsWith('ja');
document.documentElement.lang = JA ? 'ja' : 'en';
document.body.classList.add(JA ? 'ja' : 'en');
// The machines' ring names in English (the index carries the Japanese ones).
const NICK_EN = {
  ph_laptop: 'The Folding Mastermind', ph_ladder: 'Born for the Ladder Match', ph_cabinet: 'The Walking Iron Wall',
  ph_stapler: 'The Mad Dog of Binding', ph_desk: 'Emperor of Desk Work', ph_toolchest: 'The Giant with Foreign Objects',
  ph_stove: 'The Scorching Hotplate Fiend', ph_patio: 'The Backyard Tag Team', ph_toolbox: 'The Blue-Collar Brawler',
  ph_vice: 'The Submission Demon', ph_register: 'The Ka-Ching Miser', ph_lighter: 'The Little Firestarter',
  ph_microscope: 'The Thousandfold Stare', ph_binoculars: 'The Twin-Eyed Sniper', ph_wrench: 'Master of the Joint Lock',
  ph_pliers: 'The Biter', ph_tgpliers: 'The All-Purpose Jaw', sf_ender3: 'Climbing Up Layer by Layer',
  sf_form3: 'Child of the Ultraviolet', sf_scissors: 'The Scissor-Hold Slasher', sf_turntable: 'DJ of the Spinning Hell',
};
const nickOf = (e) => (JA ? e.nick : NICK_EN[e.machine] ?? '');
const T = JA ? {
  tagline: 'アクセル全開！アクセルないけど!!!', start: '機体を選ぶ', sound: '♪ このゲームは音が出ます',
  confirm: '決定', stats: (e) => `最高速 ${e.speed.toFixed(2)} m/s　体長 ${e.body_length.toFixed(2)} m　関節 ${e.joints}`,
  pick: (n) => `出走させる機体を選べ（最大${n}台）`, spec: ['最高速（学習）', '体長', '重さ', '関節'],
  machine: '機体', addRemove: '出走に入れる・外す', startRace: '観戦スタート', clearAll: '全部外す', course: 'コース', back: '戻る',
  courses: { circuit: 'サーキット', oval: 'オーバル', straight: 'ストレート' }, skip: 'スキップ', lastLap: 'ラスト 1 周',
  free: 'WASD  移動     矢印 / 右ドラッグ  見回す     E Q  上下     Shift  速く\nSpace  フォーカスカメラ     B  メニュー',
  focus: '← →  機体を切り替え     Space  フリーカメラ\nA D, R F  回り込み     W S  ズーム     V  リセット     B  メニュー',
  winner: (d) => `WINNER   ${d.name}   ${d.name_ja}`, results: 'リザルト', best: 'ベストラップ', dnf: (n) => `DNF（${n} 周）`, again: 'もう一度', menu: 'メニューへ',
} : {
  tagline: 'FULL THROTTLE! (THERE IS NO THROTTLE)', start: 'Choose your machines', sound: '♪ This game plays sound',
  confirm: 'Confirm', stats: (e) => `Top speed ${e.speed.toFixed(2)} m/s　Length ${e.body_length.toFixed(2)} m　Joints ${e.joints}`,
  pick: (n) => `Pick the machines to race (up to ${n})`, spec: ['Top speed (trained)', 'Length', 'Weight', 'Joints'],
  machine: 'Machine', addRemove: 'Entry', startRace: 'Start', clearAll: 'Clear', course: 'Course', back: 'Back',
  courses: { circuit: 'Circuit', oval: 'Oval', straight: 'Straight' }, skip: 'Skip', lastLap: 'Last lap',
  free: 'WASD  Move     Arrows / Right Drag  Look     E Q  Up, Down     Shift  Fast\nSpace  Focus Camera     B  Menu',
  focus: '← →  Switch Machine     Space  Free Camera\nA D, R F  Orbit     W S  Zoom     V  Reset     B  Menu',
  winner: (d) => `WINNER   ${d.name}`, results: 'RESULTS', best: 'Best lap', dnf: (n) => `DNF (${n} ${n === 1 ? 'lap' : 'laps'})`, again: 'Again', menu: 'Menu',
};
addEventListener('error', (e) => { err.textContent = String(e.message || e); });
addEventListener('unhandledrejection', (e) => { err.textContent = String(e.reason?.stack || e.reason); });

// -- renderer ---------------------------------------------------------------------------
const renderer = new THREE.WebGLRenderer({ canvas: $('view'), antialias: true });
// Resolution: the screen's own, up to about 2560 x 1440 drawn pixels; it steps down by itself
// when the frame rate stays low (see frame()), so slower graphics cards keep the game smooth.
let pixelRatio = Math.min(devicePixelRatio, 2);
renderer.shadowMap.enabled = true;
renderer.toneMapping = THREE.ACESFilmicToneMapping;
const camera = new THREE.PerspectiveCamera(40, 1, 0.01, 2000);
const env = new THREE.PMREMGenerator(renderer).fromScene(new RoomEnvironment(), 0.04).texture; // metal needs something to reflect
const stage = new THREE.Scene(), raceScene = new THREE.Scene();
for (const s of [stage, raceScene]) { s.environment = env; }
stage.environmentIntensity = 0.3; raceScene.environmentIntensity = 0.4;
// The composer draws the scene into its own target, where the canvas's antialiasing does not
// reach: without samples of its own every edge crawls as the camera moves.
const composer = new EffectComposer(renderer, new THREE.WebGLRenderTarget(1, 1, { type: THREE.HalfFloatType, samples: 4 }));
const renderPass = new RenderPass(stage, camera);
const bloom = new UnrealBloomPass(new THREE.Vector2(1, 1), 0.35, 0.6, 2.0); // only what glows: lit white paint stays under the threshold
// The lens, in one pass over the bloomed frame (the desktop's post process): colour fringing
// towards the corners (SceneFringeIntensity 0.6), and at the circuit film grain (0.12) and
// lens flare (0.5): ghosts of the floodlights mirrored through the middle of the frame, read
// from the bloom's own blurred bright image, so only what is over its threshold flares.
const lens = new ShaderPass({
  uniforms: { tDiffuse: { value: null }, tBright: { value: null }, fringe: { value: 0.6 }, grain: { value: 0 }, flare: { value: 0 }, time: { value: 0 } },
  vertexShader: 'varying vec2 vUv; void main() { vUv = uv; gl_Position = projectionMatrix * modelViewMatrix * vec4(position, 1.0); }',
  fragmentShader: `
    uniform sampler2D tDiffuse; uniform sampler2D tBright; uniform float fringe, grain, flare, time; varying vec2 vUv;
    vec3 ghost(vec2 d, float s, vec3 tint) {
      vec2 u = 0.5 - d * s;
      float w = smoothstep(0.62, 0.15, length(u - 0.5));
      return texture2D(tBright, u).rgb * tint * w;
    }
    void main() {
      vec2 d = vUv - 0.5;
      vec2 off = d * dot(d, d) * 0.028 * fringe;
      vec3 c = vec3(texture2D(tDiffuse, vUv + off).r, texture2D(tDiffuse, vUv).g, texture2D(tDiffuse, vUv - off).b);
      if (flare > 0.0) {
        vec3 f = ghost(d, 0.55, vec3(1.0, 0.75, 0.5)) + ghost(d, 1.25, vec3(0.5, 0.7, 1.0)) * 0.6 + ghost(d, -0.45, vec3(0.7, 1.0, 0.8)) * 0.5;
        c += f * flare * 1.4;
      }
      if (grain > 0.0) {
        float n = fract(sin(dot(gl_FragCoord.xy + fract(time) * 61.7, vec2(12.9898, 78.233))) * 43758.5453);
        c *= 1.0 + (n - 0.5) * grain * 0.6; // fine and faint: stronger, it reads as the picture flickering
      }
      gl_FragColor = vec4(c, 1.0);
    }`,
});
lens.uniforms.tBright.value = bloom.renderTargetsHorizontal[3].texture; // well blurred: small lamps do not twinkle
composer.addPass(renderPass); composer.addPass(bloom); composer.addPass(lens); composer.addPass(new OutputPass());
// A page opened in the background (a link from another app, an embed not laid out yet) starts
// with no size, and no resize event is promised when it gets one: frame() checks every frame,
// and nothing is sized to zero (a zero-sized render target draws nothing, the picture stays black).
let sizeW = 0, sizeH = 0;
function resize() {
  const w = innerWidth, h = innerHeight;
  if (!(w > 0 && h > 0)) return;
  sizeW = w; sizeH = h;
  const pr = Math.min(pixelRatio, Math.sqrt(2560 * 1440 / Math.max(1, w * h)));
  renderer.setPixelRatio(pr); composer.setPixelRatio(pr);
  renderer.setSize(w, h, false); composer.setSize(w, h);
  camera.aspect = w / h;
}
addEventListener('resize', resize); resize();
const setFovH = (deg) => { camera.fov = 2 * Math.atan(Math.tan(deg * Math.PI / 360) / camera.aspect) * 180 / Math.PI; camera.updateProjectionMatrix(); };
const tq = new THREE.Quaternion(), tq2 = new THREE.Quaternion();
const Z_UP = new THREE.Quaternion().setFromAxisAngle(new THREE.Vector3(1, 0, 0), -Math.PI / 2);
function disposeTree(o) {
  o.traverse((x) => {
    if (x.userData.shared) return; // a machine's parts: their geometry belongs to the cached glb
    x.geometry?.dispose();
    for (const m of [].concat(x.material || [])) { for (const k of ['map', 'bumpMap']) m[k]?.dispose(); m.dispose(); }
  });
}

// -- data -------------------------------------------------------------------------------
const mujoco = await loadMujoco();
const index = await (await fetch('./public/data/index.json')).json();
index.sort((a, b) => a.body_length - b.body_length || (a.machine < b.machine ? -1 : 1)); // smallest first, as the desktop's ring
await Promise.all([document.fonts.load('40px Dela'), document.fonts.load('40px Mplus')]).catch(() => {});
const texLoader = new THREE.TextureLoader(), gltfLoader = new GLTFLoader();
const defCache = new Map(), glbCache = new Map();
const loadDef = (name) => {
  if (!defCache.has(name)) defCache.set(name, fetch(`./public/data/${name}.json`).then((r) => r.json()));
  return defCache.get(name);
};
const loadGlb = (def) => {
  if (!glbCache.has(def.machine)) glbCache.set(def.machine, gltfLoader.loadAsync(`./${def.glb}`));
  return glbCache.get(def.machine);
};
/** The machine's parts as three.js nodes (one per MuJoCo body), to be posed in a z-up group. */
// A machine's materials as the desktop draws them: its glb reader takes the base colour and
// its texture only. Two things in the files would otherwise show wrongly here:
// - several carry a blue emissive colour with no emissive texture, which tints the whole
//   part blue;
// - clear plastic (KHR_materials_transmission) is drawn by refracting what is behind it, which
//   on the red stage turns it pink, and costs a second pass over the scene.
function plainMaterial(m) {
  if (m.userData.plain) return;
  m.userData.plain = true;
  if (m.emissive) { m.emissive.setRGB(0, 0, 0); m.emissiveMap = null; }
  // - many are fully metal, and a metal shows only what it reflects: on the dark stage, black.
  //   The desktop draws every part as a non-metal of roughness 0.6.
  if ('metalness' in m) { m.metalness = 0; m.roughness = 0.6; m.metalnessMap = null; m.roughnessMap = null; }
  if (m.transmission > 0) { m.transmission = 0; m.thickness = 0; m.transparent = true; m.depthWrite = false; }
  m.needsUpdate = true;
}
async function makeParts(def) {
  const parts = [];
  if (!def.glb) return parts;
  const copy = (await loadGlb(def)).scene.clone(true);
  for (const node of [...copy.children]) {
    const b = def.bodies.indexOf(node.name);
    if (b < 1) continue;
    node.traverse((o) => { o.userData.shared = true; if (o.isMesh) { o.castShadow = true; o.receiveShadow = true; [].concat(o.material).forEach(plainMaterial); } });
    parts.push([b, node]);
  }
  return parts;
}

// -- input ------------------------------------------------------------------------------
const held = new Set(), pressedNow = new Set();
const BROWSER_KEYS = ['Escape', 'Enter', 'NumpadEnter', 'Tab', 'Backspace'], KEY_AS = { KeyB: 'Back', KeyG: 'Start' };
addEventListener('keydown', (e) => {
  unlock();
  if (['Space', 'ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight'].includes(e.code)) e.preventDefault(); // the page must not scroll
  // Esc, Enter, Tab and Backspace do nothing here: the browser has its own uses for them
  // (leaving fullscreen, going back). Space confirms, B goes back, G starts the race.
  if (e.code === 'Tab') e.preventDefault(); // or the focus leaves the game and the keys with it
  if (BROWSER_KEYS.includes(e.code)) return;
  const code = KEY_AS[e.code] ?? e.code;
  if (!e.repeat) pressedNow.add(code);
  held.add(code);
});
addEventListener('keyup', (e) => held.delete(KEY_AS[e.code] ?? e.code));
addEventListener('blur', () => held.clear());
addEventListener('pointerdown', () => { unlock(); window.focus(); }); // embedded in a page (itch.io): the keys go to the frame once it is clicked
// held, or tapped so briefly that it was down and up again within one frame
const keys = (c) => (held.has(c) || pressedNow.has(c) ? 1 : 0), pressed = (c) => pressedNow.has(c);
const press = (code) => pressedNow.add(code); // a clicked legend counts as its key
let dragging = false;
$('view').addEventListener('contextmenu', (e) => e.preventDefault());
$('view').addEventListener('pointerdown', (e) => { if (e.button === 2) dragging = true; });
addEventListener('pointerup', () => { dragging = false; });
addEventListener('pointermove', (e) => { if (dragging && watch) watch.mouseLook(e.movementX, e.movementY); });

function legend(el, items) { // items: [keys label, text, key code to press on click]
  el.innerHTML = '';
  for (const [k, text, code] of items) {
    const d = document.createElement('div');
    d.className = 'k' + (code ? ' click' : '');
    d.innerHTML = `<b>${k}</b><span>${text}</span>`;
    if (code) d.addEventListener('click', () => press(code));
    el.appendChild(d);
  }
}
let screen = 'loadscr';
function show(name) {
  screen = name;
  for (const s of document.querySelectorAll('#ui > section')) s.hidden = s.id !== name;
}

// -- showroom (title and entry select) ----------------------------------------------------
// As the desktop's WgpShowroom.cpp, in metres: every machine on its own dark pedestal with a
// glowing rim, round a ring that turns to bring the one in focus to the front; a glossy black
// floor, a dashed ring of red light inside the pedestals, a skyline of black and red slanted
// slabs; a white spot from above and a red light behind the focused machine; the camera
// outside the ring, as far out as frames the machine left of the spec card and above the plate.
stage.background = new THREE.Color(0.004, 0.001, 0.0015);
stage.fog = new THREE.FogExp2(new THREE.Color(0.02, 0.004, 0.006), 0.03);
stage.environmentIntensity = 0.1;
const SHOW_FOV = 40, SPIN_DEG_S = 24, POP_S = 0.45, FILL_X = 0.42, FILL_Y = 0.40;
const RAD = Math.PI / 180, clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
const unwind = (a) => a - 2 * Math.PI * Math.round(a / (2 * Math.PI));
const glowColor = (c, k) => new THREE.Color(c[0] * k, c[1] * k, c[2] * k);
const SHOW_RED = [1, 0.02, 0.03];
/** Camera distance (m) and elevation (degrees down) that frame a machine of this size. */
function frameFor(rxy, height, aspect) {
  const flat = clamp(1 - height / Math.max(2 * rxy, 1e-3), 0, 1); // flat machines are seen from higher up
  const elev = 14 + 22 * flat, e = elev * RAD, tanH = Math.tan(SHOW_FOV / 2 * RAD), tanV = tanH / aspect;
  // turning, it sweeps a cylinder of radius rxy: its half width on screen; side and top give its half height
  const halfV = 0.5 * (height * Math.cos(e) + 2 * rxy * Math.sin(e));
  return { dist: Math.max(Math.max(rxy / (FILL_X * tanH), halfV / (FILL_Y * tanV)) + rxy, 0.30), elev };
}
const pedTop = (pedR) => clamp(0.45 * pedR + 0.06, 0.08, 0.26);
const easeOutBack = (t) => { t = clamp(t, 0, 1); const c = 1.7, u = t - 1; return 1 + (c + 1) * u * u * u + c * u * u; };
const slots = [];
let ringR = 3.2;
const stageSpot = new THREE.SpotLight(new THREE.Color(1, 0.95, 0.88), 1, 0, 0.5, 0.45, 2);
stageSpot.castShadow = true; stageSpot.shadow.mapSize.set(1024, 1024); stageSpot.shadow.bias = -0.0005;
const stageBack = new THREE.PointLight(new THREE.Color(...SHOW_RED), 1, 0, 2);
stage.add(stageSpot, stageSpot.target, stageBack, new THREE.HemisphereLight(0xffffff, 0x200408, 0.03));
{
  const unit = new THREE.CylinderGeometry(1, 1, 1, 64);
  const pedMat = new THREE.MeshStandardMaterial({ color: new THREE.Color(0.012, 0.012, 0.014), roughness: 0.55, envMapIntensity: 0.3 });
  const haloTex = (() => {
    const cv = document.createElement('canvas'); cv.width = cv.height = 128;
    const g = cv.getContext('2d'), r = g.createRadialGradient(64, 64, 0, 64, 64, 64);
    r.addColorStop(0, 'rgba(255,255,255,1)'); r.addColorStop(0.5, 'rgba(255,255,255,1)'); r.addColorStop(0.62, 'rgba(255,255,255,0.4)'); r.addColorStop(0.8, 'rgba(255,255,255,0.12)'); r.addColorStop(1, 'rgba(255,255,255,0)');
    g.fillStyle = r; g.fillRect(0, 0, 128, 128);
    return new THREE.CanvasTexture(cv);
  })();
  // The rim's light in the air round it (the desktop's bloom): a sleeve of glow standing on the
  // rim, bright at the floor and gone a little way up. Seen through it, the pedestal's side
  // picks the colour up as the glossy one there does.
  const riseTex = (() => {
    const cv = document.createElement('canvas'); cv.width = 4; cv.height = 64;
    const g = cv.getContext('2d'), r = g.createLinearGradient(0, 64, 0, 0);
    r.addColorStop(0, 'rgba(255,255,255,1)'); r.addColorStop(0.25, 'rgba(255,255,255,0.4)'); r.addColorStop(0.6, 'rgba(255,255,255,0.1)'); r.addColorStop(1, 'rgba(255,255,255,0)');
    g.fillStyle = r; g.fillRect(0, 0, 4, 64);
    return new THREE.CanvasTexture(cv);
  })();
  const sleeve = new THREE.CylinderGeometry(1, 1, 1, 48, 1, true); sleeve.translate(0, 0.5, 0);
  for (const e of index) {
    // Until its model is in, its size is guessed from its length; loadSlot() measures it at rest.
    const s = { e, rxy: Math.max(0.55 * e.body_length, 0.02), height: Math.max(0.6 * e.body_length, 0.01), spin: 0, state: 0, shownAt: -1, theta: 0 };
    s.pedR = Math.max(1.12 * s.rxy + 0.04, 0.10);
    s.group = new THREE.Group();
    s.rimMat = new THREE.MeshBasicMaterial({ color: 0x000000 });
    s.rim = new THREE.Mesh(unit, s.rimMat);
    s.haloMat = new THREE.MeshBasicMaterial({ map: haloTex, color: 0x000000, transparent: true, blending: THREE.AdditiveBlending, depthWrite: false, fog: false });
    s.halo = new THREE.Mesh(new THREE.PlaneGeometry(2, 2), s.haloMat); // the rim's light on the glossy floor
    s.halo.rotation.x = -Math.PI / 2; s.halo.position.y = 0.033; // just over the rim's top: it brightens the rim as well
    s.riseMat = new THREE.MeshBasicMaterial({ map: riseTex, color: 0x000000, transparent: true, blending: THREE.AdditiveBlending, depthWrite: false, side: THREE.DoubleSide, fog: false });
    s.rise = new THREE.Mesh(sleeve, s.riseMat); s.rise.renderOrder = 3;
    s.ped = new THREE.Mesh(unit, pedMat);
    s.ped.receiveShadow = true;
    s.table = new THREE.Group();
    s.zup = new THREE.Group(); s.zup.quaternion.copy(Z_UP); s.table.add(s.zup);
    s.group.add(s.halo, s.rim, s.ped, s.table, s.rise);
    stage.add(s.group);
    slots.push(s);
  }
}
function sizeSlot(s) { // pedestal (sized to its machine) and its glowing rim
  const top = pedTop(s.pedR);
  s.rim.scale.set(1.15 * s.pedR, 0.03, 1.15 * s.pedR); s.rim.position.y = 0.015;
  s.halo.scale.setScalar(2.3 * s.pedR); // the texture is full out to half its width: the rim's 1.15
  s.rise.scale.set(1.16 * s.pedR, 0.5 * s.pedR, 1.16 * s.pedR);
  s.ped.scale.set(s.pedR, top, s.pedR); s.ped.position.y = top / 2;
  s.table.position.y = top;
}
let maxPedR = 0, maxCam = 0;
{
  // Pedestals round the ring, each arc as wide as its pedestal plus a gap that grows with the
  // bigger neighbour, so a small machine is not framed against a huge one next door.
  const n = slots.length, arc = [];
  let total = 0;
  for (let k = 0; k < n; k++) {
    const next = slots[(k + 1) % n].pedR, gap = 0.30 + 0.6 * Math.max(slots[k].pedR, next);
    arc.push(slots[k].pedR + gap + next); total += arc[k];
  }
  ringR = Math.max(total / (2 * Math.PI), 3.2);
  const scale = 2 * Math.PI * ringR / Math.max(total, 1e-3);
  let at = 0;
  slots.forEach((s, k) => { s.theta = at * scale / ringR; at += arc[k]; sizeSlot(s); maxPedR = Math.max(maxPedR, s.pedR); maxCam = Math.max(maxCam, frameFor(s.rxy, s.height, 16 / 9).dist); });
  // (matt here: without real reflections a glossy floor only shows the spot as a grey sheen)
  const floor = new THREE.Mesh(new THREE.CircleGeometry(ringR + maxCam + 4, 96), new THREE.MeshStandardMaterial({ color: new THREE.Color(0.006, 0.006, 0.007), roughness: 1, envMapIntensity: 0 }));
  floor.rotation.x = -Math.PI / 2; floor.position.y = -0.01; floor.receiveShadow = true;
  stage.add(floor);
  const o = new THREE.Object3D(), box = new THREE.BoxGeometry(1, 1, 1);
  // a ring of red light inside the pedestals
  const innerR = Math.max(ringR - maxPedR - 0.6, 0.4 * ringR);
  // (x6 on the desktop, where bloom spreads it as red light. Tone mapped here, that much red
  // comes out a pale salmon: the dashes are kept a red the screen can show, and the glow round
  // them is drawn, a soft red band on the floor.)
  const dashes = new THREE.InstancedMesh(box, new THREE.MeshBasicMaterial({ color: glowColor(SHOW_RED, 1.3) }), 96);
  const dashGlow = new THREE.Mesh(new THREE.RingGeometry(Math.max(innerR - 0.7, 0.01), innerR + 0.7, 128, 1), new THREE.ShaderMaterial({
    uniforms: { R: { value: innerR }, color: { value: glowColor(SHOW_RED, 0.5) } },
    vertexShader: 'varying vec2 p; void main() { p = position.xy; gl_Position = projectionMatrix * modelViewMatrix * vec4(position, 1.0); }',
    fragmentShader: 'uniform float R; uniform vec3 color; varying vec2 p; void main() { float d = (length(p) - R) / 0.7; float a = exp(-d * d * 9.0) + 0.35 * exp(-d * d * 2.5); gl_FragColor = vec4(color * a * (1.0 - smoothstep(0.8, 1.0, abs(d))), 1.0); }',
    transparent: true, blending: THREE.AdditiveBlending, depthWrite: false, fog: false,
  }));
  dashGlow.rotation.x = -Math.PI / 2; dashGlow.position.y = 0.003; stage.add(dashGlow);
  for (let k = 0; k < 96; k++) {
    const a = 2 * Math.PI * k / 96;
    o.position.set(innerR * Math.cos(a), 0.005, innerR * Math.sin(a)); o.rotation.set(0, -(a + Math.PI / 2), 0); o.scale.set(2 * Math.PI * innerR / 96 * 0.62, 0.01, 0.06);
    o.updateMatrix(); dashes.setMatrixAt(k, o.matrix);
  }
  // a skyline of black and red slanted slabs all around, beyond where the camera goes
  let seed = 7;
  const rnd = (lo, hi) => { seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0; return lo + (hi - lo) * seed / 4294967296; };
  const reds = new THREE.InstancedMesh(box, new THREE.MeshBasicMaterial({ color: glowColor(SHOW_RED, 1.2) }), 22);
  const blacks = new THREE.InstancedMesh(box, new THREE.MeshStandardMaterial({ color: new THREE.Color(0.01, 0.01, 0.01), roughness: 0.4 }), 42);
  let nr = 0, nb = 0;
  const big = Math.max(1, maxCam / 9);
  for (let k = 0; k < 64; k++) {
    const a = 2 * Math.PI * (k + rnd(-0.3, 0.3)) / 64, rr = ringR + maxCam + 3 + rnd(0, 6), h = rnd(3, 14) * big, w = rnd(0.8, 2.6) * big;
    o.position.set(rr * Math.cos(a), h / 2 - 0.4, rr * Math.sin(a)); o.rotation.set(0, Math.PI / 2 - a, rnd(-14, 14) * RAD, 'YXZ'); o.scale.set(w, h, 0.3);
    o.updateMatrix();
    if (k % 3 === 0) reds.setMatrixAt(nr++, o.matrix); else blacks.setMatrixAt(nb++, o.matrix);
  }
  reds.count = nr; blacks.count = nb;
  for (const m of [dashes, reds, blacks]) { m.frustumCulled = false; stage.add(m); }
}
async function loadSlot(s) { // the machine at rest on its pedestal, measured as it stands
  if (s.state) return;
  s.state = 1;
  const def = await loadDef(s.e.machine);
  const parts = await makeParts(def);
  const m = new Machine(mujoco, def);
  m.place(0, 0, 0); // the way it runs = +x
  for (let i = 0; i < 75; i++) m.scriptedStep(null); // lands and settles (1.5 s)
  const bb = bounds(m), xp = m.data.xpos, xq = m.data.xquat;
  const px = bb ? bb.c[0] : 0, py = bb ? bb.c[1] : 0; // it turns about the middle of its box
  if (bb) {
    s.rxy = Math.max(0.5 * Math.hypot(bb.hi[0] - bb.lo[0], bb.hi[1] - bb.lo[1]), 0.02);
    s.height = Math.max(bb.hi[2] - bb.lo[2], 0.01);
    s.pedR = Math.max(1.12 * s.rxy + 0.04, 0.10);
    sizeSlot(s);
  }
  for (const [b, node] of parts) {
    node.position.set(xp[3 * b] - px, xp[3 * b + 1] - py, xp[3 * b + 2]);
    node.quaternion.set(xq[4 * b + 1], xq[4 * b + 2], xq[4 * b + 3], xq[4 * b]);
    s.zup.add(node);
  }
  m.dispose();
  s.def = def; s.parts = parts; s.pivot = [px, py];
  s.table.scale.setScalar(0.01);
  s.shownAt = performance.now() / 1000; // grows in
  s.state = 2;
}
// Entered: the machine flexes its joints on its pedestal for a moment (the desktop's Emote()),
// stepped here by a simulation of its own that lasts as long as the dance and its settling.
const EMOTE_S = 1.8, STEP_S = 0.02;
function emote(s) {
  if (s.state !== 2 || !s.def) return;
  endEmote(s);
  const m = new Machine(mujoco, s.def);
  m.place(0, 0, 0);
  for (let i = 0; i < 75; i++) m.scriptedStep(null);
  s.em = { m, t: 0, acc: 0 };
}
function endEmote(s) { if (s.em) { s.em.m.dispose(); s.em = null; } }
function emoteFrame(dt) {
  for (const s of slots) {
    const E = s.em;
    if (!E) continue;
    E.acc = Math.min(E.acc + dt, 0.1);
    while (E.acc >= STEP_S) { E.acc -= STEP_S; E.m.scriptedStep(E.t < EMOTE_S ? E.t : null); E.t += STEP_S; }
    const xp = E.m.data.xpos, xq = E.m.data.xquat;
    for (const [b, node] of s.parts) {
      node.position.set(xp[3 * b] - s.pivot[0], xp[3 * b + 1] - s.pivot[1], xp[3 * b + 2]);
      node.quaternion.set(xq[4 * b + 1], xq[4 * b + 2], xq[4 * b + 3], xq[4 * b]);
    }
    if (E.t > EMOTE_S + 1.0) endEmote(s); // back at rest
  }
}
let focus = 0, course = 'circuit', featured = 0;
const picked = []; // machine names in the order they were entered
const stageCam = { init: false, target: new THREE.Vector3(), dist: 1, elev: 20, ring: 0, ringTo: 0, clock: 0 };
function loadAround(i) { // the one in focus first, then its neighbours outwards, one at a time
  const order = [];
  for (let d = 0; d <= index.length / 2; d++) { order.push((i + d) % index.length); order.push((i - d + index.length) % index.length); }
  const mine = ++loadAround.id;
  (async () => { for (const k of order) { if (mine !== loadAround.id) return; await loadSlot(slots[k]).catch((e) => { err.textContent = `${slots[k].e.machine}: ${e}`; }); } })();
}
loadAround.id = 0;
const sv = { out: new THREE.Vector3(), from: new THREE.Vector3(), f: new THREE.Vector3(), right: new THREE.Vector3(), up: new THREE.Vector3(), aim: new THREE.Vector3(), want: new THREE.Vector3() };
function stageFrame(dt, title) {
  const n = slots.length, fi = title ? featured : focus, F = slots[fi], C = stageCam, now = performance.now() / 1000;
  C.clock += dt;
  // the ring turns the short way to bring the focused pedestal to the front
  const cur = ((C.ringTo % n) + n) % n;
  let d = fi - cur; if (d > n / 2) d -= n; else if (d < -n / 2) d += n;
  C.ringTo += d;
  C.ring = C.init ? C.ring + (C.ringTo - C.ring) * (1 - Math.exp(-9 * dt)) : C.ringTo;
  const at = (i) => { const w = Math.floor(i / n); return slots[i - w * n].theta + 2 * Math.PI * w; };
  const fl = Math.floor(C.ring), phi = at(fl) + (at(fl + 1) - at(fl)) * (C.ring - fl);
  slots.forEach((s, k) => {
    const rel = unwind(s.theta - phi);
    s.group.position.set(ringR * Math.cos(rel), 0, -ringR * Math.sin(rel)); // the next ones come in from the right
    if (k === fi) s.spin += SPIN_DEG_S * dt; // turns about its vertical axis while focused
    else s.spin = (s.spin - 360 * Math.round(s.spin / 360)) * Math.exp(-3 * dt); // the others ease back the short way
    s.table.rotation.y = -(-rel / RAD + 35 + s.spin) * RAD;
    const on = picked.includes(s.e.machine), pulse = s.state === 2 ? 1 : 0.5 + 0.5 * Math.sin(now * 6 + k);
    const col = on ? SHOW_RED : k === fi ? [1, 1, 1] : [0.25, 0.25, 0.25], str = (on ? 1.6 : k === fi ? 1.8 : 0.4) * pulse; // (picked: 10 on the desktop; here that tone-maps to white, not red) // (focus: 3 on the desktop; here kept under the bloom threshold, which spreads wider)
    s.rimMat.color.setRGB(col[0] * str, col[1] * str, col[2] * str);
    const hs = (on ? 1.0 : k === fi ? 0.3 : 0.02) * pulse; // the glow on and round the rim
    s.haloMat.color.setRGB(col[0] * hs, col[1] * hs, col[2] * hs);
    s.riseMat.color.setRGB(col[0] * hs * 0.7, col[1] * hs * 0.7, col[2] * hs * 0.7);
    if (s.shownAt >= 0) {
      const t = (now - s.shownAt) / POP_S;
      s.table.scale.setScalar(t >= 1 ? 1 : Math.max(0.01, easeOutBack(t)));
      if (t >= 1) s.shownAt = -1;
    }
  });
  // Camera: outside the ring in front of the focused pedestal, drifting a little; glides from
  // one machine's framing to the next.
  const aspect = camera.aspect, want = frameFor(F.rxy, F.height, aspect);
  if (title) want.dist /= 0.8;
  sv.want.set(ringR, pedTop(F.pedR) + 0.5 * F.height, 0);
  const k = C.init ? 1 - Math.exp(-5 * dt) : 1;
  C.target.lerp(sv.want, k);
  C.dist = Math.exp(Math.log(C.dist) + (Math.log(want.dist) - Math.log(C.dist)) * k);
  C.elev += (want.elev - C.elev) * k;
  C.init = true;
  // it pushes in on a machine doing its dance (just entered)
  C.push = (C.push || 0) + ((F.em && F.em.t < EMOTE_S ? 1 : 0) - (C.push || 0)) * (1 - Math.exp(-4 * dt));
  const dist = C.dist * (1 - 0.18 * C.push);
  const e = (C.elev - 4 * C.push + 1.5 * Math.sin(C.clock * 0.5)) * RAD, az = (-8 + 3 * Math.sin(C.clock * 0.35)) * RAD;
  sv.out.set(C.target.x, 0, C.target.z).normalize();
  const side = [-sv.out.z, sv.out.x]; // (x, z)
  sv.from.set(C.target.x + (sv.out.x * Math.cos(az) + side[0] * Math.sin(az)) * dist * Math.cos(e), C.target.y + dist * Math.sin(e), C.target.z + (sv.out.z * Math.cos(az) + side[1] * Math.sin(az)) * dist * Math.cos(e));
  // aimed off the machine, so it sits left of the spec card and above the name plate
  const sx = title ? 0.72 : 0.45, sy = title ? 0.45 : 0.40;
  sv.f.subVectors(C.target, sv.from).normalize();
  sv.right.crossVectors(sv.f, camera.up).normalize(); sv.up.crossVectors(sv.right, sv.f);
  const halfW = dist * Math.tan(SHOW_FOV / 2 * RAD), halfV = halfW / aspect;
  sv.aim.copy(C.target).addScaledVector(sv.right, (0.5 - sx) * 2 * halfW).addScaledVector(sv.up, -(0.5 - sy) * 2 * halfV);
  camera.position.copy(sv.from); camera.lookAt(sv.aim);
  camera.near = Math.max(0.01, 0.02 * dist); camera.far = 600;
  setFovH(SHOW_FOV);
  // the spot from above, a little in front; the red light behind: sized with the framing
  const spotH = Math.max(1.2, 1.1 * C.dist), spotD = Math.hypot(0.25 * spotH, spotH);
  stageSpot.position.copy(C.target).addScaledVector(sv.out, 0.25 * spotH).setY(C.target.y + spotH);
  stageSpot.target.position.copy(C.target);
  stageSpot.angle = clamp(Math.atan(0.42 * C.dist / spotD) / RAD, 6, 40) * RAD;
  stageSpot.intensity = 2.2 * spotD * spotD; stageSpot.distance = 2.5 * spotD;
  stageSpot.shadow.camera.near = 0.2 * spotD; stageSpot.shadow.camera.far = 2.5 * spotD;
  const backD = 0.6 * C.dist;
  stageBack.position.copy(C.target).addScaledVector(sv.out, -backD).setY(C.target.y + 0.35 * C.dist);
  stageBack.intensity = 2.5 * backD * backD; stageBack.distance = 3.5 * backD;
  stage.fog.density = 0.25 / (ringR + maxCam + 9); // the far slabs dim, not gone
}

// -- the title's attract run ------------------------------------------------------------------
// As on the desktop (WgpRace.cpp BuildDemoStage and the demo camera): the featured machine laps
// the circuit on its own on a glossy black floor between red dashes of light, black and red
// slabs standing about in a dark red haze, a white spot above it and a red light behind
// travelling along; a low three-quarter camera from in front swings slowly from side to side
// and keeps the machine right of centre (the menu is on the left).
const demoScene = new THREE.Scene();
demoScene.environment = env; demoScene.environmentIntensity = 0.18;
demoScene.background = new THREE.Color(0x030101);
let demo = null, demoId = 0;
function poseParts(R, partsList, alpha) { // machines, drawn between their last two steps
  R.racers.forEach((r, i) => {
    for (const [b, node] of partsList[i]) {
      const p = 3 * b, o = 4 * b;
      node.position.set(r.prevPos[p] + (r.curPos[p] - r.prevPos[p]) * alpha, r.prevPos[p + 1] + (r.curPos[p + 1] - r.prevPos[p + 1]) * alpha, r.prevPos[p + 2] + (r.curPos[p + 2] - r.prevPos[p + 2]) * alpha);
      tq.set(r.prevQuat[o + 1], r.prevQuat[o + 2], r.prevQuat[o + 3], r.prevQuat[o]);
      tq2.set(r.curQuat[o + 1], r.curQuat[o + 2], r.curQuat[o + 3], r.curQuat[o]);
      node.quaternion.copy(tq.slerp(tq2, alpha));
    }
  });
}
function endDemo() {
  demoId++;
  if (!demo) return;
  demo.race.dispose();
  for (const o of [...demoScene.children]) { demoScene.remove(o); disposeTree(o); }
  demo = null;
}
async function startDemo(e) {
  endDemo();
  const id = demoId;
  const def = await loadDef(e.machine), parts = await makeParts(def);
  if (id !== demoId || screen !== 'title') return;
  const R = new Race(mujoco, [def], 'circuit', { demo: true }), c = R.course, W = c.halfWidth;
  const P = (xy, z = 0) => new THREE.Vector3(xy[0], z, -xy[1]);
  const red = [0.86, 0.02, 0.04];
  const floor = new THREE.Mesh(new THREE.PlaneGeometry(2 * (c.extent()[0] + 30 * W), 2 * (c.extent()[1] + 30 * W)), new THREE.MeshStandardMaterial({ color: new THREE.Color(0.006, 0.006, 0.007), roughness: 0.5, envMapIntensity: 0 })); // glossy (0.12 on the desktop, which here burns the spot's reflection out)
  floor.rotation.x = -Math.PI / 2; floor.receiveShadow = true;
  // red dashes of light either side of the line the machine runs
  const gpos = [], guv = [], gidx = [], gw = 0.45 * W;
  const pos = [], idx = [], dash = 0.6 * W, gap = 0.4 * W, half = 0.03 * W, z = 0.002 * W;
  for (let s = 0; s < c.length; s += dash + gap) for (const side of [-1, 1]) for (let i = 0; i < 3; i++) {
    const a = s + dash * i / 3, b = s + dash * (i + 1) / 3, ta = c.tangent(a), tb = c.tangent(b), na = [-ta[1], ta[0]], nb = [-tb[1], tb[0]];
    const ca = c.point(a), cb = c.point(b), k = side * 1.3 * W, base = pos.length / 3;
    for (const [q0, n, o] of [[ca, na, k - half], [cb, nb, k - half], [cb, nb, k + half], [ca, na, k + half]]) pos.push(q0[0] + n[0] * o, z, -(q0[1] + n[1] * o));
    idx.push(base, base + 1, base + 2, base, base + 2, base + 3);
    // and their glow on the floor (the desktop's bloom): a soft band under each run of dashes
    const gb = gpos.length / 3, ua = a / (dash + gap), ub = b / (dash + gap);
    for (const [q0, n, o, u, v] of [[ca, na, k - gw, ua, -1], [cb, nb, k - gw, ub, -1], [cb, nb, k + gw, ub, 1], [ca, na, k + gw, ua, 1]]) { gpos.push(q0[0] + n[0] * o, 0.5 * z, -(q0[1] + n[1] * o)); guv.push(u, v); }
    gidx.push(gb, gb + 1, gb + 2, gb, gb + 2, gb + 3);
  }
  const gg = new THREE.BufferGeometry();
  gg.setAttribute('position', new THREE.Float32BufferAttribute(gpos, 3)); gg.setAttribute('uv', new THREE.Float32BufferAttribute(guv, 2)); gg.setIndex(gidx);
  const dashGlow = new THREE.Mesh(gg, new THREE.ShaderMaterial({
    uniforms: { color: { value: new THREE.Color(red[0] * 0.55, red[1] * 0.55, red[2] * 0.55) } },
    vertexShader: 'varying vec2 vUv; varying float vD; void main() { vUv = uv; vec4 mv = modelViewMatrix * vec4(position, 1.0); vD = -mv.z; gl_Position = projectionMatrix * mv; }',
    fragmentShader: 'uniform vec3 color; varying vec2 vUv; varying float vD; void main() { float v = vUv.y; float a = exp(-v * v * 40.0) + 0.4 * exp(-v * v * 5.0); a *= 1.0 - smoothstep(0.75, 1.0, abs(v)); gl_FragColor = vec4(color * a * exp(-vD * ' + (0.03 / (W / 1.2)).toFixed(5) + '), 1.0); }',
    transparent: true, blending: THREE.AdditiveBlending, depthWrite: false, side: THREE.DoubleSide, polygonOffset: true, polygonOffsetFactor: -1, polygonOffsetUnits: -8,
  }));
  const dg = new THREE.BufferGeometry();
  dg.setAttribute('position', new THREE.Float32BufferAttribute(pos, 3)); dg.setIndex(idx);
  const dashes = new THREE.Mesh(dg, new THREE.MeshBasicMaterial({ color: new THREE.Color(red[0] * 1.3, red[1] * 1.3, red[2] * 1.3), side: THREE.DoubleSide, polygonOffset: true, polygonOffsetFactor: -2, polygonOffsetUnits: -16 }));
  // black and red slanted slabs standing about, clear of the machine's way
  let seed = 7;
  const rnd = (lo, hi) => { seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0; return lo + (hi - lo) * seed / 4294967296; };
  const box = new THREE.BoxGeometry(1, 1, 1), slabs = new THREE.Group();
  const dim = new THREE.MeshBasicMaterial({ color: new THREE.Color(red[0] * 1.2, red[1] * 1.2, red[2] * 1.2) }), black = new THREE.MeshStandardMaterial({ color: new THREE.Color(0.01, 0.01, 0.01), roughness: 0.4 });
  const bx = c.extent()[0] + 14 * W, by = c.extent()[1] + 14 * W;
  for (let t = 0, placed = 0; t < 2000 && placed < 140; t++) {
    const p = [rnd(-bx, bx), rnd(-by, by)];
    if (c.nearest(p).dist < 3 * W) continue;
    const h = rnd(1.5, 7) * W, wd = rnd(0.4, 1.3) * W;
    const m = new THREE.Mesh(box, placed % 3 === 0 ? dim : black);
    m.scale.set(wd, h, 0.15 * W); m.position.copy(P(p, h / 2 - 0.2 * W)); m.rotation.set(rnd(-14, 14) * Math.PI / 180, rnd(0, Math.PI), 0, 'YXZ');
    slabs.add(m); placed++;
  }
  const world = new THREE.Group(); world.quaternion.copy(Z_UP);
  for (const [, node] of parts) world.add(node);
  const spot = new THREE.SpotLight(new THREE.Color(1, 0.95, 0.88), 1, 0, 30 * Math.PI / 180, 0.5, 2);
  spot.castShadow = true; spot.shadow.mapSize.set(1024, 1024); spot.shadow.bias = -0.0005;
  const back = new THREE.PointLight(new THREE.Color(...red), 1, 0, 2);
  demoScene.fog = new THREE.FogExp2(new THREE.Color(0.02, 0.004, 0.006), 0.03 / (W / 1.2));
  // The haze the lights catch (volumetric fog on the desktop): the spot's cone of light from
  // above, and a red glow hanging behind the machine.
  const coneG = new THREE.CylinderGeometry(0, 1, 1, 40, 1, true); coneG.translate(0, -0.5, 0); coneG.rotateX(-Math.PI / 2); // apex at the origin, opening along +z (lookAt)
  const cone = new THREE.Mesh(coneG, new THREE.ShaderMaterial({
    uniforms: { color: { value: new THREE.Color(1, 0.95, 0.88).multiplyScalar(0.022) } },
    vertexShader: 'varying vec3 vN; varying vec3 vV; varying float vT; void main() { vT = position.z; vec4 mv = modelViewMatrix * vec4(position, 1.0); vN = normalMatrix * normal; vV = -mv.xyz; gl_Position = projectionMatrix * mv; }',
    fragmentShader: 'uniform vec3 color; varying vec3 vN; varying vec3 vV; varying float vT; void main() { float f = abs(dot(normalize(vN + vec3(0.0, 1e-5, 0.0)), normalize(vV))); float t = clamp(vT, 0.0, 1.0); gl_FragColor = vec4(color * f * f * smoothstep(0.0, 0.15, t) * (1.0 - smoothstep(0.7, 1.0, t)), 1.0); }',
    transparent: true, blending: THREE.AdditiveBlending, depthWrite: false, side: THREE.DoubleSide,
  }));
  cone.renderOrder = 4;
  const hazeTex = (() => {
    const cv = document.createElement('canvas'); cv.width = cv.height = 128;
    const g = cv.getContext('2d'), r = g.createRadialGradient(64, 64, 0, 64, 64, 64);
    r.addColorStop(0, 'rgba(255,255,255,1)'); r.addColorStop(0.35, 'rgba(255,255,255,0.45)'); r.addColorStop(0.7, 'rgba(255,255,255,0.1)'); r.addColorStop(1, 'rgba(255,255,255,0)');
    g.fillStyle = r; g.fillRect(0, 0, 128, 128);
    return new THREE.CanvasTexture(cv);
  })();
  const haze = new THREE.Sprite(new THREE.SpriteMaterial({ map: hazeTex, color: new THREE.Color(red[0] * 0.1, red[1] * 0.1, red[2] * 0.1), blending: THREE.AdditiveBlending, depthWrite: false, fog: false }));
  haze.renderOrder = 3;
  demoScene.add(floor, dashGlow, dashes, slabs, world, spot, spot.target, back, cone, haze, new THREE.HemisphereLight(0xffffff, 0x200408, 0.06));
  demo = { race: R, parts: [parts], spot, back, cone, haze, time: 0, pos: null, rawPrev: null, vel: [0, 0, 0], dir: null };
}
function demoFrame(dt) {
  const D = demo, R = D.race, r = R.racers[0];
  const alpha = R.tick(dt);
  R.events.length = 0; // no sounds
  poseParts(R, D.parts, alpha);
  D.time += dt;
  // Follow a smoothed position and heading, so the machine's own lurches and wobbles play out
  // in the frame instead of shaking the camera.
  const raw = [r.prevRoot[0] + (r.curRoot[0] - r.prevRoot[0]) * alpha, r.prevRoot[1] + (r.curRoot[1] - r.prevRoot[1]) * alpha, 0.3 * r.bodyLength];
  const kPos = 1 - Math.exp(-1.0 * dt), kVel = 1 - Math.exp(-0.8 * dt), kDir = 1 - Math.exp(-1.2 * dt);
  if (!D.pos || dt <= 0) { D.pos = raw.slice(); D.rawPrev = raw.slice(); }
  else for (let i = 0; i < 3; i++) {
    const v = (raw[i] - D.rawPrev[i]) / dt;
    D.rawPrev[i] = raw[i];
    D.vel[i] += (v - D.vel[i]) * kVel;
    D.pos[i] += D.vel[i] * dt;
    D.pos[i] += (raw[i] - D.pos[i]) * kPos;
  }
  const want = R.course.tangent(r.progress);
  if (!D.dir) D.dir = want.slice();
  else { const x = D.dir[0] + (want[0] - D.dir[0]) * kDir, y = D.dir[1] + (want[1] - D.dir[1]) * kDir, n = Math.hypot(x, y) || 1; D.dir = [x / n, y / n]; }
  const az = Math.atan2(D.dir[1], D.dir[0]) + Math.PI + 38 * Math.PI / 180 * Math.sin(0.16 * D.time); // the camera looks back at the machine
  const el = -11 * Math.PI / 180;
  const look = [Math.cos(el) * Math.cos(az), Math.cos(el) * Math.sin(az), Math.sin(el)], right = [Math.sin(az), -Math.cos(az), 0];
  const dist = 0.65 * 9.0 * r.bodyLength; // the whole machine in frame
  const eye = D.pos.map((v, i) => v - look[i] * dist - right[i] * 0.32 * dist); // kept right of centre
  camera.position.set(eye[0], eye[2], -eye[1]);
  camera.lookAt(eye[0] + look[0], eye[2] + look[2], -(eye[1] + look[1]));
  camera.near = Math.max(0.01, 0.02 * r.bodyLength); camera.far = 2000;
  setFovH(FOV_H);
  // the showroom's lights, carried along: a white spot from above, red behind
  const T3 = (p) => new THREE.Vector3(p[0], p[2], -p[1]);
  const sp = [D.pos[0] + D.dir[0] * 0.3 * dist, D.pos[1] + D.dir[1] * 0.3 * dist, D.pos[2] + 1.1 * dist];
  const sd = Math.hypot(0.3 * dist, 1.1 * dist);
  D.spot.position.copy(T3(sp)); D.spot.target.position.copy(T3(D.pos)); D.spot.intensity = 2.2 * sd * sd; D.spot.distance = 2.5 * sd;
  D.spot.shadow.camera.near = 0.2 * sd; D.spot.shadow.camera.far = 2.5 * sd;
  D.cone.position.copy(D.spot.position); D.cone.lookAt(D.spot.target.position); D.cone.scale.set(Math.tan(24 * RAD) * sd, Math.tan(24 * RAD) * sd, 1.02 * sd);
  const bd = 0.6 * dist;
  D.back.position.copy(T3([D.pos[0] - D.dir[0] * bd, D.pos[1] - D.dir[1] * bd, D.pos[2] + 0.35 * dist])); D.back.intensity = 3.2 * bd * bd; D.back.distance = 3.5 * bd; D.haze.position.copy(D.back.position); D.haze.scale.setScalar(2.0 * dist);
}

// -- title --------------------------------------------------------------------------------
// One button: on to the entry select. (The desktop game's other modes need a pad or a second window.)
{
  const L = [['W', '#000', '#fff', 150, -8, 0], ['E', '#fff', '#000', 118, 7, 22], ['I', 'var(--red)', '#fff', 160, -3, -10], ['R', '#000', 'var(--red)', 128, 10, 14], ['D', '#fff', 'var(--red)', 146, -6, -4]];
  $('logo').innerHTML = L.map(([c, bg, fg, size, rot, dy]) => `<i style="background:${bg};color:${fg};font-size:calc(${size * 0.8} * var(--u));transform:rotate(${rot}deg) translateY(calc(${dy * 0.8} * var(--u)))">${c}</i>`).join('') + '<span class="gp">GP</span>';
  $('menu').innerHTML = `<div class="it on click"><span class="en">START</span><span class="ja">${T.start}</span></div>`;
  q('#menu .it').addEventListener('click', () => press('Space'));
  legend($('tkeys'), [['Space', T.confirm, 'Space']]);
  q('#title .tag span').textContent = T.tagline;
  q('#sound span').textContent = T.sound;
  q('#select .sub span').textContent = T.pick(MAX_RACERS);
  T.spec.forEach((t, i) => { $(`sl${i}`).textContent = t; });
  q('#skip span').textContent = `Space  ${T.skip}`;
  q('#final span').textContent = T.lastLap;
  q('#results h1 span').textContent = T.results;
}
function showTitle() {
  show('title');
  picked.length = 0; slots.forEach(endEmote); // every visit to the title starts a new entry list
  q('#menu .it').classList.remove('decide'); deciding = false;
  playBgm('menu');
  renderPass.scene = stage;
  // a machine that steers well shows off on the title
  const good = ['ph_cabinet', 'sf_ender3', 'ph_binoculars', 'ph_toolchest', 'ph_vice', 'ph_laptop']; // (the microscope and the turntable fall over and tumble here)
  const pool = index.map((e, i) => (good.includes(e.machine) ? i : -1)).filter((i) => i >= 0);
  featured = pool.length ? pool[Math.floor(Math.random() * pool.length)] : 0;
  const e = index[featured];
  q('#feat .name').textContent = e.name; q('#feat .ja span').textContent = e.name_ja; q('#feat .nick span').textContent = nickOf(e);
  q('#feat .st').textContent = T.stats(e);
  stageCam.init = false;
  loadAround(featured);
  startDemo(e).catch((x) => { err.textContent = `${e.machine}: ${x}`; }); // until it is ready the showroom stands in
}
let deciding = false;
function titleFrame() {
  if (pressed('Space') && !deciding) { // START flashes as chosen, then the entry select
    deciding = true;
    playSe('confirm');
    q('#menu .it').classList.add('decide');
    setTimeout(() => { if (deciding && screen === 'title') { deciding = false; endDemo(); focus = document.body.classList.contains("cover") ? index.length - 12 : featured; stageCam.init = false; showSelect(); } }, 420); // (?cover: the twelve biggest are picked from here)
  }
}

// -- entry select -------------------------------------------------------------------------
const COURSES = ['circuit', 'oval', 'straight'];
function selectLegend() {
  legend($('skeys'), [['←', '', 'ArrowLeft'], ['→', T.machine, 'ArrowRight'], ['Space', T.addRemove, 'Space'], ['G', T.startRace, 'Start'], ['R', T.clearAll, 'KeyR'],
    ['C', `${T.course}: ${T.courses[course]}`, 'KeyC'], ['B', T.back, 'Back']]);
}
function stamp(text) {
  const el = $('stamp');
  el.firstChild.textContent = text;
  el.classList.remove('go'); void el.offsetWidth; el.classList.add('go');
}
const maxSpeed = index.reduce((m, e) => Math.max(m, e.speed), 1e-3);
function refreshSelect() {
  const e = index[focus];
  q('#num .a').textContent = String(focus + 1).padStart(2, '0'); q('#num .b').textContent = '/' + String(index.length).padStart(2, '0');
  q('#picked .h').textContent = `ENTRY  ${picked.length} / ${MAX_RACERS}`;
  q('#picked .l').innerHTML = picked.map((n) => `<span>${index.find((x) => x.machine === n).name}</span>`).join(''); // three columns of up to four
  $('sp0').textContent = `${e.speed.toFixed(2)} m/s`; $('sp1').textContent = `${e.body_length.toFixed(2)} m`;
  $('sp2').textContent = `${e.mass.toFixed(2)} kg`; $('sp3').textContent = String(e.joints);
  [e.speed / maxSpeed, e.body_length / 1.6, Math.log(1 + e.mass) / Math.log(61), e.joints / 8].forEach((f, i) => { $(`sb${i}`).style.width = `${(100 * Math.min(1, Math.max(0.02, f))).toFixed(1)}%`; });
  q('#plate .name').textContent = e.name; q('#plate .ja span').textContent = e.name_ja; q('#plate .nick span').textContent = nickOf(e);
}
// The select screen's moves (SWgpMenu::BuildSelectOverlay): on every turn of the ring the
// number pops, the name plate slides in from the left and the spec card from the right.
let selShown = -1, selSince = 0;
function selectAnim() {
  const now = performance.now() / 1000, ease = (t) => 1 - (1 - Math.min(1, Math.max(0, t))) ** 3;
  if (focus !== selShown) { selShown = focus; selSince = now; }
  const t = now - selSince, U = (v) => `calc(${v.toFixed(2)} * var(--u))`;
  q('#num .a').style.transform = `scale(${(1 + 0.35 * (1 - ease(t / 0.25))).toFixed(3)})`;
  $('plate').style.transform = `translateX(${U(-900 * (1 - ease(t / 0.28)))}) rotate(-4deg)`;
  $('spec').style.transform = `translateX(${U(520 * (1 - ease((t - 0.05) / 0.3)))})`;
  const loaded = slots.reduce((a, s) => a + (s.state === 2 ? 1 : 0), 0);
  $('nowload').hidden = loaded === slots.length;
  if (loaded < slots.length) q('#nowload span').textContent = `NOW LOADING${'.'.repeat(Math.floor(now * 3) % 4)}  ${loaded} / ${slots.length}`;
  $('focusload').hidden = slots[focus].state === 2;
  $('focusload').style.transform = `rotate(-8deg) skewX(-14deg) scale(${(1 + 0.06 * Math.sin(now * 8)).toFixed(3)})`;
}
function showSelect() {
  $('stamp').classList.remove('go'); // not the last visit's stamp again
  selShown = -1;
  show('select');
  playBgm('menu');
  renderPass.scene = stage;
  selectLegend(); refreshSelect(); loadAround(focus);
}
let starting = false;
function selectFrame() {
  if (starting) return;
  const n = index.length;
  if (pressed('ArrowRight') || pressed('KeyD')) { focus = (focus + 1) % n; playSe('cursor'); refreshSelect(); loadAround(focus); }
  if (pressed('ArrowLeft') || pressed('KeyA')) { focus = (focus + n - 1) % n; playSe('cursor'); refreshSelect(); loadAround(focus); }
  if (pressed('Space')) {
    const name = index[focus].machine, at = picked.indexOf(name);
    if (at >= 0) { picked.splice(at, 1); stamp('CANCEL'); playSe('cursor'); }
    else if (picked.length >= MAX_RACERS) { stamp('FULL!'); playSe('cursor'); }
    else { picked.push(name); stamp('ENTRY!'); playSe('confirm'); emote(slots[focus]); }
    refreshSelect();
  }
  if (pressed('KeyR') || pressed('Minus')) { picked.length = 0; stamp('CLEAR!'); playSe('cursor'); refreshSelect(); }
  if (pressed('KeyC')) { course = COURSES[(COURSES.indexOf(course) + 1) % COURSES.length]; playSe('cursor'); selectLegend(); }
  if (pressed('Start')) {
    if (!picked.length) { stamp('NO ENTRY'); playSe('cursor'); }
    else { stamp('DECIDED!!'); playSe('confirm'); startRace(picked.slice()); }
  }
  if (pressed('Back')) { playSe('cursor'); showTitle(); }
}

// -- race ---------------------------------------------------------------------------------
let race = null, watch = null, raceParts = [], raceLights = null, introSound = null, lastNames = [];
let finalLapAt = -1, goAt = -1, winner = -1, finishAt = -1, plateKey = -3, plateSince = 0, uiTime = 0, miniPath = null, resAt = 0;
function clearRace() {
  introSound?.end(0.3); introSound = null;
  if (race) race.dispose();
  race = null; watch = null; raceParts = [];
  for (const o of [...raceScene.children]) { raceScene.remove(o); disposeTree(o); }
}
async function startRace(names) {
  starting = true;
  lastNames = names;
  const defs = await Promise.all(names.map(loadDef));
  const parts = await Promise.all(defs.map(makeParts));
  clearRace();
  race = new Race(mujoco, defs, course);
  watch = new WatchCamera(race);
  const track = buildTrack(race, texLoader);
  const scenery = buildScenery(race, track.dims, texLoader);
  raceLights = buildLights(race, track.dims, scenery, raceScene);
  const raceWorld = new THREE.Group(); raceWorld.quaternion.copy(Z_UP);
  for (const p of parts) for (const [, node] of p) raceWorld.add(node);
  raceParts = parts;
  // the floodlights' pools on the ground, between them dimmer and cooler
  const { texture, mx, my } = scenery.pools, { ex, ey } = track.dims;
  texture.repeat.set(ex / mx, ey / my); texture.offset.set(0.5 - ex / (2 * mx), 0.5 - ey / (2 * my));
  const pools = new THREE.Mesh(new THREE.PlaneGeometry(2 * ex, 2 * ey), new THREE.MeshBasicMaterial({ map: texture, blending: THREE.MultiplyBlending, premultipliedAlpha: true, depthWrite: false, toneMapped: false, fog: false, polygonOffset: true, polygonOffsetFactor: -6, polygonOffsetUnits: -48 }));
  pools.rotation.x = -Math.PI / 2; pools.position.y = track.dims.z0 * 8; pools.renderOrder = 2;
  raceScene.add(track.group, scenery.group, raceLights.group, raceWorld, pools);
  // minimap: the course outline, fitted to its panel
  const c = race.course, pts = [];
  for (let i = 0; i <= 240; i++) pts.push(c.point(c.length * i / 240));
  let x0 = Infinity, x1 = -Infinity, y0 = Infinity, y1 = -Infinity;
  for (const p of pts) { x0 = Math.min(x0, p[0]); x1 = Math.max(x1, p[0]); y0 = Math.min(y0, p[1]); y1 = Math.max(y1, p[1]); }
  const sc = Math.min((532 - 110) / Math.max(x1 - x0, 1e-6), (412 - 110) / Math.max(y1 - y0, 1e-6));
  miniPath = { pts, to: (p) => [266 + (p[0] - (x0 + x1) / 2) * sc, 206 - (p[1] - (y0 + y1) / 2) * sc] };
  finalLapAt = -1; goAt = -1; winner = -1; finishAt = -1; plateKey = -3; plateSince = 0; uiTime = 0;
  introSound = new IntroSound();
  playBgm(null); // the intro has its own sounds; the race music comes in as the camera leaves the last machine
  renderPass.scene = raceScene;
  show('race');
  starting = false;
}
const clock = (t) => { const m = Math.floor(t / 60); return `${m}:${(t - 60 * m).toFixed(2).padStart(5, '0')}`; };
const ordinal = (n) => (n === 1 ? 'st' : n === 2 ? 'nd' : n === 3 ? 'rd' : 'th');
const fwd = new THREE.Vector3();
function raceFrame(dt) {
  if (pressed('Back')) { playSe('cursor'); clearRace(); showTitle(); return; }
  if (race.phase === 'countdown' && race.intro && pressed('Space')) race.skipIntro();
  if (race.phase !== 'countdown' || !race.intro) watch.input(dt, keys, pressed);
  const alpha = race.tick(dt);
  uiTime += dt;
  for (const ev of race.events.splice(0)) {
    if (ev.startsWith('count')) playSe('count');
    else if (ev === 'go') { playSe('go'); goAt = uiTime; }
    else if (ev === 'music') playBgm('race');
    else if (ev === 'introEnd') introSound?.end(1.8);
    else if (ev === 'cheer') { playSe('cheer_b', 0.75); playSe('cheer_a', 0.7); winner = race.racerAtRank(1); }
    else if (ev === 'done') { showResults(); }
  }
  if (race.intro && race.phase === 'countdown') introSound?.update(race.introTime, race.racers.length * INTRO_SHOT);
  poseParts(race, raceParts, alpha);
  watch.update(dt, alpha);
  aimCamera();
  if (coverCam && race.phase === 'running') coverCam();
  if (screen === 'race') raceUi();
}
let coverCam = null; // ?cover: the camera for the cover image (set below)
function aimCamera() {
  camera.position.copy(watch.pos); camera.quaternion.copy(watch.quat);
  camera.near = Math.max(0.01, 0.02 * race.maxBl);
  camera.far = Math.hypot(race.course.extent()[0], race.course.extent()[1]) * 2 + 400;
  setFovH(FOV_H);
  // the key light's shadow follows what the camera looks at
  fwd.set(0, 0, -1).applyQuaternion(camera.quaternion);
  const reach = fwd.y < -0.02 ? Math.min(camera.position.y / -fwd.y, 60 * race.maxBl + 10) : 10 * race.maxBl + 3;
  raceLights.follow(camera.position.clone().addScaledVector(fwd, reach).setY(0), Math.max(0.9 * reach, 4 * race.maxBl), camera.position.y);
}
const mini = q('#mini canvas').getContext('2d');
function raceUi() {
  const R = race, n = R.racers.length, intro = R.phase === 'countdown' && R.intro, running = R.phase !== 'countdown';
  const c = R.course;
  // intro: who this is
  const ii = intro ? R.introIndex() : -1;
  $('intro').hidden = ii < 0; $('skip').hidden = ii < 0;
  if (ii >= 0) { const d = R.racers[ii].def; q('#intro .name').textContent = d.name; q('#intro .ja span').textContent = d.name_ja; q('#intro .nick span').textContent = nickOf(d); }
  // Animations as SWgpRaceOverlay.cpp. Lengths are in design units (1600 x 900).
  const U = (v) => `calc(${v.toFixed(2)} * var(--u))`, ease = (t) => 1 - (1 - Math.min(1, Math.max(0, t))) ** 3;
  const hud = running && (R.leaderPicked || R.raceTime >= WATCH_START_HOLD); // not during the start shot
  // countdown and GO: a band across the screen, the number popping in on it; a white flash on GO
  let text = '', age = 10;
  if (R.phase === 'countdown' && !R.intro) { text = R.countdown > 3 ? 'READY?' : String(Math.max(1, Math.ceil(R.countdown))); if (R.countdown <= 3) age = 1 - (R.countdown - Math.floor(R.countdown)); }
  else if (R.phase === 'running' && R.raceTime < 1.1) { text = 'GO!!'; age = R.raceTime; }
  const b = $('banner');
  b.hidden = !text;
  b.classList.toggle('go', text === 'GO!!');
  b.firstChild.textContent = text;
  b.firstChild.style.transform = `skewX(-14deg) scale(${(1 + 1.2 * (1 - ease(age / 0.2))).toFixed(3)})`;
  const ga = goAt >= 0 ? uiTime - goAt : 10;
  $('flash').hidden = ga >= 0.3;
  $('flash').style.opacity = String(0.7 * (1 - ga / 0.3));
  // FINAL LAP: in from the right, hold, out to the left; the band and the line lag behind the words
  const lead = R.racers.reduce((a, r) => Math.max(a, r.laps), 0);
  if (finalLapAt < 0 && !c.straight && R.totalLaps > 1 && lead === R.totalLaps - 1) finalLapAt = uiTime;
  const fa = finalLapAt >= 0 ? uiTime - finalLapAt : -1, fin = $('final');
  fin.hidden = !(fa >= 0 && fa < 2.4);
  if (!fin.hidden) {
    const m = 2000 * (1 - ease(fa / 0.25)) - (fa > 2.15 ? 2000 * ease((fa - 2.15) / 0.25) : 0);
    fin.children[0].style.transform = `translateX(${U(m * 0.8)}) rotate(-5deg) scale(1.2)`;
    fin.children[1].style.transform = `translateX(${U(m * 0.6)}) rotate(-5deg) scale(1.2)`;
    fin.children[2].style.transform = `translateX(${U(m)}) rotate(-5deg) skewX(-16.7deg) scale(${(1 + 0.04 * Math.sin(fa * 14)).toFixed(3)})`;
  }
  // FINISH: a red band snapping open, chequers running past above and below, the word slamming in
  if (winner >= 0 && finishAt < 0) finishAt = uiTime;
  const wa = finishAt >= 0 ? uiTime - finishAt : -1, fi = $('finish');
  fi.hidden = !(wa >= 0 && wa < 3.2);
  if (!fi.hidden) {
    q('#finish .txt div span').textContent = T.winner(R.racers[winner].def);
    fi.children[0].style.transform = `rotate(-5deg) scale(${(1.2 * ease(wa / 0.18)).toFixed(3)})`;
    fi.children[1].style.transform = `translateX(${U((wa * 160) % 80)}) rotate(-5deg)`;
    fi.children[2].style.transform = `translateX(${U(-((wa * 160) % 80))}) rotate(-5deg)`;
    fi.children[3].style.transform = `rotate(-5deg) skewX(-16.7deg) scale(${(1 + 2 * (1 - ease(wa / 0.16))).toFixed(3)})`;
  }
  // the plate slides in again on each intro shot and each switch of machine
  const key = ii >= 0 ? 1000 + ii : !hud ? -2 : R.followIndex;
  if (key !== plateKey) { plateKey = key; plateSince = uiTime; }
  const px = `translateX(${U(-900 * (1 - ease((uiTime - plateSince) / 0.3)))}) rotate(-4.2deg)`;
  $('intro').style.transform = px; $('follow').style.transform = px;
  // lap and time, standings
  for (const id of ['lapbox', 'stand', 'camlab']) $(id).hidden = !hud;
  // the board slides in from off the left edge, a line at a time from the top, fast then settling
  const slide = (line) => U(-800 * (1 - Math.min(1, Math.max(0, (R.raceTime - WATCH_START_HOLD - 0.06 * line) / 0.45))) ** 5);
  $('mini').hidden = intro;
  if (hud) {
    $('lapbox').style.transform = `translateX(${slide(0)}) rotate(-4.2deg)`;
    q('#lapbox .lap span').textContent = c.straight ? 'DRAG' : `LAP ${Math.min(lead + 1, R.totalLaps)}/${R.totalLaps}`;
    q('#lapbox .time span').textContent = clock(R.raceTime);
    const order = R.racers.map((r, i) => i).sort((a, b2) => R.rankOf(a) - R.rankOf(b2));
    const st = $('stand'); st.classList.toggle('wide', n >= 10); // room for "10"-"12"
    while (st.children.length < n) { const d = document.createElement('div'); d.className = 'row'; d.innerHTML = '<span class="n"></span><div class="b"><span class="nm"></span><span class="sp"></span></div>'; st.appendChild(d); }
    while (st.children.length > n) st.lastChild.remove();
    order.forEach((i, k) => {
      const r = R.racers[i], row = st.children[k];
      row.style.setProperty('--i', k); row.style.transform = `translateX(${slide(k + 1)})`;
      row.classList.toggle('f', !watch.free && i === R.followIndex);
      row.children[0].textContent = String(k + 1);
      row.children[1].children[0].textContent = r.def.name;
      row.children[1].children[1].textContent = r.finished ? `${r.finishTime.toFixed(2)} s` : `${Math.hypot(r.vel[0], r.vel[1]).toFixed(2)} m/s`;
    });
    q('#camlab .mode span').textContent = watch.free ? 'FREE CAM' : 'FOCUS CAM';
    q('#camlab .leg span').textContent = watch.free ? T.free : T.focus;
  }
  // the machine in focus
  const showFollow = hud && !watch.free;
  $('follow').hidden = !showFollow;
  if (showFollow) {
    const r = R.racers[R.followIndex], rank = R.rankOf(R.followIndex);
    q('#follow .rank').textContent = String(rank); q('#follow .suf').textContent = ordinal(rank);
    q("#follow .suf").style.left = `calc(${rank >= 10 ? 216 : 150} * var(--u))`;
    const nm = q('#follow .name');
    const left = rank >= 10 ? 266 : 196, bandW = $('follow').clientWidth, fitKey = `${r.def.name}|${left}|${bandW}`;
    if (nm.dataset.fit !== fitKey) {   // squeeze the name to the room the band has left, by its measured width
      nm.dataset.fit = fitKey;
      nm.textContent = r.def.name; nm.style.left = `calc(${left} * var(--u))`;
      const room = bandW * (800 - left - 44) / 800, w = nm.offsetWidth;
      nm.style.transform = w > room ? `scaleX(${room / w})` : '';
    }
    q('#follow .ja span').textContent = r.def.name_ja;
    q('#follow .sp').textContent = `${Math.hypot(r.vel[0], r.vel[1]).toFixed(2)} m/s`;
    q('#follow .lp').textContent = r.finished ? 'FINISH' : c.straight ? `${(100 * Math.min(1, Math.max(0, r.progress / c.length))).toFixed(0)}%` : `LAP ${Math.min(r.laps + 1, R.totalLaps)}/${R.totalLaps}`;
  }
  // minimap
  if (!intro && miniPath) {
    const g = mini, to = miniPath.to;
    g.clearRect(0, 0, 532, 412);
    g.lineJoin = g.lineCap = 'round';
    for (const [w, col] of [[26, 'rgba(0,0,0,.55)'], [17, '#fff'], [9, '#3a3a40']]) {
      g.beginPath(); miniPath.pts.forEach((p, i) => { const [x, y] = to(p); if (i) g.lineTo(x, y); else g.moveTo(x, y); });
      g.lineWidth = w; g.strokeStyle = col; g.stroke();
    }
    const s0 = to(c.point(0)), tg = c.tangent(0);
    g.beginPath(); g.moveTo(s0[0] - tg[1] * 20, s0[1] - tg[0] * 20); g.lineTo(s0[0] + tg[1] * 20, s0[1] + tg[0] * 20); g.lineWidth = 5; g.strokeStyle = '#f0283c'; g.stroke();
    const order = R.racers.map((r, i) => i).sort((a, b2) => R.rankOf(b2) - R.rankOf(a)); // the leader on top
    g.textAlign = 'center'; g.textBaseline = 'middle'; g.font = 'bold 22px Mplus';
    for (const i of order) {
      const [x, y] = to(R.racers[i].pos), f = !watch.free && i === R.followIndex && running;
      g.beginPath(); g.arc(x, y, 14, 0, 2 * Math.PI); g.fillStyle = f ? '#f0283c' : '#fff'; g.fill(); g.lineWidth = 3; g.strokeStyle = '#000'; g.stroke();
      g.fillStyle = f ? '#fff' : '#000'; g.fillText(String(R.rankOf(i)), x, y + 1);
    }
  }
}

// -- results ------------------------------------------------------------------------------
function showResults() {
  const res = race.results();
  $('reslist').innerHTML = res.map((r, k) => `<div class="r">${k + 1}.  ${r.def.name}      ${r.finished ? clock(r.time) : T.dnf(r.laps)}      ${T.best} ${r.bestLap > 0 ? clock(r.bestLap) : '-'}</div>`).join('');
  $('resbtn').innerHTML = `<div class="btn click"><span>${T.again}</span></div><div class="btn click"><span>${T.menu}</span></div>`;
  [...$('resbtn').children].forEach((el, i) => el.addEventListener('click', () => { resAt = i; press('Space'); }));
  resAt = 0;
  show('results');
  playBgm('menu');
}
function resultsFrame(dt) {
  // the race stays on screen behind the list, the camera still on it
  watch.update(dt, 1); aimCamera();
  if (pressed('ArrowLeft') || pressed('ArrowRight') || pressed('ArrowUp') || pressed('ArrowDown')) { resAt = 1 - resAt; playSe('cursor'); }
  [...$('resbtn').children].forEach((el, i) => el.classList.toggle('on', i === resAt));
  if (pressed('Space')) {
    playSe('confirm');
    if (resAt === 0) { show('loadscr'); startRace(lastNames); } else { clearRace(); showTitle(); }
  } else if (pressed('Back')) { playSe('cursor'); clearRace(); showTitle(); }
}

// -- loop ---------------------------------------------------------------------------------
// ?fps: frames a second, where the time goes (update = physics, policies and UI; draw = the
// render calls as the CPU sees them) and what is drawn, top centre.
// ?cover: the race without its overlay and with the title on top, laid out in a 945 x 750 box
// at the top left of the page: a screenshot cropped to that box and scaled by 2/3 is the
// 630 x 500 cover image itch.io asks for.
if (new URLSearchParams(location.search).has('cover')) {
  document.body.classList.add('cover');
  const st = document.createElement('style');
  st.textContent = `
    body.cover #race > :not(#cover) { display: none !important; }
    #cover { position: fixed; left: 0; top: 0; width: 945px; height: 750px; overflow: hidden; --u: 0.8px; }
    #cover .shade { position: absolute; inset: 0; background: linear-gradient(180deg, rgba(0,0,0,.55) 0, rgba(0,0,0,0) 46%, rgba(0,0,0,0) 72%, rgba(0,0,0,.7) 100%); }
    #cover .speed { position: absolute; inset: 0; mix-blend-mode: screen; -webkit-mask-image: radial-gradient(ellipse 62% 58% at 50% 62%, transparent 38%, #000 100%); mask-image: radial-gradient(ellipse 62% 58% at 50% 62%, transparent 38%, #000 100%);
      background: repeating-conic-gradient(from 3deg at 50% 62%, rgba(255,255,255,0) 0deg 3.1deg, rgba(255,255,255,.5) 3.3deg 3.5deg, rgba(255,255,255,0) 3.7deg 7.3deg), repeating-conic-gradient(from 0deg at 50% 62%, rgba(255,255,255,0) 0deg 4.2deg, rgba(255,255,255,.28) 4.5deg 5.1deg, rgba(255,255,255,0) 5.4deg 11deg); }
    #cover .band { position: absolute; left: -90px; top: -215px; width: 1150px; height: 400px; background: var(--red); transform: rotate(-4.2deg); box-shadow: 0 11px 0 #000, 0 18px 0 #fff; }
    #cover .logo { position: absolute; left: 40px; top: 26px; gap: 6px; display: flex; align-items: center; transform: rotate(-4.2deg); }
    #cover .logo i { font-family: Dela; font-style: italic; display: block; line-height: 1; padding: 0 11px 6px; margin-right: -4px; }
    #cover .logo .gp { font: italic 152px Dela; margin-left: 8px; color: transparent; -webkit-text-stroke: 5px #fff; line-height: 1; }
    #cover .tag { position: absolute; left: 64px; top: 194px; transform: rotate(-4.2deg) skewX(-12deg); background: #fff; color: #000; padding: 0 14px; }
    #cover .tag span { font: 34px Mplus; white-space: nowrap; display: block; transform: skewX(12deg); }
    #cover .rl { position: absolute; right: -20px; bottom: 26px; transform: rotate(-4.2deg) skewX(-12deg); background: #000; padding: 4px 44px 6px 22px; border-left: 10px solid var(--red); }
    #cover .rl span { font: italic 23px Mplus; letter-spacing: .12em; word-spacing: .3em; white-space: nowrap; }`;
  document.head.append(st);
  const c = document.createElement('div');
  c.id = 'cover';
  c.innerHTML = `<div class="shade"></div><div class="speed"></div><div class="band"></div><div class="logo">${$('logo').innerHTML}</div><div class="tag"><span>${T.tagline}</span></div><div class="rl"><span>REINFORCEMENT LEARNING GRAND PRIX</span></div>`;
  $('race').append(c);
  // The cover's camera: on the road just ahead of the leader, looking back up the pack, wide
  // and tilted. The view is shifted so the leader sits in the middle of the cover's box, under
  // the title, instead of the middle of the page.
  const side = Number(new URLSearchParams(location.search).get('cover')) || 0.55;
  coverCam = () => {
    const L = race.racers[race.racerAtRank(1)] ?? race.racers[0], t = race.course.tangent(L.progress), n = [-t[1], t[0]];
    const d = 0.9 + 1.5 * L.bodyLength, x = L.curRoot[0], y = L.curRoot[1];
    camera.position.set(x + t[0] * d + n[0] * side * d, 0.16 + 0.12 * L.bodyLength, -(y + t[1] * d + n[1] * side * d));
    camera.up.set(0, 1, 0);
    camera.lookAt(x - t[0] * 0.6 * d, 0.45 * L.bodyLength, -(y - t[1] * 0.6 * d));
    camera.rotateZ(-9 * RAD);
    camera.near = 0.02; camera.far = 2000;
    const w = innerWidth, h = innerHeight;
    camera.setViewOffset(w, h, (w / 2 - 472), (h / 2 - 525), w, h);
    setFovH(92);
  };
}
const perf = new URLSearchParams(location.search).has('fps') ? { el: document.createElement('div'), n: 0, t: 0, up: 0, draw: 0, worst: 0 } : null;
if (perf) { perf.el.id = 'perf'; perf.el.style.cssText = 'position:fixed;left:50%;top:0;transform:translateX(-50%);background:#000c;color:#0f0;font:14px monospace;padding:2px 8px;z-index:99;white-space:pre'; document.body.appendChild(perf.el); renderer.info.autoReset = false; }
let last = performance.now(), slowN = 0, slowT = 0, slowRuns = 0, dropped = 0, adaptOff = false;
function frame(now) {
  const dt = Math.min((now - last) / 1000, 0.1), raw = now - last; last = now;
  if (innerWidth !== sizeW || innerHeight !== sizeH) resize();
  if (!sizeW) { requestAnimationFrame(frame); return; }
  // under 45 frames a second for two seconds running: draw fewer pixels (down to 0.6 of a CSS pixel)
  // (counted by frames over 20 ms, not by the average: machines loading in make a few very
  // long frames, which says nothing about how fast the scene draws)
  if (screen !== 'loadscr') { slowN++; if (raw > 20) slowT++; }
  if (slowN >= 60) {
    slowRuns = slowT > 0.6 * slowN ? slowRuns + 1 : 0;
    slowN = 0; slowT = 0;
    // Fewer pixels only help a GPU that is short of time. When a drop changes nothing (a browser
    // holding the page at 30 frames a second, a slow CPU), it is taken back and left alone.
    if (slowRuns >= 2 && dropped && !adaptOff) { pixelRatio = dropped; dropped = 0; adaptOff = true; slowRuns = 0; resize(); }
    else if (slowRuns === 0) dropped = 0;
    else if (slowRuns >= 2 && pixelRatio > 0.6 && !adaptOff) { dropped = pixelRatio; pixelRatio = Math.max(0.6, Math.min(pixelRatio, renderer.getPixelRatio()) * 0.8); slowRuns = 0; resize(); }
  }
  const t0 = performance.now();
  if (screen === 'title') titleFrame();
  else if (screen === 'select') selectFrame();
  else if (screen === 'race' && race) raceFrame(dt);
  else if (screen === 'results' && race) resultsFrame(dt);
  if (screen === 'title' && demo) { renderPass.scene = demoScene; demoFrame(dt); }
  else if (screen === 'title' || screen === 'select') stageFrame(dt, screen === 'title');
  if (screen === 'select') { selectAnim(); emoteFrame(dt); }
  pressedNow.clear();
  tickAudio();
  const t1 = performance.now();
  if (perf) renderer.info.reset();
  const atRace = renderPass.scene === raceScene;
  lens.uniforms.grain.value = atRace ? 0.12 : 0; lens.uniforms.flare.value = atRace ? 0.5 : 0; lens.uniforms.time.value = now / 1000;
  composer.render();
  if (perf) {
    const t2 = performance.now();
    perf.n++; perf.t += raw; perf.up += t1 - t0; perf.draw += t2 - t1; perf.worst = Math.max(perf.worst, raw);
    if (perf.t >= 1000) {
      const i = renderer.info, sz = renderer.getDrawingBufferSize(new THREE.Vector2());
      perf.el.textContent = `fps ${(1000 * perf.n / perf.t).toFixed(1)} worst ${perf.worst.toFixed(0)}ms update ${(perf.up / perf.n).toFixed(2)}ms draw ${(perf.draw / perf.n).toFixed(2)}ms calls ${i.render.calls} tris ${i.render.triangles} buf ${sz.x}x${sz.y} ${screen}`;
      perf.n = 0; perf.t = 0; perf.up = 0; perf.draw = 0; perf.worst = 0;
    }
  }
  requestAnimationFrame(frame);
}
window.wgp = { get race() { return race; }, get watch() { return watch; }, get screen() { return screen; }, press, picked, index };
showTitle();
requestAnimationFrame(frame);
