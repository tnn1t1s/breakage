"""The 16 basslines, one per white key, alongside Breakage's 16 breaks.

Each is 2 bars of 16ths (32 steps) at 170 BPM, a list of (step, length, note). The rhythms are the 10 patterns of
STRANJAH's "10 Bass Patterns EVERY PRODUCER Should Know" (src/, youtu.be/t5oDmmwBuS4), read off the piano roll on
screen (the frame times are in README.md); the notes are his too (F1 with a step or an octave up), so all 16 sit in F.
The sound for each is the one the video uses or names for that rhythm's style (808, reese, foghorn, womp, wobble...).
"""

BPM = 170
STEPS = 32          # two bars of 16ths


def bar2(bar, up=None):
    """a one-bar pattern twice; the second bar's notes moved to UP (the video's 'move this note one up')"""
    return bar + [(s + 16, ln, up or n) for s, ln, n in bar]


def each(steps, note, ends=16):
    """notes at STEPS, each held to the next (the last to ENDS)"""
    return [(s, (steps + [ends])[i + 1] - s, note) for i, s in enumerate(steps)]


EIGHTHS = list(range(4, 16, 2))                     # 1/8ths with the first two taken out (7:47)

LINES = [
    # name            sound      notes
    ("one note",      "reese",   [(4, 22, "F1"), (26, 6, "F#1")]),                         # P1: on beat 2, F# at the end (3:36)
    ("foghorn",       "foghorn", [(6, 20, "F1"), (26, 6, "F#1")]),                         # P1: a three-eighth pause (4:18)
    ("quarters",      "808",     bar2(each([0, 4, 8, 12], "F1"), "F#1")),                  # P2 (6:26)
    ("quarter long",  "808",     each([0, 4, 8, 12], "F1") + [(16, 10, "F2"), (26, 6, "C2")]),   # P2 + a long note, an octave up (7:12)
    ("eighths",       "fm",      bar2(each(EIGHTHS, "F1"), "G#1")),                        # P3 (7:58)
    ("jump up",       "womp",    [(2 * i, 2, n) for i, n in enumerate(
        "B1 B1 A#1 A#1 G#1 G#1 F#1 F#1 D#1 D#1 D#1 D#1 D#1 D#1 F#1 F#1".split())]),        # P3, jump-up (8:16)
    ("wobble",        "wobble",  bar2(each(EIGHTHS, "F1"))),                               # P3, wobble (9:19)
    ("fake triplet",  "808",     each([0, 6, 12], "F1") + [(16, 6, "F1"), (22, 6, "F1"), (28, 4, "C2")]),   # P4, C up (10:46)
    ("triplet hold",  "reese",   [(0, 6, "F1"), (6, 6, "F1"), (12, 20, "F1")]),            # P4, the last held (11:00)
    ("dotted 8ths",   "808",     bar2(each([0, 3, 6, 9, 12, 14], "F1"), "A#1")),           # P5, the last split (12:35)
    ("minimal",       "neuro",   [(0, 8, "F1"), (16, 8, "F1")]),                          # minimal neuro (2026-12-01)
    ("minimal 2",     "wobble",  [(0, 4, "F1"), (6, 6, "G#1")]),                          # minimal neuro (2026-12-01)
    ("neuro",         "neuro",   bar2(each([0, 4, 7, 10, 13], "F1"))),                     # P8 (15:28)
    ("2-step",        "neuro",   bar2([(0, 4, "F1"), (4, 3, "F1"), (7, 3, "F1"), (10, 2, "F1"), (12, 4, "F1")])),  # P9 (16:10)
    ("roller",        "reese",   bar2(each([0, 6, 8, 10, 12, 14], "F1"))),                 # P10 (16:45)
    ("roller up",     "womp",    bar2([(0, 6, "F1"), (6, 2, "C2")] + each([8, 10, 12, 14], "F1"))),   # P10, augmented (16:55)
]
