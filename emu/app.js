// SPDX-License-Identifier: MPL-2.0
// Breakage's part of the emulator page. When the firmware is running it loads the demo break bank
// (../banks/gen2.brkb) into the emulated FM-1, and it lets visitors put their own loops on the keys: each file is cut
// to one bar, normalised and fitted to 1 bar at 170 BPM (22,050 Hz, IMA ADPCM), as tools/breakage_bank.py does for a
// real FM-1. Everything happens in this page; no file leaves the computer.
// It also gives the page what the FM-1 gets over USB-MIDI and the stock page leaves out (app/web.c, app_worklet.js):
// a bank kept across visits (the FM-1 keeps its bank in flash), presets (tools/breakage_preset.py's .json files, both
// ways), MIDI clock and the Mac's SysEx commands from a Web MIDI input (SYNC to a DAW), and the dim lights.
const BANK_URL = "../banks/gen2.brkb", PRESETS_URL = "../presets/index.json";
const BANK_KEY = "breakage-emu-bank";          // (beside the page's own breakage-emu-store and -prefs)
const RATE = 22050, TARGET = 31129, MAX_SAMPLES = 31232, MAX_DATA = 42 * 4096 + 8 * 4096 + 23 * 3840;
const HDR = 28 + 16 * 28;                      // brkb_hdr_t: 7 words, then 16 slots of { off, n, bytes, name[16] }

let node = null, bank = null, demo = null, ui = null, pre = null, midi = null;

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
  if (v.getUint32(12, true) !== RATE) throw new Error(`a bank at ${v.getUint32(12, true)} Hz: Breakage banks are always ${RATE} Hz`);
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
function keepBank(bytes) {                      // the visitor's own bank, for next time (the FM-1 keeps it in flash)
  try {
    if (!bytes) { localStorage.removeItem(BANK_KEY); return; }
    let t = "";
    for (let i = 0; i < bytes.length; i += 0x8000) t += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
    localStorage.setItem(BANK_KEY, btoa(t));
  } catch { /* private window, or full: this visit only */ }
}
function keptBank() {
  try {
    const t = localStorage.getItem(BANK_KEY);
    if (!t) return null;
    const s = atob(t), b = new Uint8Array(s.length);
    for (let i = 0; i < s.length; i++) b[i] = s.charCodeAt(i);
    parseBank(b);
    return b;
  } catch { return null; }
}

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
  if (m.kind === "dim") return dim(m.buttons, m.keys);
  if (m.kind === "preset" || m.kind === "preset-put") return presetAnswer(m);
  if (m.kind !== "bank") return;
  if (m.err === 10) { ui.note.textContent = "Stop the DAW first: a synced Breakage takes a bank only while stopped, as on the FM-1."; return; }
  if (m.err) { ui.note.textContent = `The emulator refused the bank (step ${m.err}). Try other files.`; return; }
  keepBank(bank === demo ? null : bank);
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
.bk .note { font-weight: 600; }`;
  document.head.append(css);
  const s = document.createElement("section");
  s.className = "bk";
  s.setAttribute("aria-labelledby", "bk-h");
  s.innerHTML = `<h2 id="bk-h">The breaks</h2>
<p>The demo plays 16 breaks from 90s jungle records. Put your own loops on the keys instead: drop up to 16 here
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
  ui = { note: s.querySelector("#bk-note"), list: s.querySelector("#bk-list"), back: s.querySelector("#bk-back"),
    save: s.querySelector("#bk-save") };
  const drop = s.querySelector("#bk-drop");
  drop.addEventListener("dragover", (e) => { e.preventDefault(); drop.classList.add("over"); });
  drop.addEventListener("dragleave", () => drop.classList.remove("over"));
  drop.addEventListener("drop", (e) => { e.preventDefault(); drop.classList.remove("over"); addFiles(e.dataTransfer.files, ac); });
  s.querySelector("#bk-file").addEventListener("change", (e) => { addFiles(e.target.files, ac); e.target.value = ""; });
  ui.back.addEventListener("click", () => { keepBank(null); if (demo) send(demo, "the demo breaks"); });
  ui.save.addEventListener("click", () => {
    const a = document.createElement("a");
    a.href = URL.createObjectURL(new Blob([bank], { type: "application/octet-stream" }));
    a.download = bank === demo ? "breakage-demo.brkb" : "my-breaks.brkb";
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 1000);
  });
}

export async function attach(ctx) {
  node = ctx.node;
  build(ctx.ac);
  buildMore();
  ui.note.textContent = "Loading the breaks…";
  // the firmware must be running before a bank can go in: the page's first frame comes after it boots
  for (let t = 0; !window.emuLast && t < 300; t++) await new Promise((r) => setTimeout(r, 100));
  const mine = keptBank();
  try {
    const r = await fetch(BANK_URL);
    if (!r.ok) throw new Error(r.status);
    demo = new Uint8Array(await r.arrayBuffer());
  } catch (e) {
    demo = null;
  }
  if (mine) send(mine, "your breaks from last time");
  else if (demo) send(demo, "the demo breaks");
  else ui.note.textContent = "The demo breaks didn't load, so the built-in drums are playing. Drop your own loops here.";
  loadPresetList();
  initialPatch();
}

// the starting patch: on a first visit only, the settings in ../presets/initial.json (a "Download these settings"
// file), so the demo opens on a sound worth hearing; after that the page keeps what the visitor made of it
const INITIAL_URL = "../presets/initial.json", INITIAL_KEY = "breakage-initial-patch";
async function initialPatch() {
  try { if (localStorage.getItem(INITIAL_KEY)) return; } catch { /* no storage: every visit is a first */ }
  try {
    const r = await fetch(INITIAL_URL);
    if (!r.ok) return;
    const j = await r.json();
    if (!j.blob) return;
    presetPut(unhex(j.blob), "the starting patch");
    try { localStorage.setItem(INITIAL_KEY, "1"); } catch { /* this visit only */ }
  } catch { /* no starting patch on this site */ }
}

// ---------------------------------------------------------------- the dim lights (plat_lights' glow)
// fm1-base's page draws the bright lights only; the FM-1 also glows the buttons that do something on the page shown,
// and the PITCH page's playing step. The page's own controls (its top-level buttons and keys) take a "glow" class.
let glowCss = false;
function dim(b, k) {
  if (!glowCss) {
    glowCss = true;
    const css = document.createElement("style");
    css.textContent = `.glow:not(.lit) .btnface { fill: #6a4a3a; }
.glow:not(.lit) .keyface.white { fill: #e8c6b0; }
.glow:not(.lit) .keyface.black { fill: #8fc9c2; }`;
    document.head.append(css);
  }
  try {
    // eslint-disable-next-line no-undef
    for (const x of Object.values(buttons)) x.g.classList.toggle("glow", !!(b & (1 << x.bit)));
    // eslint-disable-next-line no-undef
    keys.forEach((x, i) => x && x.g.classList.toggle("glow", !!(k & (1 << i))));
  } catch { /* a page without them */ }
}

// ---------------------------------------------------------------- presets (tools/breakage_preset.py's files)
// { "blob": hex of the BRG1 bytes, ... }: what `breakage_preset.py save` writes and `load` sends the FM-1
const hex = (b) => [...b].map((x) => x.toString(16).padStart(2, "0")).join("");
const unhex = (s) => Uint8Array.from(s.match(/../g) || [], (x) => parseInt(x, 16));
let preWant = null;
function presetPut(bytes, what) {
  if (!bytes || bytes.length < 12 || String.fromCharCode(...bytes.slice(0, 4)) !== "BRG1") {
    pre.note.textContent = `${what} is not a Breakage preset.`;
    return;
  }
  preWant = what;
  pre.note.textContent = `Loading ${what}…`;
  const copy = bytes.slice().buffer;
  node.port.postMessage({ type: "app", kind: "preset-put", bytes: copy }, [copy]);
}
function presetAnswer(m) {
  if (m.none) { pre.note.textContent = "This build of the emulator has no presets yet."; return; }
  if (m.kind === "preset-put") {
    pre.note.textContent = m.ok ? `${preWant} is playing. Press PLAY.` : `${preWant} was refused (not whole): nothing changed.`;
    return;
  }
  if (!m.bytes.length) { pre.note.textContent = "Too many changes to keep in one preset."; return; }
  const out = { saved: new Date().toISOString().slice(0, 19), size: m.bytes.length, from: "the browser emulator", blob: hex(m.bytes) };
  const a = document.createElement("a");
  a.href = URL.createObjectURL(new Blob([JSON.stringify(out, null, 1)], { type: "application/json" }));
  a.download = "breakage-preset.json";
  a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 1000);
  pre.note.textContent = "Saved. tools/breakage_preset.py load puts it on a real FM-1.";
}
async function presetFile(f) {
  try {
    const j = JSON.parse(await f.text());
    presetPut(j.blob ? unhex(j.blob) : null, j.title ? `"${j.title}"` : f.name);
  } catch { pre.note.textContent = `${f.name} is not a Breakage preset (.json).`; }
}
async function loadPresetList() {
  try {
    const r = await fetch(PRESETS_URL);
    if (!r.ok) return;
    const list = await r.json();
    for (const p of list) {
      const o = document.createElement("option");
      o.value = p.file;
      o.textContent = p.persona ? `${p.title} (${p.persona})` : p.title;
      pre.pick.append(o);
    }
    pre.pickRow.hidden = !list.length;
  } catch { /* no list on this site */ }
}

// ---------------------------------------------------------------- MIDI in (Web MIDI): SYNC to a DAW
// The FM-1 follows MIDI clock over USB when GLO's CLOCK is SYNC. Here a Web MIDI input (a DAW through a virtual
// port, the IAC bus, or a hardware clock) goes in the same way: clock, Start, Stop, Continue, and the Mac's
// SysEx commands (tools/breakage_ctl.py's), which answer nothing in the browser.
function midiMsg(e) {
  const d = e.data, s = d[0];
  if (s === 0xF8 || s === 0xFA || s === 0xFB || s === 0xFC || s === 0xF0) {
    const copy = d.slice().buffer;
    node.port.postMessage({ type: "app", kind: "midi", data: copy }, [copy]);
    if (s === 0xFA) midi.note.textContent = `Start from ${midi.name}. With GLO > CLOCK on SYNC, Breakage plays in time.`;
  }
}
function midiPick() {
  for (const i of midi.access.inputs.values()) i.onmidimessage = null;
  const i = midi.access.inputs.get(midi.pick.value);
  if (!i) { midi.note.textContent = "No MIDI input chosen."; return; }
  i.onmidimessage = midiMsg;
  midi.name = i.name;
  midi.note.textContent = `Listening to ${i.name}. Set GLO > CLOCK to SYNC, then start the DAW.`;
}
function midiList() {
  const was = midi.pick.value;
  midi.pick.replaceChildren(...[...midi.access.inputs.values()].map((i) => {
    const o = document.createElement("option");
    o.value = i.id; o.textContent = i.name;
    return o;
  }));
  if ([...midi.access.inputs.keys()].includes(was)) midi.pick.value = was;
  midi.pick.hidden = !midi.pick.options.length;
  if (!midi.pick.options.length) midi.note.textContent = "No MIDI inputs. Connect one, or open a virtual port in your DAW.";
  else midiPick();
}
async function midiOn() {
  if (!navigator.requestMIDIAccess) { midi.note.textContent = "This browser has no Web MIDI (Chrome, Edge and Firefox do)."; return; }
  try {
    try { midi.access = await navigator.requestMIDIAccess({ sysex: true }); }
    catch { midi.access = await navigator.requestMIDIAccess(); }   // (clock only, without SysEx)
  } catch { midi.note.textContent = "MIDI was not allowed."; return; }
  midi.on.hidden = true;
  midi.access.onstatechange = midiList;
  midiList();
}

function buildMore() {
  const s = document.createElement("section");
  s.className = "bk";
  s.setAttribute("aria-labelledby", "bkp-h");
  s.innerHTML = `<h2 id="bkp-h">Presets</h2>
<p>Every setting at once: the parts' keys, levels and sends, the sounds as edited, the effects, the LFO, the tempo.
The same files <code>tools/breakage_preset.py</code> saves from and loads onto a real FM-1.</p>
<div class="row" id="bkp-pick-row" hidden><label for="bkp-pick">Load one of ours</label>
  <select id="bkp-pick"><option value="">Choose…</option></select></div>
<div class="row"><label class="pick">Load a preset file (.json)<input type="file" id="bkp-file" accept=".json,application/json" hidden></label>
  <button type="button" id="bkp-save">Download these settings (.json)</button></div>
<p class="note" id="bkp-note" role="status"></p>
<h2 id="bkm-h" style="margin-top:1rem">MIDI clock</h2>
<p>On the FM-1, GLO &gt; CLOCK set to SYNC follows a DAW's MIDI clock over USB. Here it follows a MIDI input
of this computer: a DAW through a virtual port, or a hardware clock.</p>
<div class="row"><button type="button" id="bkm-on">Use MIDI in</button>
  <select id="bkm-pick" aria-label="MIDI input" hidden></select></div>
<p class="note" id="bkm-note" role="status"></p>`;
  ui.list.closest("section").after(s);
  pre = { note: s.querySelector("#bkp-note"), pick: s.querySelector("#bkp-pick"), pickRow: s.querySelector("#bkp-pick-row") };
  s.querySelector("#bkp-file").addEventListener("change", (e) => { if (e.target.files[0]) presetFile(e.target.files[0]); e.target.value = ""; });
  s.querySelector("#bkp-save").addEventListener("click", () => {
    pre.note.textContent = "Taking the settings…";
    node.port.postMessage({ type: "app", kind: "preset-take" });
  });
  pre.pick.addEventListener("change", async () => {
    const f = pre.pick.value, name = pre.pick.selectedOptions[0].textContent;
    if (!f) return;
    try {
      const j = await (await fetch(new URL(f, new URL(PRESETS_URL, location.href)))).json();
      presetPut(unhex(j.blob || ""), `"${name}"`);
    } catch { pre.note.textContent = `${name} didn't load.`; }
  });
  midi = { note: s.querySelector("#bkm-note"), pick: s.querySelector("#bkm-pick"), on: s.querySelector("#bkm-on") };
  midi.on.addEventListener("click", midiOn);
  midi.pick.addEventListener("change", midiPick);
}
