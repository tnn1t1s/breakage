#!/usr/bin/env python3
"""MIDI clock to the FM-1 over USB: the one sender for every test (synctest/sync_test.py imports it).

  tools/midi_clock.py [BPM]        (default 170: the breaks' own tempo)
As a DAW sends it: a bar of clock, Start, then 24 ticks a beat until Ctrl-C, then Stop. While it runs, a number +
Return changes the tempo; s + Return sends Stop, g + Return Start again."""
import sys
import threading
import time

import mido

from fm1_wire import port


def fm1_port():
    """The FM-1's MIDI port (tools/fm1_wire.py)."""
    return port(required=True)


def wait_until(t):
    """Sleep most of the way, then busy-wait: sleep alone is too coarse for a clock."""
    while time.perf_counter() < t - 0.010:          # (sleep can overshoot by several ms: stop well before)
        time.sleep(0.001)
    while time.perf_counter() < t:
        pass


def run(out, tempo, lead=96, ticks=None, t0=None, stamps=None, live=lambda: True):
    """Send `lead` ticks, Start, then `ticks` ticks (None: until live() is false or Ctrl-C), then Stop.
    tempo(): the BPM now (read every tick). stamps: a list to get (kind, perf_counter) for each message sent."""
    def send(kind):
        out.send(mido.Message(kind))
        if stamps is not None:
            stamps.append((kind, time.perf_counter()))
    t = t0 if t0 is not None else time.perf_counter() + 0.05
    k = 0
    try:
        while live() and (ticks is None or k < lead + ticks):
            wait_until(t)
            if k == lead:
                send("start")
            send("clock")
            k += 1
            t += 60.0 / tempo() / 24.0
    except KeyboardInterrupt:
        pass
    send("stop")


def main():
    state = {"bpm": float(sys.argv[1]) if len(sys.argv) > 1 else 170.0}
    out = mido.open_output(fm1_port())

    def keys():
        for line in sys.stdin:
            w = line.strip()
            if w == "s":
                out.send(mido.Message("stop")); print("stop")
            elif w == "g":
                out.send(mido.Message("start")); print("start")
            else:
                try:
                    state["bpm"] = float(w); print(f"{state['bpm']:.1f} BPM")
                except ValueError:
                    pass

    threading.Thread(target=keys, daemon=True).start()
    print(f"{out.name}: {state['bpm']:.1f} BPM  (a number + Return: tempo; s: stop; g: start; Ctrl-C: quit)")
    run(out, lambda: state["bpm"])


if __name__ == "__main__":
    main()
