// SPDX-License-Identifier: MPL-2.0
// Breakage's part of the emulator's AudioWorklet (fm1-base web/emu/worklet.js loads it first). The page's
// { type: "app" } messages, each applied between two render quanta, as the FM-1 takes USB-MIDI between blocks:
//   { kind: "bank", bytes }     a break bank into the simulated flash (app/web.c web_bank_load); the answer goes back
//                               as { kind: "bank", err }
//   { kind: "midi", data }      a Web MIDI message: clock, Start, Stop, Continue in as USB-MIDI packets (fm1-base
//                               web_midi_in, port USB, as tools/midi_clock.py or a DAW sends them to the FM-1); SysEx
//                               (F0 .. F7) to the app's commands (web_app_sysex)
//   { kind: "preset-take" }     the settings now, back as { kind: "preset", bytes } (BRG1, empty if too many)
//   { kind: "preset-put", bytes }   a BRG1 preset into the unit, back as { kind: "preset-put", ok }
// and out, about 30 times a second when they change: the dim lights (the buttons that do something on this page,
// the PITCH page's playing step), which fm1-base's frame leaves out, as { kind: "dim", buttons, keys }.
globalThis.fm1App = {
  pending: null,
  inbox: [],
  dimB: -1, dimK: -1, dimAt: 0,
  message(fm1, m) {
    if (m.kind === "bank") this.pending = m.bytes;
    else if (m.kind === "midi" || m.kind === "preset-take" || m.kind === "preset-put") this.inbox.push(m);
  },
  bank(fm1) {
    const b = new Uint8Array(this.pending);
    this.pending = null;
    let err = 1;
    if (b.length <= fm1.ex.web_bank_max()) {
      new Uint8Array(fm1.mem.buffer, fm1.ex.web_bank_buf(), b.length).set(b);
      err = fm1.ex.web_bank_load(b.length);
    }
    fm1.port.postMessage({ type: "app", kind: "bank", err });
  },
  midi(fm1, d) {
    const ex = fm1.ex, s = d[0];
    if (s === 0xF8 || s === 0xFA || s === 0xFB || s === 0xFC) {
      ex.web_midi_in(0, (0x0F | s << 8) >>> 0);           // CIN 0xF, one byte (cable 0, port USB)
    } else if (s === 0xF0 && ex.web_app_sysex && d.length > 2) {
      const body = d.subarray(1, d[d.length - 1] === 0xF7 ? d.length - 1 : d.length);
      if (body.length <= ex.web_app_sx_max()) {
        new Uint8Array(fm1.mem.buffer, ex.web_app_sx_buf(), body.length).set(body);
        ex.web_app_sysex(body.length);
      }
    }
  },
  preset(fm1, m) {
    const ex = fm1.ex;
    if (!ex.web_preset_take) {                           // (an older app.wasm)
      fm1.port.postMessage({ type: "app", kind: m.kind === "preset-take" ? "preset" : "preset-put", none: true });
      return;
    }
    if (m.kind === "preset-take") {
      const n = ex.web_preset_take();
      const bytes = new Uint8Array(fm1.mem.buffer, ex.web_preset_buf(), n).slice();
      fm1.port.postMessage({ type: "app", kind: "preset", bytes }, [bytes.buffer]);
    } else {
      const b = new Uint8Array(m.bytes);
      let ok = 0;
      if (b.length <= ex.web_preset_max()) {
        new Uint8Array(fm1.mem.buffer, ex.web_preset_buf(), b.length).set(b);
        ok = ex.web_preset_put(b.length);
      }
      fm1.port.postMessage({ type: "app", kind: "preset-put", ok });
    }
  },
  process(fm1) {
    if (!fm1.ex) return;
    if (this.pending) this.bank(fm1);
    while (this.inbox.length) {
      const m = this.inbox.shift();
      if (m.kind === "midi") this.midi(fm1, new Uint8Array(m.data));
      else this.preset(fm1, m);
    }
    if (currentTime - this.dimAt >= 1 / 30 && fm1.ex.web_dim_buttons) {
      this.dimAt = currentTime;
      const b = fm1.ex.web_dim_buttons() >>> 0, k = fm1.ex.web_dim_keys() >>> 0;
      if (b !== this.dimB || k !== this.dimK) {
        this.dimB = b; this.dimK = k;
        fm1.port.postMessage({ type: "app", kind: "dim", buttons: b, keys: k });
      }
    }
  },
};
