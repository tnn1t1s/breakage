// SPDX-License-Identifier: MPL-2.0
// Breakage's part of the emulator page. When the firmware is running it loads the demo break bank
// (../banks/gen2.brkb) into the emulated FM-1, and it lets visitors put their own loops on the keys: each file is cut
// to one bar, normalised and fitted to 1 bar at 170 BPM (22,050 Hz, IMA ADPCM), as tools/breakage_bank.py does for a
// real FM-1. Everything happens in this page; no file leaves the computer.
const BANK_URL = "../banks/gen2.brkb";
const RATE = 22050, TARGET = 31129, MAX_SAMPLES = 31232, MAX_DATA = 42 * 4096 + 8 * 4096 + 21 * 3840;   // (app.c BRKB_MAX_DATA: the last two sectors hold the step edits)
const HDR = 28 + 16 * 28;                      // brkb_hdr_t: 7 words, then 16 slots of { off, n, bytes, name[16] }

let node = null, bank = null, demo = null, ui = null;

// What a first visit finds in the store, written before the page hands the store to the firmware (this module is
// imported before that, and its top level is awaited): the settings from a set-up patch (app/web/emu/initial.json,
// object 2, OBJ_STATE) and the 8 PRESET slots (OBJ_SLOT0.., objects 3 to 10) from the presets made for the demo
// bank (presets/index.json, in its order). tools/site_front.py publishes both under presets/. Only what is missing
// is filled, so a visitor's own settings and stored slots are left alone; after Factory reset they come back.
const STORE_KEY = "breakage-emu-store", OBJ_STATE = 2, OBJ_SLOT0 = 3, NSLOT = 8;
const b64 = (hex) => { let s = ""; for (let i = 0; i < hex.length; i += 2) s += String.fromCharCode(parseInt(hex.slice(i, i + 2), 16)); return btoa(s); };
const blobOf = (url) => fetch(url).then((r) => (r.ok ? r.json() : null)).then((j) => (j && j.blob) || null).catch(() => null);
try {
  const store = JSON.parse(localStorage.getItem(STORE_KEY) || "{}");
  const want = [];
  if (!store[OBJ_STATE]) want.push([OBJ_STATE, "../presets/initial.json"]);
  const missing = [...Array(NSLOT).keys()].filter((k) => !store[OBJ_SLOT0 + k]);
  if (missing.length) {
    const list = await fetch("../presets/index.json").then((r) => (r.ok ? r.json() : [])).catch(() => []);
    for (const k of missing) if (list[k]) want.push([OBJ_SLOT0 + k, "../presets/" + list[k].file]);
  }
  const got = await Promise.all(want.map(([, url]) => blobOf(url)));
  let changed = false;
  want.forEach(([obj], n) => { if (got[n]) { store[obj] = b64(got[n]); changed = true; } });
  if (changed) localStorage.setItem(STORE_KEY, JSON.stringify(store));
} catch { /* no storage, or nothing published: the firmware's defaults and empty slots */ }

// ---------------------------------------------------------------- the bank file (app/app.c brkb_hdr_t)
const CRC = (() => {
  const t = new Uint32Array(256);
  for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1; t[n] = c >>> 0; }
  return t;
})();
function crc32(b) { let c = 0xFFFFFFFF; for (let i = 0; i < b.length; i++) c = CRC[(c ^ b[i]) & 255] ^ (c >>> 8); return (c ^ 0xFFFFFFFF) >>> 0; }

function parseBank(bytes) {
  const v = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  if (bytes.length < HDR || String.fromCharCode(...bytes.slice(0, 4)) !== "BRKB") throw new Error("not a Breakage bank");
  const slots = [];
  for (let k = 0; k < 16; k++) {
    const o = 28 + k * 28, off = v.getUint32(o, true), n = v.getUint32(o + 4, true), nb = v.getUint32(o + 8, true);
    const name = new TextDecoder().decode(bytes.slice(o + 12, o + 28)).replace(/\0.*$/, "");
    slots.push({ name, n, adp: bytes.slice(HDR + off, HDR + off + nb) });
  }
  return slots;
}

function packBank(slots) {
  const total = slots.reduce((s, x) => s + x.adp.length, 0);
  if (total > MAX_DATA) throw new Error("the bank is too big for the FM-1");
  const out = new Uint8Array(HDR + total), v = new DataView(out.buffer);
  let off = 0;
  slots.forEach((s, k) => {
    const o = 28 + k * 28;
    v.setUint32(o, off, true); v.setUint32(o + 4, s.n, true); v.setUint32(o + 8, s.adp.length, true);
    out.set(new TextEncoder().encode(s.name.slice(0, 15)), o + 12);
    out.set(s.adp, HDR + off);
    off += s.adp.length;
  });
  out.set([66, 82, 75, 66], 0);                // "BRKB"
  v.setUint32(4, 1, true); v.setUint32(8, 16, true); v.setUint32(12, RATE, true);
  v.setUint32(16, total, true); v.setUint32(20, crc32(out.subarray(HDR)), true);
  v.setUint32(24, 0, true);
  v.setUint32(24, crc32(out.subarray(0, HDR)), true);
  return out;
}

// ---------------------------------------------------------------- a loop into one bar (tools/breakage_bank.py)
const STEP = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
  107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
  876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428,
  4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
  22385, 24623, 27086, 29794, 32767];
const IDX = [-1, -1, -1, -1, 2, 4, 6, 8];

function adpcm(pcm) {
  let pred = 0, idx = 0;
  const out = new Uint8Array((pcm.length + 1) >> 1);
  for (let i = 0; i < pcm.length; i++) {
    const step = STEP[idx];
    let diff = pcm[i] - pred, code = 0, d = step >> 3;
    if (diff < 0) { code = 8; diff = -diff; }
    if (diff >= step) { code |= 4; diff -= step; d += step; }
    if (diff >= step >> 1) { code |= 2; diff -= step >> 1; d += step >> 1; }
    if (diff >= step >> 2) { code |= 1; d += step >> 2; }
    pred = Math.max(-32768, Math.min(32767, code & 8 ? pred - d : pred + d));
    idx = Math.max(0, Math.min(88, idx + IDX[code & 7]));
    out[i >> 1] |= i & 1 ? code << 4 : code;
  }
  return out;
}

function inferBars(dur) {                       // 1, 2, 4 or 8 bars, for a break between about 90 and 185 BPM
  let best = 1, err = 1e9;
  for (const b of [1, 2, 4, 8]) {
    const bar = dur / b;
    if (bar >= 1.15 && bar <= 2.9 && Math.abs(Math.log(bar / 1.85)) < err) { best = b; err = Math.abs(Math.log(bar / 1.85)); }
  }
  return err < 1e8 ? best : Math.max(1, Math.min(8, Math.round(dur / 1.85)));
}

async function oneBar(file, ac) {
  const buf = await ac.decodeAudioData(await file.arrayBuffer());
  const len = buf.length, mono = new Float32Array(len);
  for (let c = 0; c < buf.numberOfChannels; c++) {
    const ch = buf.getChannelData(c);
    for (let i = 0; i < len; i++) mono[i] += ch[i] / buf.numberOfChannels;
  }
  const bars = inferBars(len / buf.sampleRate);
  const seg = mono.subarray(0, Math.round(len / bars));
  if (seg.length < 64) throw new Error("too short");
  let pk = 0;
  for (const x of seg) pk = Math.max(pk, Math.abs(x));
  const gain = 0.891 / (pk || 1), scale = seg.length / TARGET, f = new Float32Array(TARGET);
  for (let i = 0; i < TARGET; i++) {
    const p = i * scale, j = Math.floor(p), a = seg[Math.min(j, seg.length - 1)], b = seg[Math.min(j + 1, seg.length - 1)];
    f[i] = (a + (b - a) * (p - j)) * gain;
  }
  const fade = Math.min(33, TARGET >> 4);
  for (let i = 0; i < fade; i++) { f[i] *= i / fade; f[TARGET - 1 - i] *= i / fade; }
  const pcm = new Int16Array(TARGET);
  for (let i = 0; i < TARGET; i++) pcm[i] = Math.max(-32768, Math.min(32767, Math.round(f[i] * 32767)));
  const name = file.name.replace(/\.[^.]*$/, "").toLowerCase().replace(/[^a-z0-9 ]+/g, " ").replace(/\s+/g, " ").trim().slice(0, 15) || "break";
  const bpm = 240 / (seg.length / buf.sampleRate);
  return { name, n: Math.min(TARGET, MAX_SAMPLES), adp: adpcm(pcm), bars, bpm };
}

// ---------------------------------------------------------------- to the emulator
function send(bytes, what) {
  bank = bytes;
  ui.note.textContent = `Loading ${what}…`;
  const copy = bytes.slice().buffer;
  node.port.postMessage({ type: "app", kind: "bank", bytes: copy }, [copy]);
}

function showSlots() {
  const slots = parseBank(bank);
  ui.list.replaceChildren(...slots.map((s, k) => {
    const li = document.createElement("li");
    li.innerHTML = `<b>${k + 1}</b> `;
    li.append(s.name);
    return li;
  }));
}

export function message(m) {
  if (m.kind !== "bank") return;
  if (m.err) { ui.note.textContent = `The emulator refused the bank (step ${m.err}). Try other files.`; return; }
  showSlots();
  ui.note.textContent = bank === demo ? "The demo breaks are on the white keys. Press PLAY." : "Your breaks are on the white keys. Press PLAY.";
  ui.back.hidden = bank === demo;
  ui.save.hidden = false;
}

async function addFiles(files, ac) {
  files = [...files].slice(0, 16);
  if (!files.length) return;
  const empty = () => ({ name: "empty", n: TARGET, adp: adpcm(new Int16Array(TARGET)) });
  const slots = bank ? parseBank(bank) : Array.from({ length: 16 }, empty), bad = [];
  let k = 0;
  for (const f of files) {
    ui.note.textContent = `Fitting ${f.name} to 170 BPM…`;
    try { slots[k++] = await oneBar(f, ac); } catch (e) { bad.push(f.name); k--; }
  }
  if (!k) { ui.note.textContent = `Couldn't read ${bad.join(", ")}. Use WAV, FLAC or MP3 files.`; return; }
  send(packBank(slots), k === 1 ? "your break" : `your ${k} breaks`);
  if (bad.length) setTimeout(() => { ui.note.textContent += ` (Couldn't read ${bad.join(", ")}.)`; }, 50);
}

function build(ac) {
  const css = document.createElement("style");
  css.textContent = `
.bk { margin: 1.2rem 0; padding: 1rem 1.2rem; background: var(--card); border: 1px solid var(--rule); border-radius: 10px; font-size: 1.05rem; }
.bk h2 { margin: 0; font: 700 1.3rem 'Barlow Semi Condensed', 'Arial Narrow', Arial, sans-serif; }
.bk p { margin: .5rem 0 0; }
.bk .drop { margin-top: .8rem; padding: 1.2rem; border: 2px dashed var(--muted); border-radius: 10px; text-align: center; }
.bk .drop.over { border-color: var(--accent); background: color-mix(in srgb, var(--accent) 10%, transparent); }
.bk .row { display: flex; flex-wrap: wrap; gap: .6rem; margin-top: .8rem; align-items: center; }
.bk button, .bk label.pick { font: inherit; font-weight: 600; padding: .45rem .9rem; border-radius: 8px; border: 1px solid var(--ink); background: transparent; color: var(--ink); cursor: pointer; }
.bk ol { list-style: none; padding: 0; margin: .8rem 0 0; display: grid; grid-template-columns: repeat(auto-fill, minmax(11rem, 1fr)); gap: .2rem 1rem; }
.bk ol b { display: inline-block; min-width: 1.6em; color: var(--accent); }
.bk .note { font-weight: 600; }
.bk-hint { margin: .8rem 0 0; color: var(--muted); }`;
  document.head.append(css);
  const s = document.createElement("section");
  s.className = "bk";
  s.setAttribute("aria-labelledby", "bk-h");
  s.innerHTML = `<h2 id="bk-h">The breaks</h2>
<p>The demo is loaded with 16 classic jungle breaks. Put your own loops on the keys instead: drop up to 16 here
(WAV, FLAC or MP3). They go on keys 1 up, each cut to one bar and fitted to 170 BPM, as on a real FM-1.
Your files stay on this computer.</p>
<div class="drop" id="bk-drop">Drop loops here, or
  <label class="pick">choose files<input type="file" id="bk-file" accept="audio/*,.wav,.flac,.mp3" multiple hidden></label></div>
<p class="note" id="bk-note" role="status">Switch on to load the breaks.</p>
<div class="row"><button type="button" id="bk-back" hidden>Back to the demo breaks</button>
  <button type="button" id="bk-save" hidden>Download this bank (.brkb)</button></div>
<ol id="bk-list" aria-label="The breaks on the white keys"></ol>`;
  const at = document.getElementById("speak");
  at ? at.before(s) : document.body.append(s);
  // the panel's mouse latch (fm1-base: Shift-click or right-click holds a key or button down until clicked again) is
  // told only to screen readers there; chains and held steps need it, so say it under the panel
  const hint = document.createElement("p");
  hint.className = "bk-hint";
  hint.textContent = "Space plays and stops. Hold Shift and click keys or buttons to hold several down at once, as with fingers; let go of Shift to let go of them.";
  s.before(hint);
  ui = { note: s.querySelector("#bk-note"), list: s.querySelector("#bk-list"), back: s.querySelector("#bk-back"),
    save: s.querySelector("#bk-save") };
  const drop = s.querySelector("#bk-drop");
  drop.addEventListener("dragover", (e) => { e.preventDefault(); drop.classList.add("over"); });
  drop.addEventListener("dragleave", () => drop.classList.remove("over"));
  drop.addEventListener("drop", (e) => { e.preventDefault(); drop.classList.remove("over"); addFiles(e.dataTransfer.files, ac); });
  s.querySelector("#bk-file").addEventListener("change", (e) => { addFiles(e.target.files, ac); e.target.value = ""; });
  ui.back.addEventListener("click", () => demo && send(demo, "the demo breaks"));
  ui.save.addEventListener("click", () => {
    const a = document.createElement("a");
    a.href = URL.createObjectURL(new Blob([bank], { type: "application/octet-stream" }));
    a.download = bank === demo ? "breakage-demo.brkb" : "my-breaks.brkb";
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 1000);
  });
}

// Space plays and stops, as in a DAW: a press of PLAY through the panel's own P shortcut (fm1-base's emulator, which
// keeps its key handling to itself). Taken before the page sees it, so a focused button or key doesn't get it;
// not in a text field, and not when the panel's shortcuts are turned off.
function spacePlays() {
  const controls = document.getElementById("controls"), on = document.getElementById("shortcuts");
  addEventListener("keydown", (e) => {
    if (e.code !== "Space" || e.metaKey || e.ctrlKey || e.altKey || e.shiftKey || (on && !on.checked)) return;
    const t = e.target;
    if (t && (t.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(t.tagName))) return;
    e.preventDefault(); e.stopPropagation();
    if (e.repeat) return;
    controls.dispatchEvent(new KeyboardEvent("keydown", { code: "KeyP", key: "p", bubbles: true }));
  }, true);
  addEventListener("keyup", (e) => {
    if (e.code !== "Space") return;
    dispatchEvent(new KeyboardEvent("keyup", { code: "KeyP", key: "p" }));
  }, true);
}

// Shift is the hand holding keys down: fm1-base's Shift-click keeps a key or button held until it is clicked again,
// which leaves a chain's keys held for good (a plain tap then adds to the chain instead of picking a new pattern).
// Letting go of Shift lets go of every one, as lifting the fingers would: the chain stays set, and the next tap picks
// afresh. A plain press on a held one is fm1-base's own way to let it go.
function shiftHolds() {
  addEventListener("keyup", (e) => {
    if (e.key !== "Shift") return;
    // fm1-base marks a held key only on its drawing (#panel); press the control under the drawing's centre
    const hits = [...document.querySelectorAll("#controls .hit")];
    for (const g of document.querySelectorAll("#panel .latched")) {
      const r = g.getBoundingClientRect(), x = r.left + r.width / 2, y = r.top + r.height / 2;
      const h = hits.find((el) => { const b = el.getBoundingClientRect(); return x >= b.left && x < b.right && y >= b.top && y < b.bottom; });
      if (h) h.dispatchEvent(new PointerEvent("pointerdown", { bubbles: true, cancelable: true, button: 0, pointerId: 1 }));
    }
  });
}

// A click lasts at least 60 ms. fm1-base's panel lets go of a key the moment the mouse comes up, and the firmware reads
// the keys every 16 ms: a quick click (a trackpad tap is a few ms) can fall between two reads and never land, so a
// tap meant to replace a chain does nothing. Its keyboard path already holds a press 50 ms; this does the same for
// the mouse by holding back a release that comes too soon.
function clicksLand() {
  const device = document.getElementById("device"), down = new Map(), late = new WeakSet(), MIN = 60;
  device.addEventListener("pointerdown", (e) => down.set(e.pointerId, performance.now()), true);
  for (const type of ["pointerup", "pointercancel", "lostpointercapture"]) {
    device.addEventListener(type, (e) => {
      if (late.has(e)) return;
      const wait = MIN - (performance.now() - (down.get(e.pointerId) ?? -1e9));
      if (wait <= 0) return;
      e.stopImmediatePropagation();
      setTimeout(() => {
        const again = new PointerEvent(type, { pointerId: e.pointerId, bubbles: true });
        late.add(again);
        e.target.dispatchEvent(again);
      }, wait);
    }, true);
  }
}

// The focus ring on the panel only for Tab: a clicked knob or key keeps the focus, and Space (which now plays) or a
// shortcut letter would otherwise draw a ring round it. Tab brings the ring back; a click puts it away again.
function quietFocus() {
  const css = document.createElement("style");
  css.textContent = "body:not(.tabbing) #controls :focus-visible, body:not(.tabbing) #controls:focus-visible { outline: none; box-shadow: none; }";
  document.head.append(css);
  addEventListener("keydown", (e) => { if (e.key === "Tab") document.body.classList.add("tabbing"); }, true);
  addEventListener("pointerdown", () => document.body.classList.remove("tabbing"), true);
}

export async function attach(ctx) {
  node = ctx.node;
  build(ctx.ac);
  spacePlays();
  shiftHolds();
  clicksLand();
  quietFocus();
  ui.note.textContent = "Loading the breaks…";
  // the firmware must be running before a bank can go in: the page's first frame comes after it boots
  for (let t = 0; !window.emuLast && t < 300; t++) await new Promise((r) => setTimeout(r, 100));
  try {
    const r = await fetch(BANK_URL);
    if (!r.ok) throw new Error(r.status);
    demo = new Uint8Array(await r.arrayBuffer());
    send(demo, "the demo breaks");
  } catch (e) {
    ui.note.textContent = "The demo breaks didn't load, so the built-in drums are playing. Drop your own loops here.";
    demo = null;
  }
}
