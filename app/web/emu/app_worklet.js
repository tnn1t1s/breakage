// SPDX-License-Identifier: MPL-2.0
// Breakage's part of the emulator's AudioWorklet: a break bank from the page ({ type: "app", kind: "bank", bytes })
// into the simulated flash (app/web.c web_bank_load). Kept until the firmware is running, then loaded between
// two render quanta; the answer goes back as { type: "app", kind: "bank", err, names }.
globalThis.fm1App = {
  pending: null,
  message(fm1, m) {
    if (m.kind === "bank") this.pending = m.bytes;
  },
  process(fm1) {
    if (!this.pending || !fm1.ex) return;
    const b = new Uint8Array(this.pending);
    this.pending = null;
    let err = 1;
    if (b.length <= fm1.ex.web_bank_max()) {
      new Uint8Array(fm1.mem.buffer, fm1.ex.web_bank_buf(), b.length).set(b);
      err = fm1.ex.web_bank_load(b.length);
    }
    fm1.port.postMessage({ type: "app", kind: "bank", err });
  },
};
