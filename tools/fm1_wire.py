"""wire: talking to an app on the FM-1 over USB MIDI (shared/wire.c on the device), for every tool here.

  port()                      the FM-1's MIDI port (macOS may keep the name "Felucca")
  ask(cmd, data, want, ...)   send F0 7D 57 cmd data F7; collect the answers (codes in want) until 0x11
  text(body), nib(bytes)      an answer's text; bytes as nibbles (7-bit safe)
"""
import sys
import time

import mido

HDR = [0x7D, 0x57]
NAMES = ("FM-1", "FM1", "Felucca", "BREAKAGE", "BREAK")


def port(required=False):
    n = next((n for n in mido.get_output_names() if any(k in n for k in NAMES)), None)
    if not n and required:
        sys.exit("no FM-1 MIDI port (is it on USB?)")
    return n


def nib(b):
    return [x for c in b for x in (c >> 4, c & 15)]


def text(body):
    return bytes(body).decode("ascii", "replace")


def ask(cmd, data=(), want=None, timeout=20.0):
    """send; want: the reply codes to collect until 0x11 (or the first one, for a single reply)"""
    name = port()
    if not name:
        return None
    got = []
    try:
        with mido.open_input(name) as i, mido.open_output(name) as o:
            time.sleep(0.03)                      # (a port just opened can drop the first message: wait a moment)
            while i.poll():
                pass
            o.send(mido.Message("sysex", data=HDR + [cmd] + list(data)))
            if not want:
                time.sleep(0.01)                  # (and let it leave before the port closes)
                return []
            end = time.time() + timeout
            while time.time() < end:
                m = i.poll()
                if m is None:
                    time.sleep(0.002)
                    continue
                if m.type != "sysex" or list(m.data[:2]) != HDR:
                    continue
                code, body = m.data[2], list(m.data[3:])
                if code == 0x11:
                    return got
                if code in want:
                    got.append((code, body))
                    if 0x11 not in want:
                        return got
    except (OSError, IOError):
        return None
    return got
