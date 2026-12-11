// Trackside scenery and the night lighting: the port of the rest of game/desktop WgpRace.cpp
// BuildCourse (cones, grandstands with spectators and sponsor boards, tyre stacks) and
// BuildLighting (floodlight towers, LED strips on the barriers, gate glow, night mist).
// Unreal lights every tower with its own spotlight in volumetric fog; a browser cannot afford
// a hundred of those, so here the towers glow and a few real lights do the work (see lights()).
import * as THREE from 'three';
import { Quads, P, add, std, canvasTexture } from './track.js';

const SCENE_U = 2.25, STRAIGHT_LAPS = 5;
const glow = (r, g, b, k) => new THREE.MeshBasicMaterial({ color: new THREE.Color(r * k, g * k, b * k), toneMapped: true });

let crowdTex;
function crowd() {
  if (crowdTex) return crowdTex;
  const shirts = ['rgb(220,30,40)', 'rgb(240,240,240)', 'rgb(30,80,200)', 'rgb(250,200,20)', 'rgb(30,160,90)', 'rgb(240,120,20)', 'rgb(20,20,24)', 'rgb(150,40,170)'];
  const skins = ['rgb(235,190,150)', 'rgb(200,150,110)', 'rgb(150,100,70)', 'rgb(60,40,30)'];
  crowdTex = canvasTexture(256, (g, n) => {
    g.fillStyle = 'rgb(28,28,34)'; g.fillRect(0, 0, n, n);
    for (let col = 0; col < 8; col++) { // eight people a tile
      let h = Math.imul(col + 1, 2654435761) >>> 0; h ^= h >>> 13; h = Math.imul(h, 1103515245) >>> 0;
      if ((h >>> 20) % 6 === 0) continue; // an empty seat
      const jit = (h >>> 8) % 40, x = col * 32;
      g.fillStyle = shirts[(h >>> 12) % 8]; g.fillRect(x + 4, 100 + jit, 25, n - 100 - jit);
      g.fillStyle = skins[(h >>> 4) % 4]; g.beginPath(); g.ellipse(x + 16, 70 + jit, 6.5, 26, 0, 0, 2 * Math.PI); g.fill();
    }
  });
  return crowdTex;
}

export function buildScenery(race, dims, loader) {
  const c = race.course, { W, L, kerbW, wallGap, wallH, innerEdge, ribbonFrom, ribbonTo } = dims;
  const group = new THREE.Group();
  const outerEdge = W + wallGap;
  const nrm = (s) => { const t = c.tangent(s); return [-t[1], t[0]]; };
  const clear = (q) => c.nearest(q).dist >= W + 0.6 * wallGap; // far enough from every part of the track
  const inst = (geom, mat, list, shadow = false) => { // list: [{ p: [x,y], z, s: [sx, sy(up), sz] }]
    if (!list.length) return;
    const m = new THREE.InstancedMesh(geom, mat, list.length), o = new THREE.Object3D();
    list.forEach((it, i) => { o.position.set(...P(it.p, it.z)); o.scale.set(...it.s); o.rotation.set(0, it.yaw || 0, 0); o.updateMatrix(); m.setMatrixAt(i, o.matrix); });
    m.castShadow = shadow;
    group.add(m);
  };

  // Cones on the inside of every corner's apex.
  if (!c.straight) {
    const cones = [], sz = 0.18 * W;
    for (const k of c.corners()) for (let i = -1; i <= 1; i++) {
      const s = 0.5 * (k.from + k.to) + i * 0.6 * W;
      cones.push({ p: add(c.point(s), nrm(s), k.turn * Math.min(W + kerbW + 0.35 * wallGap, 0.8 * c.R)), z: sz / 2, s: [sz * 0.6, sz, sz * 0.6] });
    }
    inst(new THREE.ConeGeometry(0.5, 1, 16), std(new THREE.Color(1.0, 0.3, 0.02), 0.5), cones, true);
  }

  // Grandstands round the outside: a wall of sponsor boards at the foot, stepped tiers with a
  // row of spectators on each riser, a red light along the top. Left out where they do not fit.
  const people = new Quads(), concrete = new Quads(), boards = new Quads(), strip = new Quads();
  const tiers = 5, off0 = outerEdge + 0.5 * Math.min(W, SCENE_U) + 0.4 * SCENE_U;
  const boardH = 0.45 * SCENE_U, panelL = 4 * boardH, D = 0.34 * SCENE_U, H = 0.2 * SCENE_U, depth = tiers * D, top = boardH + tiers * H;
  const ds = panelL / 6, tile = 4 * H;
  const from0 = c.straight ? ribbonFrom : 0, to0 = c.straight ? ribbonTo : L;
  const standLights = [];
  const Z = [[0, 0], [0, 0], [0, 0], [0, 0]];
  for (const side of [-1, 1]) {
    if (side > 0 && !c.straight) continue; // laps: round the outside only
    const p3 = (s, off, z) => P(add(c.point(s), nrm(s), side * off), z);
    const fits = (s) => {
      const t0 = c.tangent(s - 0.5 * W), t1 = c.tangent(s + 0.5 * W), k = (t0[0] * t1[1] - t0[1] * t1[0]) / W;
      if (k * side > 0 && (off0 + depth) * Math.abs(k) > 0.85) return false; // inside of a tight bend
      const q = c.point(s), n = nrm(s);
      return clear(add(q, n, side * off0)) && clear(add(q, n, side * (off0 + depth)));
    };
    const cap = (s) => { // the stand's end: a stepped side wall
      for (let k = 0; k < tiers; k++) {
        const o0 = off0 + k * D, o1 = o0 + D, z1 = boardH + (k + 1) * H;
        concrete.quad(p3(s, o0, 0), p3(s, o1, 0), p3(s, o1, z1), p3(s, o0, z1), Z);
      }
    };
    const start = Math.floor(from0 / ds) * ds, steps = Math.max(1, Math.ceil((to0 - start) / ds));
    const lightGap = 1.5 * panelL;
    let open = false, since = 0;
    for (let i = 0; i <= steps; i++) {
      const s0 = start + i * ds, s1 = s0 + ds, mid = s0 + 0.5 * ds;
      const gate = Math.abs(mid) < 1.2 * W || Math.abs(mid - L) < 1.2 * W; // keep clear of the start gate
      const ok = i < steps && !gate && fits(s0) && fits(s1);
      if (ok && !open) { cap(s0); open = true; since = 0.5 * lightGap; }
      else if (!ok && open) { cap(s0); open = false; }
      if (!ok) continue;
      since += ds;
      if (since >= lightGap) { standLights.push(mid); since -= lightGap; }
      // Sponsor boards: panel K over arc [K, K+1) * panelL; eight panels, 2 x 4 in the texture.
      const panel = (Math.floor(s0 / panelL) + (side > 0 ? 3 : 0)) & 7;
      const f0 = (s0 - Math.floor(s0 / panelL + 1e-6) * panelL) / panelL, f1 = f0 + ds / panelL;
      const u0 = (panel % 2) * 0.5 + 0.5 * (side > 0 ? f0 : 1 - f0), u1 = (panel % 2) * 0.5 + 0.5 * (side > 0 ? f1 : 1 - f1);
      const v1 = 1 - Math.floor(panel / 2) * 0.25, v0 = v1 - 0.25; // three's v runs up
      boards.quad(p3(s0, off0, 0), p3(s1, off0, 0), p3(s1, off0, boardH), p3(s0, off0, boardH), [[u0, v0], [u1, v0], [u1, v1], [u0, v1]]);
      for (let k = 0; k < tiers; k++) { // a riser of spectators, then the step
        const o0 = off0 + k * D, o1 = o0 + D, za = boardH + k * H, zb = za + H, sh = 0.37 * k;
        people.quad(p3(s0, o0, za), p3(s1, o0, za), p3(s1, o0, zb), p3(s0, o0, zb), [[s0 / tile + sh, 0], [s1 / tile + sh, 0], [s1 / tile + sh, 1], [s0 / tile + sh, 1]]);
        concrete.quad(p3(s0, o0, zb), p3(s1, o0, zb), p3(s1, o1, zb), p3(s0, o1, zb), Z);
      }
      const back = off0 + depth; // back wall up to a parapet, and a red light strip along its top
      concrete.quad(p3(s0, back, 0), p3(s1, back, 0), p3(s1, back, top + 0.5 * H), p3(s0, back, top + 0.5 * H), Z);
      strip.quad(p3(s0, back - 0.02 * SCENE_U, top + 0.38 * H), p3(s1, back - 0.02 * SCENE_U, top + 0.38 * H), p3(s1, back - 0.02 * SCENE_U, top + 0.5 * H), p3(s0, back - 0.02 * SCENE_U, top + 0.5 * H), Z);
    }
  }
  const ads = loader.load('./public/textures/billboards.png');
  ads.colorSpace = THREE.SRGBColorSpace; ads.anisotropy = 8;
  const two = { side: THREE.DoubleSide };
  // The stands are lit by their own floods on the desktop; here they carry that light themselves.
  group.add(people.mesh(new THREE.MeshBasicMaterial({ map: crowd(), color: new THREE.Color(0.75, 0.73, 0.7), ...two }), { shadow: false }));
  group.add(concrete.mesh(new THREE.MeshBasicMaterial({ color: new THREE.Color(0.3, 0.3, 0.32), ...two }), { shadow: false }));
  group.add(boards.mesh(new THREE.MeshBasicMaterial({ map: ads, color: new THREE.Color(0.95, 0.93, 0.9), ...two }), { shadow: false }));
  group.add(strip.mesh(glow(0.9, 0.02, 0.03, 2.0), { shadow: false }));

  // Tyre stacks on the outside of every corner, black with every third one white.
  const black = [], whiteT = [], dia = 0.34 * SCENE_U, ht = 0.36 * SCENE_U;
  for (const k of c.corners()) {
    const side = -k.turn, off = (side > 0 ? innerEdge : outerEdge) + 0.6 * dia, span = k.to - k.from;
    const count = Math.min(40, Math.max(2, Math.round(span / (0.5 * Math.max(W, SCENE_U)))));
    for (let i = 0; i < count; i++) {
      const s = k.from + span * (i + 0.5) / count, n = nrm(s), q = add(c.point(s), n, side * off);
      if (!clear(q)) continue;
      for (let row = 0; row < 2; row++) ((i + row) % 3 === 0 ? whiteT : black).push({ p: add(q, n, side * row * dia), z: ht / 2, s: [dia, ht, dia] });
    }
  }
  const cyl = new THREE.CylinderGeometry(0.5, 0.5, 1, 20);
  inst(cyl, std(new THREE.Color(0.06, 0.06, 0.07), 0.85), black);
  inst(cyl, std(new THREE.Color(0.6, 0.6, 0.6), 0.7), whiteT);

  // Floodlight towers: a real-size tower every 2.5 SCENE_U along the track, on the outside of
  // bends, alternating sides on straights. Pole and a bright lamp bank facing the track.
  const towers = Math.min(128, Math.max(6, Math.floor((ribbonTo - ribbonFrom) / (2.5 * SCENE_U))));
  const towerH = Math.max(3.2 * SCENE_U, 2 * W), post = 0.07 * SCENE_U;
  const poles = [], heads = [];
  const lampMat = glow(1, 0.9, 0.75, 5), lampGeom = new THREE.BoxGeometry(0.04 * SCENE_U, 0.28 * SCENE_U, 0.5 * SCENE_U);
  const lamps = new THREE.InstancedMesh(lampGeom, lampMat, towers), o = new THREE.Object3D();
  const corners = c.corners();
  for (let k = 0; k < towers; k++) {
    const s = ribbonFrom + (ribbonTo - ribbonFrom) * (k + 0.5) / towers, q = c.point(s), n = nrm(s);
    let side = c.straight ? (k % 2 ? 1 : -1) : -1;
    if (c.circuit) {
      side = k % 2 ? 1 : -1;
      for (const cn of corners) if (s >= cn.from - 2 * W && s < cn.to + 2 * W) { side = -cn.turn; break; }
    }
    const off = (side > 0 ? innerEdge : outerEdge) + 0.5 * Math.min(W, SCENE_U);
    const base = add(q, n, side * off), aim = add(q, n, -side * 0.2 * W);
    poles.push({ p: base, z: towerH / 2, s: [post, towerH, post] });
    heads.push({ base, aim });
    o.position.set(...P(base, towerH));
    o.lookAt(...P(aim, 0)); // -z towards the track
    o.rotateY(Math.PI / 2); // the panel's thin side (local x) faces it
    o.updateMatrix();
    lamps.setMatrixAt(k, o.matrix);
  }
  inst(new THREE.BoxGeometry(1, 1, 1), std(new THREE.Color(0.05, 0.05, 0.06), 0.4), poles);
  group.add(lamps);
  // Each lamp's glow in the mist: a soft additive disc round the panel, always facing the camera.
  const haloTex = canvasTexture(128, (g, n) => {
    const r = g.createRadialGradient(n / 2, n / 2, 0, n / 2, n / 2, n / 2);
    r.addColorStop(0, 'rgba(255,255,255,1)'); r.addColorStop(0.18, 'rgba(255,255,255,0.45)'); r.addColorStop(0.5, 'rgba(255,255,255,0.1)'); r.addColorStop(1, 'rgba(255,255,255,0)');
    g.clearRect(0, 0, n, n); g.fillStyle = r; g.fillRect(0, 0, n, n);
  });
  haloTex.wrapS = haloTex.wrapT = THREE.ClampToEdgeWrapping;
  const haloMat = new THREE.SpriteMaterial({ map: haloTex, color: new THREE.Color(1, 0.93, 0.82), transparent: true, opacity: 0.4, blending: THREE.AdditiveBlending, depthWrite: false, fog: false });
  for (const h of heads) {
    const sp = new THREE.Sprite(haloMat);
    sp.position.set(...P(h.base, towerH)); sp.scale.setScalar(0.6 * towerH);
    group.add(sp);
  }
  // Soft beams under the lamps: additive cones, the mist the desktop lights volumetrically.
  const beamGeom = new THREE.ConeGeometry(1, 1, 24, 1, true);
  beamGeom.translate(0, -0.5, 0); // apex at the origin, opening downwards
  // Soft at the cone's silhouette and fading down its length, so it reads as lit mist, not a shell.
  const beamMat = new THREE.ShaderMaterial({
    uniforms: { color: { value: new THREE.Color(1, 0.92, 0.8) }, strength: { value: 0.3 } },
    vertexShader: 'varying vec3 vN; varying vec3 vV; varying float vY; void main() { vec4 mv = modelViewMatrix * instanceMatrix * vec4(position, 1.0); vN = normalMatrix * mat3(instanceMatrix) * (normal * vec3(4.0, 1.0, 4.0)); /* the instance is squeezed to half width: its inverse for the normal */ vV = -mv.xyz; vY = -position.y; gl_Position = projectionMatrix * mv; }',
    fragmentShader: 'uniform vec3 color; uniform float strength; varying vec3 vN; varying vec3 vV; varying float vY; void main() { float f = abs(dot(normalize(vN + vec3(0.0, 1e-5, 0.0)), normalize(vV))); float a = f * f * f * pow(clamp(1.0 - vY, 0.0, 1.0), 1.6) * smoothstep(0.0, 0.06, vY) * strength; /* clamped: with multisampling vY is extrapolated past 1 at the edges, and pow of a negative is not a number, which the bloom then spreads over the whole frame */ gl_FragColor = vec4(color * a, 1.0); }',
    transparent: true, blending: THREE.AdditiveBlending, depthWrite: false, side: THREE.DoubleSide, fog: false,
  });
  const beams = new THREE.InstancedMesh(beamGeom, beamMat, towers);
  const up = new THREE.Vector3(0, -1, 0), dir = new THREE.Vector3(), qq = new THREE.Quaternion();
  heads.forEach((h, k) => {
    const a = new THREE.Vector3(...P(h.base, towerH)), b = new THREE.Vector3(...P(h.aim, 0));
    dir.subVectors(b, a); const len = dir.length(); dir.normalize();
    qq.setFromUnitVectors(up, dir);
    o.position.copy(a); o.quaternion.copy(qq); o.scale.set(0.5 * len, len, 0.5 * len); o.updateMatrix();
    beams.setMatrixAt(k, o.matrix);
  });
  beams.renderOrder = 5;
  group.add(beams);

  // LED strips on top of the barriers.
  const led = new Quads(), segs = c.straight ? 64 * STRAIGHT_LAPS : c.circuit ? 720 : 240;
  for (const off of [innerEdge, -W - wallGap]) for (let i = 0; i < segs; i++) {
    const s0 = ribbonFrom + i * (ribbonTo - ribbonFrom) / segs, s1 = ribbonFrom + (i + 1) * (ribbonTo - ribbonFrom) / segs, h = 0.03 * W, z = wallH * 1.002;
    led.flat(add(c.point(s0), nrm(s0), off - h), add(c.point(s1), nrm(s1), off - h), add(c.point(s1), nrm(s1), off + h), add(c.point(s0), nrm(s0), off + h), z);
  }
  const ledMesh = led.mesh(glow(1, 0.05, 0.08, 3), { shadow: false });
  Object.assign(ledMesh.material, { polygonOffset: true, polygonOffsetFactor: -2, polygonOffsetUnits: -16 }); // a hair above the wall's top: see track.js, layer()
  group.add(ledMesh);

  // Light pools on the ground under the towers: one additive sheet over the road and verge,
  // painted with a soft spot per tower (what the desktop's hundred spotlights add up to).
  const ex = dims.ex, ey = dims.ey, mx = c.extent()[0] + 3 * outerEdge, my = c.extent()[1] + 3 * outerEdge;
  const res = 1024, pools = canvasTexture(res, (g, n) => {
    g.fillStyle = 'rgb(74,79,98)'; g.fillRect(0, 0, n, n); // between the pools and beyond them: night
    g.globalCompositeOperation = 'lighter';
    const toPx = (p) => [(p[0] + mx) / (2 * mx) * n, (my - p[1]) / (2 * my) * n];
    for (const h of heads) {
      const [x, y] = toPx(h.aim), r = 1.15 * towerH / (2 * mx) * n;
      const gr = g.createRadialGradient(x, y, 0, x, y, r);
      gr.addColorStop(0, 'rgba(255,232,200,0.7)'); gr.addColorStop(0.5, 'rgba(255,232,200,0.32)'); gr.addColorStop(1, 'rgba(255,232,200,0)');
      g.fillStyle = gr; g.beginPath(); g.ellipse(x, y, r, r * mx / my, 0, 0, 2 * Math.PI); g.fill();
    }
  }, { repeat: false });
  return { group, towerH, haloMat, beamMat, pools: { texture: pools, mx, my }, ex, ey };
}

/** The night: dark sky, mist, and the few real lights that stand in for the floodlights. */
export function buildLights(race, dims, scenery, scene) {
  const halo = scenery.haloMat;
  const W = dims.W, c = race.course;
  const fogK = Math.max(1, W / 1.2);
  // Night mist as the desktop's (ExponentialHeightFog: clear for the first few metres, then
  // the far stands fade into a grey haze the floodlights light up; thinner above the towers).
  // Here: linear fog from 5 m and a sky that is the mist's colour at the horizon, dark above.
  // The desktop's mist is lit by the floodlights (volumetric), so by the far stands it is a
  // pale warm grey, much brighter than its own colour: that lit colour is used here. A field
  // of big machines gets a darker mist, as there (FogDim).
  const dim = 1 - 0.5 * Math.min(Math.max(fogK - 1, 0), 1);
  const mist = new THREE.Color(0.34, 0.315, 0.31).multiplyScalar(dim), dark = new THREE.Color(0.006, 0.006, 0.008);
  scene.background = dark;
  scene.fog = new THREE.Fog(mist, 4 * fogK, 34 * fogK);
  const group = new THREE.Group();
  const sky = new THREE.Mesh(new THREE.SphereGeometry(1, 32, 16), new THREE.ShaderMaterial({
    uniforms: { mist: { value: mist.clone() }, dark: { value: dark } },
    vertexShader: 'varying vec3 d; void main() { d = position; vec4 p = projectionMatrix * vec4(mat3(viewMatrix) * position, 1.0); gl_Position = p.xyww; }',
    fragmentShader: 'uniform vec3 mist; uniform vec3 dark; varying vec3 d; void main() { float h = normalize(d).y; gl_FragColor = vec4(mix(mist, dark, smoothstep(0.0, 0.42, h)), 1.0); }',
    side: THREE.BackSide, depthWrite: false, depthTest: false, fog: false, toneMapped: false,
  }));
  sky.frustumCulled = false; sky.renderOrder = -10;
  group.add(sky);
  group.add(new THREE.HemisphereLight(0x8fa0c8, 0x1a2418, 0.22)); // (sky light 0.35 at night)
  // The floodlights as one warm key from high up: it follows the camera's subject so its
  // shadow map stays sharp on the machines being watched (see follow()).
  const key = new THREE.DirectionalLight(new THREE.Color(1, 0.9, 0.78), 2.6);
  key.castShadow = true;
  key.shadow.mapSize.set(2048, 2048);
  key.shadow.bias = -0.0004;
  key.shadow.normalBias = 0.02;
  group.add(key, key.target);
  const fill = new THREE.DirectionalLight(new THREE.Color(1, 0.9, 0.78), 0.55); // the towers on the other side
  group.add(fill, fill.target);
  // Red glow under the start gate.
  const p0 = c.point(0);
  const red = new THREE.PointLight(new THREE.Color(1, 0.08, 0.06), 2.5 * W * W, 4 * W, 2);
  red.position.set(...P(p0, 1.0 * W));
  group.add(red);
  const towerH = Math.max(3.2 * SCENE_U, 2 * W);
  let upNow = -1, lastT = 0;
  const follow = (look, radius, camY = 0) => { // look: THREE.Vector3 the camera watches; radius: metres to cover
    // A ground mist (the desktop's height fog): seen from above the towers there is little of it.
    // Eased over a second or so and across a wide range of heights: a camera bobbing with its
    // machine must not make the mist pump.
    const upTo = Math.min(Math.max((camY - 0.15 * towerH) / (1.1 * towerH), 0), 1);
    const tNow = performance.now(), dtF = Math.min((tNow - lastT) / 1000, 0.1); lastT = tNow;
    upNow = upNow < 0 ? upTo : upNow + (upTo - upNow) * (1 - Math.exp(-1.2 * dtF));
    const up = upNow;
    scene.fog.near = (4 + 20 * up) * fogK; scene.fog.far = (34 + 220 * up) * fogK;
    halo.opacity = 0.4 * (1 - 0.7 * up);
    scenery.beamMat.uniforms.strength.value = 0.3 * (1 - 0.8 * up);
    sky.material.uniforms.mist.value.copy(mist).lerp(dark, up); // from above: the night beyond the lights
    // The shadow map's size in steps and its centre on its own texel grid, or the shadows'
    // edges crawl every frame the camera moves.
    const r = Math.pow(1.35, Math.ceil(Math.log(Math.max(radius, 1)) / Math.log(1.35)));
    const texel = 2 * r / 2048 * 4;
    look = look.clone(); look.x = Math.round(look.x / texel) * texel; look.z = Math.round(look.z / texel) * texel;
    key.target.position.copy(look);
    key.position.copy(look).add(new THREE.Vector3(0.45, 1.0, 0.35).multiplyScalar(6 * r));
    const cam = key.shadow.camera;
    cam.left = -r; cam.right = r; cam.top = r; cam.bottom = -r; cam.near = 0.1; cam.far = 16 * r;
    cam.updateProjectionMatrix();
    fill.target.position.copy(look);
    fill.position.copy(look).add(new THREE.Vector3(-0.5, 0.9, -0.4).multiplyScalar(6 * r));
  };
  return { group, follow };

}
