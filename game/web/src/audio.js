// Sound: the desktop game's music and effects (game/desktop/Audio, copied to public/audio).
// Volumes as WgpAudio.cpp: music 0.6, effects 0.8.
// Everything goes through one Web Audio context. A browser lets a page make sound only after
// a key or click; the context is started on that first one (unlock()) and stays allowed, also
// inside an embedding frame (itch.io), where separate <audio> elements started later from the
// frame loop may be refused. Files are fetched whole and decoded, so nothing depends on what
// the host does with range requests (the m4a files keep their index at the end).
const BGM_VOLUME = 0.6, SE_VOLUME = 0.8;
const FILES = {
  bgm_menu: 'bgm_menu.m4a', bgm_race: 'bgm_race.m4a', cursor: 'se_cursor.mp3', confirm: 'se_confirm.mp3',
  count: 'se_count.wav', go: 'se_go.wav', intro_a: 'se_intro_a.mp3', intro_b: 'se_intro_b.mp3', cheer_a: 'se_cheer_a.mp3', cheer_b: 'se_cheer_b.mp3',
};
let ctx = null, bgmName = null, bgm = null; // bgm: { src, gain }
const buffers = new Map();

function load(name) { // -> Promise<AudioBuffer>, decoded once
  if (!buffers.has(name)) {
    buffers.set(name, fetch(`./public/audio/${FILES[name]}`)
      .then((r) => { if (!r.ok) throw new Error(`${FILES[name]}: ${r.status}`); return r.arrayBuffer(); })
      .then((b) => ctx.decodeAudioData(b)));
    buffers.get(name).catch((e) => console.error(`audio ${name}: ${e}`));
  }
  return buffers.get(name);
}

export function tickAudio() {} // (fades are scheduled on the audio clock)

const MUTE = typeof location !== 'undefined' && new URLSearchParams(location.search).has('mute'); // ?mute: silent, for checking the page
export function unlock() {
  if (MUTE) return;
  if (ctx) { if (ctx.state !== 'running') ctx.resume(); return; }
  ctx = new (window.AudioContext || window.webkitAudioContext)();
  ctx.resume();
  for (const name of Object.keys(FILES)) if (!name.startsWith('bgm_')) load(name); // the effects, ready before they are needed
  const want = bgmName;
  bgmName = null;
  if (want) playBgm(want);
}

/** name: 'menu' | 'race' | null. The one playing fades out. Before the first key / click it is only remembered. */
export function playBgm(name) {
  if (name === bgmName) return;
  bgmName = name;
  if (!ctx) return;
  if (bgm) {
    const old = bgm, t = ctx.currentTime;
    old.gain.gain.setValueAtTime(old.gain.gain.value, t);
    old.gain.gain.linearRampToValueAtTime(0, t + 0.6);
    old.src.stop(t + 0.65);
    bgm = null;
  }
  if (!name) return;
  load(`bgm_${name}`).then((buf) => {
    if (bgmName !== name || bgm) return; // asked for something else while it loaded
    // from the first audible sample (the encoder leaves silence in front), so the loop is tight
    const d = buf.getChannelData(0);
    let i = 0;
    while (i < d.length && Math.abs(d[i]) < 0.002) i++;
    const start = Math.max(0, i / buf.sampleRate - 0.01);
    const src = ctx.createBufferSource(), gain = ctx.createGain();
    src.buffer = buf; src.loop = true; src.loopStart = start; src.loopEnd = buf.duration;
    gain.gain.value = BGM_VOLUME;
    src.connect(gain).connect(ctx.destination);
    src.start(0, start);
    bgm = { src, gain };
  }).catch(() => {});
}

/** Plays an effect from `start` seconds in, fading in over `fadeIn`. Returns a handle for
 *  fadeOut() (null before the first key / click); handle.length resolves to the seconds it plays. */
export function playSe(name, mul = 1, start = 0, fadeIn = 0) {
  if (!ctx) return null;
  const v = SE_VOLUME * mul, gain = ctx.createGain(), h = { gain, src: null, stopped: false };
  gain.connect(ctx.destination);
  h.length = load(name).then((buf) => {
    if (h.stopped) return 0;
    const src = ctx.createBufferSource(), t = ctx.currentTime;
    src.buffer = buf;
    src.connect(gain);
    if (fadeIn > 0) { gain.gain.setValueAtTime(0, t); gain.gain.linearRampToValueAtTime(v, t + fadeIn); } else gain.gain.setValueAtTime(v, t);
    src.start(0, Math.min(start, buf.duration));
    h.src = src;
    return buf.duration - start;
  }).catch(() => 0);
  return h;
}
export function fadeOut(h, seconds) {
  if (!h || h.stopped) return;
  h.stopped = true;
  if (!h.src) return;
  const t = ctx.currentTime;
  h.gain.gain.cancelScheduledValues(t);
  h.gain.gain.setValueAtTime(h.gain.gain.value, t);
  h.gain.gain.linearRampToValueAtTime(0, t + seconds);
  h.src.stop(t + seconds + 0.05);
}

/** The entry intro's sound bed: A from its start, B from 2.5 s in, each re-started 1.5 s before it ends. */
export class IntroSound {
  constructor() { this.nextA = 0; this.nextB = 0; this.all = []; }
  _play(b, t) {
    const start = b ? 2.5 : 0, h = playSe(b ? 'intro_b' : 'intro_a', b ? 0.8 : 0.9, start, 1.5);
    if (b) this.nextB = t + 1e9; else this.nextA = t + 1e9;
    if (!h) return;
    this.all.push(h);
    h.length.then((len) => { if (len > 3) { if (b) this.nextB = t + len - 1.5; else this.nextA = t + len - 1.5; } });
  }
  update(t, shots) { // t: intro time (s); shots: how long the machine shots last
    if (t >= shots - 1) return;
    if (t >= this.nextA) this._play(false, t);
    if (t >= this.nextB) this._play(true, t);
  }
  end(seconds = 1.8) { for (const h of this.all) fadeOut(h, seconds); this.all = []; }
}
