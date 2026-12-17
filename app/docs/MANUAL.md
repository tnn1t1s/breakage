# BREAKAGE

Breakage is free firmware for the M-VAVE FM-1. It turns the FM-1 into a four-part jungle groovebox: two breaks,
a bass line, SFX and pads, all locked to one clock, with a mixer, effects and two LFOs. It is released under the
MPL-2.0 licence.

---

## Contents

1. What it is
2. Install
3. First sound in one minute
4. The layout
5. The pages
6. Playing live
7. Clock and MIDI
8. Own breaks
9. Presets over USB
10. Troubleshooting
11. Credits

---

## What it is

Breakage keeps 16 one-bar breaks in the FM-1's flash. The white keys pick them. The black keys pick a variation
of the break playing: its 16 slices in another order. Where the break plays is worked out from the clock on every
sample, so a bar of clock is always one pass of the break. It does not drift.

There are five parts, each with its own keys and its own strip on the mixer:

| Part | What it plays |
| --- | --- |
| Break 1 | The main break: 16 breaks on the white keys, 11 variations on the black keys. |
| Break 2 | A second break on top, from the same 16. It rests until you pick one. |
| Bass | 16 two-bar bass lines on the white keys, 11 variants of each on the black keys. |
| SFX | 16 jungle sound effects (wheel up, dub siren, air horn, rewind and more) as two-bar patterns, with variations. |
| Pads | 16 two-bar chord patterns (dub offbeat, min9 maj9, rave and more), with variations. |

The parts feed a delay, a reverb and a mod effect (chorus, phaser or lofi), then a master section with a
compressor, a pump, tone controls and a limiter. Two LFOs, locked to the clock, can sweep a filter on the bass, the
pads or the breaks.

Breakage keeps your settings by itself, and has 8 scene slots for whole setups you can load on the bar.

---

## Install

**Try it first.** The [emulator](../emu/) runs the same firmware in your browser, with sound. You can play it
with the mouse and drop your own loops on it (see [Own breaks](#own-breaks)).

**Install from the browser.** Use Chrome or Edge on a computer.

1. Connect the FM-1 to the computer with a USB data cable, directly, not through a hub.
2. Open the [installer](../install/) and press Install.
3. The browser asks once to allow MIDI. Allow it.
4. Wait until the page says Done. The FM-1's screen shows UPDATING and a bar, or stays dark. It can take several
  minutes. Don't unplug the cable or switch the FM-1 off before then.

Installing can lose the settings and scenes Breakage has saved, so back them up first if you want to keep them
(see [Presets over USB](#presets-over-usb)). A break bank you have uploaded stays in its own part of the flash and survives firmware
updates.

The installer also offers m-bootloader, an open bootloader by Julius Vitkauskas (MIT). It is optional. It
replaces M-VAVE's bootloader and stays through firmware updates: hold PLAY while switching on for its recovery menu,
or REC for update mode, even when a firmware won't start. Its menu's WIPE USER DATA erases everything firmwares have
saved. "Back to the stock firmware" puts M-VAVE's bootloader back.

**Install from a terminal.** With a copy of the Breakage repository and `uv`:

```
uv run --with mido --with python-rtmidi python base/tools/fm1_install.py breakage-VERSION.fwsc
```

**Back to the official firmware.** The installer page has a section called "Back to the stock firmware":

1. Download M-VAVE's FM-1 firmware from the link in that section.
2. Choose the file you downloaded.
3. Connect the FM-1 by USB and press "Install the stock firmware".

M-VAVE's own updater, M-UPGRADE (www.m-vave.com/download: Downloads, PC Software, M-UPGRADE), also works. What
Breakage saved may be lost. If an FM-1 doesn't start at all, a Mac can put the stock firmware back with
felucca-bsp's recovery tools; the installer page links to them.

**Report a crash.** If the FM-1 crashes, don't switch it off: connect it by USB, open the installer and press the
button under "Report a problem". The crash record survives a restart but not switching off. Copy what appears and
send it with what you were doing at the time, as [an issue on GitHub](https://github.com/tnn1t1s/breakage/issues/new).
Any other problem goes there too: an install that won't finish, a bug, a question.

---

## First sound in one minute

1. Install Breakage and switch the FM-1 on. You see the home page.
2. Turn MASTER up.
3. Press PLAY. Break 1 plays the break on white key 1, with bass line 1, at 168 BPM.
4. Tap another white key. The new break comes in at the next bar line.
5. Tap a black key. A variation of the break comes in at the next bar line. Tap it again to go back to the
  original.
6. Turn K1 to change the tempo, from 40 to 250 BPM.
7. Press PLAY again to stop.

If the break names read "synth 1" to "synth 16", no break bank is loaded. The firmware makes simple drum patterns
of its own until you load one (see [Own breaks](#own-breaks)).

---

## The layout

The FM-1 has 27 keys (16 white, 11 black), four knobs under the screen (K1 to K4), three encoders on the left
(SELECT, ALGORITHM, PRESET), the MASTER knob and 14 buttons. The four boxes at the bottom of the screen are what
K1 to K4 do on the page showing.

| Control | What it does |
| --- | --- |
| White keys 1 to 16 | The patterns of the part on screen: breaks, bass lines, SFX or pads. On home, FX, LFO and GLO, they pick Break 1's breaks. On MIX, keys 1 to 5 mute the strips. On the scenes page, keys 1 to 8 load scenes. On PITCH and STEPS, they pick steps. |
| Black keys 1 to 11 | The variations of the part on screen. |
| K1 to K4 | The four values at the bottom of the screen. |
| MASTER | The volume. |
| SELECT | The next or previous section, in a ring: home, Break 1, Break 2, Bass, SFX, Pads, Mix, FX, LFO, GLO. |
| ALGORITHM | The pages within the section, round and back to its first page. |
| PRESET | On home: picks a scene slot. In Bass: the sound of the line playing. In Pads: the pad sound. In LFO: the preset of the LFO on screen (hold SEL). On FX and REVERB: the reverb type. On MOD: chorus, phaser or lofi. On TONE: the colour type. |
| EDIT | The parts in turn: Break 1, Break 2, Bass, SFX, Pads, Mix, then Break 1 again. From any other page it opens Break 1. |
| ARP | Break 2. Press again for home. |
| FX, LFO, GLO | Open that section. Press again for home. |
| HOME | The home page. |
| ENV | The part's time or envelope page. Press again to go back. |
| SAVE | The scenes page. Press again to go back. |
| SEL | Tap: on MIX, shows strips 1 to 4 or 2 to 5; on PITCH, shows bar 1 or bar 2; on the scenes page, loads the slot picked. |
| PLAY | Starts and stops the internal clock, from bar 1. |
| OCT- and OCT+ | The pitch or octave of the part on screen (see each page). Both together: back to 0. |
| SEQ | Opens STEPS, the step editor, on the break on screen. Press again to go back. |
| REC | Nothing in Breakage. |

A button glows when it does something on the page showing.

### Combinations

| Hold | And | What happens |
| --- | --- | --- |
| OCT- | Tap a key | Adds the key to the part's set, or takes it out, without clearing the others. OCT- then doesn't change the octave when you let go. |
| SAVE | White key 1 to 8 | Stores the current setup in that scene slot. |
| SAVE | Nothing, for a second | Stores the current setup in the slot picked. |
| SEL | Turn a knob | Fine steps. |
| HOME | Half a second | Shows the controls of the page you came from, until you let go. |
| OCT- and OCT+ | A second, on PITCH | Clears the bar shown. |
| HOME | While switching on | Starts with the factory settings instead of the kept ones. |

---

## The pages

Each part's section opens on a view of what it plays. The knobs there work its first page. Turn ALGORITHM for the
other pages. Levels run from -30 dB to +6 dB; turn below -30 dB for OFF. Sends and amounts run from 0 to 100.

### Home

![The home page: 168 BPM on the internal clock at bar 1 beat 2, break 1 AMEN BROTHER as a waveform, the five part tiles, and the knobs TEMPO, BASS, BRK2 and BRK1](../img/home.png "Home")

The top line shows the tempo, INT or SYNC, and the bar and beat. Under it, Break 1's name and waveform, with the
slice playing lit. A badge on the right shows, in this order of priority: the break coming in next, the break on
Break 2, where the LFO is routed (LFO 1's, or LFO 2's when LFO 1 is off), the variation playing, or SLICE.

The five tiles are B1, B2, BAS, SFX and PAD, in the mixer's order. Each shows a level meter, the pattern playing
(P and its number, with + when several keys are set) and a dot when a variation plays. A tile shows REST when no
key is set, MUTE when muted on MIX, and OFF when its level is off.

| Knob | What it does |
| --- | --- |
| K1 TEMPO | The internal clock's tempo, 40 to 250 BPM. On SYNC it shows SYNC and the tempo comes from the DAW. |
| K2 BASS | The bass level. |
| K3 BRK2 | Break 2's level. |
| K4 BRK1 | Break 1's level. |

The keys play Break 1. PRESET picks a scene slot and opens the scenes page.

### Break 1 and Break 2

![The BREAK 1 page: HPF OFF, TIGHT 100%, PITCH 0 ST, PAN C](../img/break.png "BREAK 1")

EDIT from home opens BREAK 1. EDIT again, or ARP from anywhere, opens BREAK 2. Both have the same first page:

| Knob | Range | What it does |
| --- | --- | --- |
| K1 HPF | OFF, up to 4 kHz | A high-pass filter on the break. |
| K2 TIGHT | 20 to 100% | Shortens each 16th slice. At 100% each slice plays in full. |
| K3 PITCH | -12 to +12 ST | The whole break's pitch, in semitones. |
| K4 PAN | L100 to R100 | Where the break sits in the stereo field. |

OCT- and OCT+ move PITCH by 12 semitones. Break 2 starts with its HPF at 320 Hz, TIGHT at 80% and PAN at R15, so
it sits above Break 1 without doubling its kick.

### Break time

![The BREAK 1 TIME page: FIT SLICE, BARS 2 bars, NUDGE +1 ms, XFADE 2 ms](../img/break-time.png "BREAK 1 TIME")

ENV opens it from the break's view, or turn ALGORITHM. Break 2 has its own, BREAK 2 TIME.

| Knob | Range | What it does |
| --- | --- | --- |
| K1 FIT | VARI, SLICE | VARI plays the break faster or slower to fit the tempo, so it also goes higher or lower, as an Akai sampler does. SLICE plays its 16 slices each on its own 16th at the break's own pitch: too slow leaves gaps, too fast cuts the slices short. |
| K2 BARS | 1/2 bar, 1 bar, 2 bars | How long one pass of the break takes. |
| K3 NUDGE | -20 to +20 ms | Plays the break earlier or later against the clock. |
| K4 XFADE | 0 to 20 ms | Fades out the end of the loop. |

### Pitch

![The PITCH page: bar 1, step 14 at -2 semitones, the bar at -2](../img/pitch.png "PITCH")

Break 1 only. The third page of BREAK 1. It holds a pitch for each of the 16 steps of the break, for two bars.
Bar 1's steps play on one bar, bar 2's on the next, and so on. All at 0, the break plays as it would without it.

| Control | What it does |
| --- | --- |
| White keys | Pick a step. Hold several to change them together. |
| K1 STEP | The step's pitch, -12 to +12 semitones. |
| K2 BAR | The whole bar's pitch, -12 to +12 semitones, added to every step. |
| K3 MODE | S950, the way an Akai S950 sampler repitches, or CLEAN, with cubic interpolation. |
| K4 TAIL | For a step pitched up: CUT ends it at the end of its slice, leaving a gap; RUN reads on into the next slice. |
| SEL tap | Shows bar 1 or bar 2. |
| OCT- and OCT+ | The step's pitch down or up 12. Both: 0. Both held for a second with no step held: the bar shown cleared. |

The keys light where a step is pitched. The one picked blinks, and the one playing glows.

### Steps

![The STEPS page: Amen Brother, step 10 playing slice 8](../img/steps.png "STEPS")

Changes a break step by step: which slice each step plays, its pitch, how much of it plays, and how loud. Press SEQ
on home, Break 1 or Break 2: STEPS opens on the break playing there and the variation it plays (or the original).
Each of the 16 steps plays one of the break's 16 slices. It opens on the pattern as it plays, and what you change it
to is what it becomes.

| Control | What it does |
| --- | --- |
| White keys | Pick a step. Hold several to change them together. |
| Black keys | Pick the variation to change, as anywhere. Each variation and the original keep their own changes. |
| K1 SLICE | The slice the step plays, 1 to 16. |
| K2 PITCH | The step's pitch, -12 to +12 semitones. It is Break 1's pitch lane, the same as on PITCH, set in both bars. Break 1 only. |
| K3 GATE | How much of the step plays: 1/8, 1/4 and so on up to ALL. Short gates choke a hit. |
| K4 LEVEL | The step's level: 0, -2, -4, -6, -9, -12, -16 or -22 dB. Ghost notes and accents. |
| SEQ | Back to the page you came from. |

The change plays at once, on every page and in every scene, wherever that break and variation play. Breakage keeps
it in the flash a few seconds after the clock stops, so it is still there after switching off. The keys light
where a step plays another slice. The one picked blinks, and the one playing glows. On the screen, each step's slice
is a block, and an outline marks where its own slice was. A shorter gate makes the block narrower, a lower level
makes it thinner. Gate and level belong to the pattern and variation, like the slice order; pitch belongs to Break 1
and is kept in scenes, like the PITCH page.

Bass, SFX and pads get the same editor next. Until then, SEQ there says so.

### Bass

![The BASS FILTER page on the reese sound: CUT 337, REZ 2.1, ENV 300, DECAY 77 ms](../img/bass.png "BASS FILTER")

The white keys pick one of 16 bass lines, the black keys its variants. Lines are two bars long, so a new one comes
in every other bar line. Each line plays one of 8 sounds: 808, reese, foghorn, fm, womp, wobble, sub and neuro.
PRESET changes the sound of the line playing; that choice is kept at power-off and in scenes. The knobs edit that
sound, live.

The view, BASS LINE, shows the line's steps. Its knobs work the BASS FILTER page. ENV opens BASS FILTER too.

| Page | K1 | K2 | K3 | K4 |
| --- | --- | --- | --- | --- |
| BASS FILTER | CUT, 40 Hz to 9 kHz | REZ, 0.5 to 12 | ENV, -2000 to +4000 Hz | DECAY, 5 to 1500 ms |
| BASS MOTION | GLIDE, 0 to 500 ms | RELEASE, 5 to 2000 ms | DRIVE, 1 to 10 | SUB, 0 to 100 |

The bass sound has no LFO of its own: to move its filter, route LFO 1 or LFO 2 to BASS. BASS MOTION shows the
glide (how a note slides up from the one before) above the release (how the note falls away), and the drive's
curve with the sub beside them.

OCT- and OCT+ move the bass line an octave, from -1 to +1.

### Pads

![The PADS view: the dub stab sound, the dub offbeat pattern, F MIN9](../img/pads.png "PADS")

Chord stabs and pads. The white keys pick one of 16 two-bar chord patterns, the black keys their variations. PRESET
picks one of 10 sounds: dub stab, analog, rave, deep pad, glass, hollow, velvet pad, omni piano, dark keys and
jv choir. ENV opens PAD ENV.

| Page | K1 | K2 | K3 | K4 |
| --- | --- | --- | --- | --- |
| PADS (the view) | CUT, 60 Hz to 12 kHz | DRIVE, 1 to 10 | RELEASE, 20 to 4000 ms | LFO depth, OFF to 6 octaves |
| PAD OSC | WAVES, pairs from SAW SAW to SIN SQR | SYNC, OFF to 8x | SUB, 0 to 100 | DRIFT, 0 to 40 cents |
| PAD FILTER | CUT, 60 Hz to 12 kHz | REZ, 0.5 to 12 | ENV, OFF to 6 octaves | DECAY, 10 to 3000 ms |
| PAD ENV | ATTACK, 1 to 2000 ms | DECAY, 20 to 4000 ms | SUSTAIN, 0 to 100 | RELEASE, 20 to 4000 ms |
| PAD MOTION | NOTCH, OFF or 100 Hz to 8 kHz | NOISE, OFF to 3 octaves | RATE, 0.1 to 12 | VEL, 0 to 100 |
| PAD LFO | WAVE: sine, tri, saw up, saw down, square, random | RATE, 4 BAR to 1/16 | DEPTH, OFF to 6 octaves | RESTART, BAR or CHORD |

OCT- and OCT+ move the pads an octave, from -2 to +1.

### SFX

![The SFX view on LASER: CUT 5.0k, PITCH 0 ST, DELAY 55, SWEEP -36 ST](../img/sfx.png "SFX")

The white keys pick one of 16 effects, each a two-bar pattern: wheel up, dub siren, wail, yelp, laser, pew, riser,
bomb drop, air horn, alarm, bleeps, rewind, vinyl, gunshot, ufo and sonar. The black keys pick variations. The
knobs edit the sound of the effect playing. SFX has its own compressor and its own delay, apart from the shared
effects. ENV opens SFX ENV.

| Page | K1 | K2 | K3 | K4 |
| --- | --- | --- | --- | --- |
| SFX (the view) | CUT, 60 Hz to 9 kHz | PITCH, -24 to +24 ST | DELAY, its own delay's mix, 0 to 100 | SWEEP, -48 to +48 ST |
| SFX OSC | SHAPE, TRI to SAW to PULSE | TUNE, -24 to +48 ST | NOISE, 0 to 100 | CRACKLE, 0 to 100 |
| SFX MOTION | WAVE: sqr lo-hi, sine, tri, saw up, saw down, random | RATE, 0.1 to 30 | DEPTH, 0 to 24 ST | SWEEP, -48 to +48 ST |
| SFX TONE | CUT, 60 Hz to 9 kHz | REZ, 0.5 to 10 | DRIVE, 1 to 10 | TILT, -100 to +100 |
| SFX ENV | ATTACK, 0.5 to 2000 ms | RELEASE, 10 to 4000 ms | F ENV, OFF to 6 octaves | F DECAY, 10 to 3000 ms |
| SFX COMP | THRESH, -40 to 0 dB | RATIO, 1:1 to 20:1 | ATTACK, 0.1 to 100 ms | RELEASE, 10 to 1000 ms |
| SFX DELAY | TIME, 1/32 to 1/4 | REPEATS, 0 to 100 | TONE (hold OCT-: LOW CUT) | MIX, 0 to 100 |

OCT- and OCT+ move PITCH by 12 semitones, within -24 to +24.

### Mix

![The MIX DELAY page: the delay sends of the five strips](../img/mix.png "MIX DELAY")

Five strips, in this order: BRK1, BRK2, BASS, SFX, PADS. The four knobs work four strips at a time: strips 1 to 4,
or tap SEL for strips 2 to 5. White keys 1 to 5 mute and unmute the five strips. A key is lit while its strip is
heard. A muted strip's sends go quiet too.

| Page | What K1 to K4 set |
| --- | --- |
| MIX | Each strip's level. |
| MIX DELAY | Each strip's send to the delay, 0 to 100. |
| MIX REVERB | Each strip's send to the reverb, 0 to 100. |
| MIX MOD | Each strip's send to the mod effect, 0 to 100. |

### FX: master, tone, delay, reverb and mod

![The MASTER page: COMP 31, PUMP 5.7 dB, REL 72 ms, LEVEL -1.4 dB](../img/master.png "MASTER")
![The REVERB page on STUDIO M: SIZE 93, DECAY 58, TONE 53, DAMP 9](../img/reverb.png "REVERB")

FX opens the effects. The first page, FX, shows the effects at work. Its knobs work MASTER, and PRESET there picks
the reverb type. Turn ALGORITHM for the other pages.

| Page | K1 | K2 | K3 | K4 |
| --- | --- | --- | --- | --- |
| MASTER | COMP, 0 to 100 | PUMP, OFF to 24 dB | RELEASE, the pump's release | LEVEL into the limiter, OFF to about +6 dB |
| DUCK | SC HPF, OFF or 30 to 300 Hz | SNARE, 0 to 100 | SPLIT, 60 to 300 Hz | SOFTEN, OFF to 6 dB |
| TONE | LOW, -12 to +12 dB | MID, -12 to +12 dB | HIGH, -12 to +12 dB | TAPE, the colour's amount, OFF to 100 |
| DELAY | TIME, 1/32 to 1/4, with dotted and triplet times | REPEATS, 0 to 100 | TONE, 800 Hz to about 19 kHz (hold OCT-: LOW CUT) | WIDTH, 0 to 100 |
| REVERB | SIZE | DECAY (MOTION on plate) | TONE | DAMP |
| MOD | Four knobs that depend on the effect: see below | | | |

The pump ducks the bass and the pads on every beat. The delay and reverb tails are not ducked.

SELECT on MASTER or DUCK picks what the pump follows:

- KICK>BASS: Break 1's kicks duck the bass.
- HITS>BASS: its kicks and its snares duck the bass. SNARE sets how much of PUMP the snares get.
- SPLIT>BASS: the kicks duck only the bass below SPLIT, the snares only the bass above it. The bass keeps its body
  and its growl except where each drum lives.
- KICK>ALL: the kicks duck the bass and the pads.
- BEAT>ALL: every beat of the clock ducks the bass and the pads.

DUCK's other two knobs work in every mode:

- SC HPF high-passes what the compressor listens to, not what you hear. With it on, the bass no longer pulls the
  compressor down, so a snare that lands on a bass note keeps its crack. Start at about 100 to 150 Hz.
- SOFTEN pulls down only the bass's own attacks, for about 25 ms, where a kick or a snare lands. It is subtler than
  the pump.

Hold OCT- (SHIFT) and turn TONE on DELAY, or on SFX DELAY, for LOW CUT: a high-pass on what goes into that delay,
OFF (20 Hz) to 8 kHz, about 150 Hz at first. It keeps the kick and the bass out of the echoes, so the repeats stay
thin as they build, the dub way. TONE alone is the repeats' low-pass, as before. Presets keep both delays' LOW CUT.

On TONE, PRESET picks the colour type: off, tape or sampler. On REVERB, PRESET picks one of 11 reverbs: plate,
room, studio S, studio M, studio L, hall, half echo, space echo, chaos echo, one echo and lush. On MOD, PRESET
picks chorus (RATE, DEPTH, FEEDBACK, WIDTH), phaser (FREQ, DEPTH, RATE, FEEDBACK) or lofi (RATE, BITS, SMOOTH,
WIDTH). The reverb and mod knobs run from 0 to 100.

### LFO

![The LFO OUT page on the slow riser preset: ROUTE BRK 1, DEPTH 2.0 OCT, CUT 283, REZ 5.0](../img/lfo.png "LFO OUT")

Two LFOs, LFO 1 and LFO 2, the same as each other. Each is three stages locked to the clock, each stage with its own
rate, shape and length, and each LFO has its own ROUTE, DEPTH, CUT, REZ and preset. LFO opens the section; the view
shows the cycle and where it is now, and its knobs work the OUT page.

Tap SEL to switch between LFO 1 and LFO 2. The page title starts with the one you are editing (LFO 1, LFO 1 OUT,
LFO 1 STAGE 1, and so on), the line under it reads LFO 1 TO BASS or LFO 2 TO BRK 1, and SEL stays lit while LFO 2 is
on screen. Hold SEL and turn PRESET to pick one of 10 presets for the LFO on screen: speed up, speed up 2, slow
riser, faster still, slow down, wub to trip, triplet roll, neuro switch, end fill and half-time.

| Page | K1 | K2 | K3 | K4 |
| --- | --- | --- | --- | --- |
| LFO 1 OUT, LFO 2 OUT | ROUTE: BASS, BRK 1, BRK 2, DRUMS (both breaks), PADS or NONE | DEPTH, OFF to 6 octaves | CUT, 40 Hz to 9 kHz | REZ, up to 12 |
| STAGE 1, 2, 3 | RATE, 8 BAR to 1/32 | SHAPE: sine, tri, square, saw up, saw down, flat | LENGTH, 1 to 128 sixteenths | SPAN: AS SET, 2, 4, 8, 16 or 32 BARS |

On the bass, an LFO moves the bass sound's filter, and CUT and REZ are that sound's. On the pads, it moves the
pads' filter. On a break, it moves a low-pass filter of its own, from CUT up DEPTH octaves. With DEPTH OFF, that
filter stays at CUT and REZ. With ROUTE set to NONE, that LFO and any break filter it owned are completely off.

Both LFOs can go to the same place: their movements add, in octaves. Two LFOs of 1 octave each on the bass open its
filter up to 2 octaves when both are at the top. When both are routed to the same break, its low-pass uses the CUT
and REZ of LFO 1; LFO 2's CUT and REZ apply only where LFO 2 is the one routed there. A common split is LFO 1 on the
pads or a break and LFO 2 on the bass.

### Scenes

![The scenes page: slot 3 just stored, slots 1 to 8 below](../img/scenes.png "The scenes page (PRESET)")

Eight slots, each holding a whole setup: every part's keys, levels, sends and mutes, the sounds as you edited
them, the effects, the master, both LFOs, the break settings and the tempo. The break bank is not part of a scene.

SAVE opens the page, titled PRESET. Press SAVE again, HOME or another section's button to go back.

- **Load:** press white key 1 to 8, or turn PRESET to pick a slot and tap SEL. Stopped, it loads at once. Playing,
  it loads at the next bar line set by LOAD on the GLO page (every 1, 2 or 4 bars). The screen counts down to it.
- **Store:** hold SAVE and press white key 1 to 8, from any page. Or hold SAVE alone for a second to store in the
  slot picked. While playing, the scene is taken at once and written when the clock stops, because writing to
  flash interrupts the sound for a moment. The screen says STORES AT STOP.

The keys show which slots hold a scene. The one playing blinks, and one waiting to load blinks fast. An empty
slot says EMPTY. If a setup is too large to store, the screen says TOO MANY CHANGES.

### Clock (GLO)

![The GLOBAL page: 168 BPM, internal clock, presets load at 2 bars](../img/clock.png "GLOBAL")

GLO opens two pages.

| Page | K1 | K2 | K3 | K4 |
| --- | --- | --- | --- | --- |
| GLOBAL | CLOCK: INT or SYNC | TEMPO, 40 to 250 BPM (INT only) | LOAD: 1 BAR, 2 BARS or 4 BARS, when scenes load | Nothing |
| SYSTEM | FACTORY: turn right to arm | CPU, shown only | XRUNS, shown only | CONFIRM: turn while armed |

To go back to the factory settings, open SYSTEM, turn K1 right so it reads ARMED, then turn K4. Leaving the page
disarms it. Your scenes stay.

### Settings kept

Breakage keeps every setting in its flash by itself, a few seconds after the clock stops, if anything
changed. At the next power-on it comes back as you left it. Hold HOME while switching on to start with the factory
settings instead.

---

## Playing live

**Tap to switch on the bar.** Tap a white key and that pattern alone plays from the next bar line. The key blinks
while it plays. While the clock is stopped, the change happens at once. Breaks switch on any bar line. The bass,
pads and SFX play two-bar lines, so they switch every other bar line.

**Hold to chain.** Hold one key and press others in the same row. All of them are now set. At each bar line the
part moves to the next set key, left to right, and round again. Two keys go back and forth. The next single tap
replaces the chain with that one key.

**Add or take out one key.** Hold OCT- and tap a key. It joins the chain, or leaves it, and the rest stay.

**Clear a part.** Tap the only lit key again. When you let go, no key is set and the part rests. The bass, pads
and SFX go silent at once. A break stops at the next bar line.

**Variations.** The black keys work the same way for variations. With no black key set, the part plays its
original.

**Break 2.** Press ARP to reach Break 2 in one press, pick a break, and set its level on home with K3. Press ARP
again for home.

**Mutes and levels.** On MIX, white keys 1 to 5 mute and unmute the strips at once. On home, K2 to K4 set the
bass and the two breaks.

**Scenes.** Store a setup in a slot, build another, then load the first back on the bar (see [Scenes](#scenes)). Set LOAD on
GLO to 2 or 4 bars to land changes on a phrase.

---

## Clock and MIDI

Breakage runs on one clock, either its own or your DAW's. Choose with K1 CLOCK on the GLO page. It starts on the
internal clock at power-on.

**Internal (INT).** The tempo is K1 on home, or K2 on GLO, from 40 to 250 BPM. It starts at 168 BPM. PLAY starts
from bar 1 and stops. Incoming MIDI clock is ignored.

**SYNC.** Breakage follows MIDI clock, 24 ticks a beat, from USB. The platform also reads the FM-1's TRS MIDI
input. It responds to:

- **Clock:** sets the tempo. Big changes are taken at once, small ones smoothed.
- **Start:** the next clock tick is bar 1, beat 1.
- **Stop:** stops.
- **Continue:** goes on from where it stopped.
- **No clock for half a second:** treated as a Stop.

On SYNC, PLAY says THE DAW STARTS and the tempo knob says TEMPO FROM DAW. The home page shows SYNC, and NO CLK if
no clock has arrived. Set your DAW to send MIDI clock to the FM-1's port, and press play in the DAW.

**What it sends.** Breakage sends no MIDI: no notes and no clock. Notes coming in are ignored. Over USB it answers
the system-exclusive commands of its own tools (see [Presets over USB](#presets-over-usb)). The FM-1 is also a USB audio device, named
BREAKAGE FM-1, so you can record what it plays on the computer.

---

## Own breaks

Every break is cut to one bar and fitted to 170 BPM, then divided into 16 slices for the variations and the pitch
steps. Start each loop on the first beat and end it cleanly on the next first beat. A bank holds 16 breaks, one
for each white key.

### In the browser

1. Open the [emulator](../emu/) and switch it on. It loads the demo breaks.
2. Drop up to 16 loops on the drop zone, or choose them. WAV, MP3 and FLAC work; AIFF works where your browser can
  decode it.
3. They go on the white keys from key 1 up. Each is cut to one bar: a loop of 2, 4 or 8 bars is detected from its
  length, and its first bar is used. It is then normalised and fitted to 170 BPM. Keys you didn't fill keep the
  breaks that were there.
4. Press PLAY.
5. Press "Download this bank (.brkb)" to save the bank. "Back to the demo breaks" puts the demo bank back.

Your files stay on your computer. Nothing is uploaded.

### On the FM-1

Use `tools/breakage_bank.py` from a copy of the Breakage repository. WAV files need nothing more. Other formats
(MP3, AIFF, FLAC, M4A) need macOS's `afconvert` or `ffmpeg`.

Build a bank from a folder of loops. They go on keys 1 to 16 in file name order; with fewer than 16, they repeat
to fill the keys. Each break's name is its file name, up to 15 characters.

```
python3 tools/breakage_bank.py build ~/my-breaks -o work/my.brkb
python3 tools/breakage_bank.py inspect work/my.brkb
```

`inspect` checks the bank and lists its 16 slots. Then upload it with the FM-1 connected by USB:

```
uv run --with mido --with python-rtmidi python tools/breakage_bank.py push work/my.brkb
```

The FM-1 shows LOADING BREAK BANK with a percentage, then plays from the new bank. A bank you downloaded from the
emulator uploads the same way. On SYNC, stop the DAW first: while its clock runs, the FM-1 refuses the upload and
says STOP DAW TO LOAD BREAKS. The internal clock is stopped for you.

For more control, write a JSON manifest. Each entry names a slot, a name and a file, and either how many bars the
file has and which one to use, or an exact start and length in seconds:

```
{"slot": 5, "name": "my break", "file": "/path/to/loop.wav", "bars": 2, "bar": 1}
{"slot": 6, "name": "from a track", "file": "/path/to/track.wav", "start_s": 12.42, "dur_s": 1.742}
```

`python3 tools/breakage_bank.py setup` walks you through building a bank, including curated packs of free breaks
(classic, gen2, hybrid). It asks before it downloads anything. `python3 tools/breakage_bank.py list-packs` lists
them.

---

## Presets over USB

`tools/breakage_preset.py` saves every setting on the FM-1 to a file on your computer, and puts it back. It is the
same set of settings a scene holds.

```
uv run --with mido --with python-rtmidi python tools/breakage_preset.py save NAME
uv run --with mido --with python-rtmidi python tools/breakage_preset.py load NAME
```

`save` writes `app/presets/NAME.json`. `load` takes a name or a path to a .json file. The FM-1 checks that the whole
preset arrived and refuses it otherwise, with nothing changed. A preset from an earlier Breakage still loads in a
later one.

`tools/breakage_ctl.py` drives the FM-1 from the terminal. Its `state` command reports the break, the knobs, the
clock and more. The top of the file lists its other commands.

```
uv run --with mido --with python-rtmidi python tools/breakage_ctl.py state
```

---

## Troubleshooting

**No sound.** Turn MASTER up. Press PLAY. On SYNC, start the DAW. On home, check that the tiles don't say OFF,
MUTE or REST, and that the levels aren't off.

**PLAY says THE DAW STARTS.** The clock is on SYNC. Start your DAW, or set CLOCK to INT on the GLO page.

**Home says NO CLK.** The clock is on SYNC and no MIDI clock is arriving. Set the DAW to send clock to the FM-1,
or switch to INT.

**The breaks are called synth 1 to synth 16.** No break bank is loaded. Load one (see [Own breaks](#own-breaks)).

**STOP DAW TO LOAD BREAKS.** Stop the DAW's transport, then upload again.

**A scene says EMPTY.** Nothing is stored in that slot yet.

**The installer doesn't find the FM-1.** Use Chrome or Edge, allow MIDI when asked, use a USB data cable
connected directly, and close other programs and tabs that use the FM-1's MIDI port.

**The FM-1 doesn't start after an install.** Use "Back to the stock firmware" on the installer page, or
felucca-bsp's recovery tools, linked from the same page.

**The settings are in a bad state.** Hold HOME while switching on to start with the factory settings, or use
FACTORY on the GLO page's SYSTEM screen.

**The emulator refused the bank.** Try other files. A file the browser can't read is skipped and named.

**Clicks or dropouts.** The SYSTEM page on GLO shows the CPU load and the count of audio dropouts (XRUNS).

---

## Credits

Breakage is built on fm1-base by Charles Vestal and felucca-bsp by Leo Kuroshita. The site's typeface is Barlow
Semi Condensed, under the SIL Open Font License. Breakage is released under the MPL-2.0 licence.

Breakage is not affiliated with or endorsed by M-VAVE. Installing third-party firmware is at your own risk.
