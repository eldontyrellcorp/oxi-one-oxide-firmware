# OXIDE: custom firmware for the OXI ONE (MK1)

OXIDE is an alternative firmware for the **OXI ONE MK1** hardware sequencer. It is built on the
[OXI ONE MK1 SDK](https://github.com/OXI-Instruments/OXI-ONE-MK1-SDK) and turns the unit into an 8-track
step sequencer with six track modes (mono, poly, chord, multitrack, stochastic, matriceal), an arpeggiator,
an LFO, live recording, per-track clock division, a song arranger, 20 named projects, and 10 levels of undo and redo.

> **This is unofficial, community firmware. It is not made, endorsed or supported by OXI Instruments.**
> It has full control of the hardware. You can always go back to the official firmware through the bootloader
> (see [Going back to the official firmware](#going-back-to-the-official-firmware)). Read
> [Safety, and what OXIDE writes to flash](#safety-and-what-oxide-writes-to-flash) before you install it.
> The official firmware is **not** included in this repository.

| | |
|---|---|
| Hardware | OXI ONE **MK1** only (the MKII has different hardware) |
| Version | OXIDE 2.6 (shown in the Config menu as `OXIDE2.6`) |
| Size | about 130 KB of the unit's flash |
| Language | C (GNU C11), no RTOS, no dynamic memory |
| Tests | host-side unit tests for the engine, the saved-project format, undo and Euclid (see [Development](#development)) |

![The main screen](docs/screens/1_normal.png)

*(Screens in this document are renders from the PC preview tool in `preview/`, which runs the real drawing code. They
are not photos of the unit.)*

---

## Contents

1. [Features at a glance](#features-at-a-glance)
2. [Install](#install)
3. [Quick start](#quick-start)
4. [The screen](#the-screen)
5. [Controls reference](#controls-reference)
6. [Editing steps](#editing-steps)
7. [Track modes](#track-modes) (Drift, Saga, Domino, Chord, Multitrack, Stochastic, Matriceal)
   - [Ratchets, locks, bank and program, humanize, swing and CV modulation](#ratchets-locks-bank-and-program-humanize-track-swing-and-cv-modulation)
8. [Keyboard, Preview and Hold](#keyboard-preview-and-hold)
9. [Arpeggiator](#arpeggiator)
10. [LFO](#lfo)
11. [Record](#record)
12. [Clock division](#clock-division)
13. [Clock and sync](#clock-and-sync)
14. [Arranger (song mode)](#arranger-song-mode), [Patterns](#patterns), [Modulation lanes](#modulation-lanes) and [Harmonizer](#harmonizer)
15. [Perform page](#perform-page)
16. [Undo and redo](#undo-and-redo)
17. [Projects: save, load, delete](#projects-save-load-delete)
18. [Config menu](#config-menu)
19. [Outputs: MIDI, CV, gates, clock](#outputs-midi-cv-gates-clock)
20. [Safety, and what OXIDE writes to flash](#safety-and-what-oxide-writes-to-flash)
21. [Saved project format](#saved-project-format)
22. [Development](#development)
23. [Troubleshooting](#troubleshooting)
24. [Limits and not done yet](#limits-and-not-done-yet)
25. [Credits and licence](#credits-and-licence)

---

## Features at a glance

- **8 tracks**, each up to **64 steps** (4 pages of 16) with its own length, direction (forward, reverse,
  ping-pong, random), MIDI channel, mode, arpeggiator, LFO and clock division. Tracks of different lengths or
  divisions drift against each other.
- A step holds up to **8 notes** (all 8 lanes of a Multitrack can hit together), a velocity, a gate length (up to 4 steps, so notes can be tied) and a probability or **trig condition** (1:2, 1ST, PRE, NEI, FILL...).
- **Six track modes**, chosen per track like on the official firmware: **Mono** (default), **Poly**, **Chord**,
  **Multitrack** (a drum machine with 8 lanes), **Stochastic** (evolving, probabilistic melodies) and **Matriceal**
  (five 4x4 matrices of different lengths and speeds).
- **Live play and recording:** Keyboard view with scale-quantised pads, Preview, Hold (latch), and **Rec** for pads
  or a MIDI keyboard.
- **Arpeggiator** (6 patterns, 6 rates, 1-4 octaves, length in steps) and **LFO** (6 shapes; targets a MIDI CC, velocity,
  gate length, arp speed or chord strum), per track.
- **Song arranger:** up to 32 sections with per-section bars, track mutes, pattern page, **transpose**, and **jump** (loop or reorder), and a song can **play once**.
- **Bank select and program change** per track, sent once whenever the transport starts (so the right sound is called up when you play a pattern or a song).
- **Per-step ratchets** (2-4 hits, flat, louder or softer) and **parameter locks** (a control change value per step), **humanize** (timing and velocity),
  **swing per track**, per-step **micro-timing** (±12 ticks of 1/384 note), and CV outputs that can carry a track's **LFO or step locks** instead of its pitch.
- **32 modulation lanes** (4 per track): independent looping rows of up to 128 values, each with its own length and speed, sent as CC, pitch bend, aftertouch or program change, to a CV output, and into up to two internal parameters (velocity, gate, probability, transpose, arp, LFO, chord type); stored per pattern, drawn on the pads or recorded from an encoder.
- **Perform page** (Shift + Mod): per-track performance mutes and solo, pattern launch queued to the next bar, held note repeat, half/double speed, reverse, transpose pads, a row of eight effect pads (Kill, Latch, Accent/Fade, Scatter, Snapshot, Swing, Tape stop, Pattern jump), a per-track play/stop cycle row, a per-track random-play row and four macro encoders (transpose, gate, density, humanize); nothing is written to the steps or saved.
- **Grid page** (Config > GRID): the pads and encoders as a MIDI grid controller on channel 16 (USB and Bluetooth) for a computer, norns or Max, with LED feedback from the host; see [Grid page](#grid-page).
- **Harmonizer:** a track's notes snap to the chord another track played last (set per track in the Config menu).
- **20 named projects** with an on-screen pad keyboard for naming, and **delete** (a project may use two flash sectors).
- **Repeat and accumulator** per step (Mono, Chord, Poly): a step can fire up to 8 times over up to 8 steps, and can climb or fall along the scale each time it plays.
- **Multi lanes:** mute, solo, own length (polyrhythms) and level per lane.
- **Play from a MIDI keyboard**, and **back up and restore projects** from the OXIDE Installer.
- **Domino tracks:** a trigger layer driving a separate note sequence.
- **Saga tracks:** stages that each last as long as you like.
- **Drift tracks:** generative ambient music on 8 MIDI channels.
- **10 levels of undo and redo.**
- Euclidean pattern generator (one rhythm per lane in Multi), range fill, single-step and page copy/paste, page duplicate, transpose (track or page).
- **Random fill** with adjustable density, lanes per step (Multi) and velocity range (hold Random + encoders).
- Scale quantisation (12 scales, any root), swing, **internal / MIDI / jack (4 or 24 PPQN)** clock, configurable
  clock-out rate and MIDI clock/start-stop output.
- **CV and gate on all 8 outputs** (1 V/oct pitch; 5 V or 10 V gates), MIDI out on USB and TRS, and a **CV/Gate assignment page** like the original firmware's: every output picks its source track and its mode (pitch, velocity, envelope, modulation; gate, trigger, clock, accent, threshold).

---

## Install

### The easy way: OXIDE Installer (Windows, macOS and Linux)

Download **OXIDE-Installer-windows.exe** (Windows), **OXIDE-Installer-macos-arm64.zip** (Macs with an Apple chip) or
**OXIDE-Installer-macos-intel.zip** (Intel Macs), or **OXIDE-Installer-x86_64.AppImage** (Linux) from the
[latest release](https://github.com/eldontyrellcorp/oxi-one-oxide-firmware/releases/latest) and run it (on Linux, make it executable first:
`chmod +x OXIDE-Installer-x86_64.AppImage`, or tick "Allow executing file as program" in the file's Properties; downloads lose that flag, and without it double-clicking does nothing. If it still doesn't open on a recent Ubuntu or Debian, run `sudo apt install libfuse2`). It finds the newest OXIDE release on GitHub (older ones are in the drop-down),
downloads it, checks its checksum, and uploads it to your OXI ONE:

1. Switch the OXI ONE off, connect it by USB, hold **Mute** and switch it on (the screen stays blank).
2. When the installer shows green ("found in bootloader mode"), press **Install on my OXI ONE** and confirm.
3. Wait for "Done". The unit restarts into OXIDE. To go back to the official firmware, install its update with the OXI app.

It uses the same update channel as the official updates (the SDK's bootloader protocol) and nothing else: it never
touches the bootloader or your projects. **Use a file...** installs a `.syx`/`.bin` you built yourself. Windows may show a
SmartScreen warning because the program is not code-signed (More info, then Run anyway); the source is in `installer/`.
On a Mac, unzip it and right-click **OXIDE Installer** and choose Open the first time (the app is not signed or notarized, so a double-click is refused);
if macOS still says it is damaged, run `xattr -dr com.apple.quarantine "OXIDE-Installer.app"` in Terminal. The macOS builds have not been tested on a real Mac yet.
The AppImage runs on any 64-bit Linux distribution with glibc 2.35 or newer (Ubuntu 22.04+, Debian 12+, Fedora, Arch, ...);
there is also a plain binary, `OXIDE-Installer-linux`, and older systems can run it from source (below).
Without the window: `python3 installer/oxide_installer.py --cli` (installs the latest) or `--list`, `--check FILE`; `--cli-bt` installs the latest Bluetooth chip updater and `--check-bt ZIP` checks one.
Run it from source with Python 3.9+, Tk, and `pip install -r installer/requirements.txt` (on Linux, `amidi` from
alsa-utils is used when present). Tests: `python3 installer/test_core.py FIRMWARE.syx FIRMWARE.bin`, and
`python3 installer/test_backup.py test/backup_pipe` (built as under [Development](#development)).

### Building it yourself

#### What you need

- An OXI ONE **MK1** and a USB data cable (a charge-only cable will not work).
- The [Arm GNU Toolchain](https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads) (`arm-none-eabi-gcc`).
- CMake 3.20 or newer, Python 3, and `python-rtmidi` (`pip install -r sdk/tools/requirements.txt`) for the upload tool.
- The OXI ONE MK1 SDK **checked out next to this repository as `sdk/`, with its submodules**.

#### Get the code

```sh
mkdir oxi && cd oxi
git clone --recursive https://github.com/OXI-Instruments/OXI-ONE-MK1-SDK sdk
git clone https://github.com/eldontyrellcorp/oxi-one-oxide-firmware firmware
cd firmware
```

The build expects the SDK at `../sdk` (change it with `-DOXI_ONE_SDK_DIR=/path/to/sdk`).

#### Build

```sh
export ARM_TOOLCHAIN_DIR=/path/to/arm-gnu-toolchain   # not needed if arm-none-eabi-gcc is on your PATH
cmake -S . -B build -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build --parallel
```

The result is `build/oxide.bin`. `-DOXIDE_DEBUG=OFF` builds without the SDK's USB debug interface (the default build has it,
for development).

#### Flash

1. Switch the OXI ONE **off**, hold **Mute**, switch it **on**. The display stays blank and a USB MIDI port called
   **OXI ONE FW Update** appears.
2. Run `./flash.sh` (it builds, waits for that port, then uploads), or `./flash.sh --no-build` to upload what you
   already built. The unit restarts into OXIDE.

On **Linux** the SDK's own uploader can fail ("MIDI output buffer overrun"). `tools/oxi_flash_raw.py` does the same upload
through ALSA's raw MIDI device and blocks instead of overflowing:

```sh
python3 -I tools/oxi_flash_raw.py build/oxide.bin
```

#### Going back to the official firmware

Bootloader mode works whatever firmware is installed, so a bad build can always be replaced. Put the unit in bootloader mode
(as above) and upload the official update file with `python3 ../sdk/tools/oxi_one_upload.py upload <official>.syx`.
Your official projects are not touched by either firmware switch (see the flash section below).

---

## Quick start

1. Select a track with **SEQ 1-4** (hold **Shift** for tracks 5-8).
2. Tap pads to put notes on steps: the 16 columns are 16 steps, the 8 rows are scale degrees (the top row is highest).
3. Press **Play**. Hold a pad and turn **Enc 1 / 3 / 4** for that step's velocity, gate length and probability.
4. **Shift + Back** opens the **Config** menu: set the track's **mode**, MIDI channels, clock source and more.
5. Tap **Arp** to arpeggiate, **LFO** to modulate, or press **Keyboard** and **Rec** to play notes in live.
6. **Save** names the project and stores it; **Load** brings it back.

---

## The screen

![A step being held](docs/screens/3_step_held.png)

- **Header:** the selected track (`T1`), play/stop, tempo, the track's **mode** (MONO, POLY, CHORD, MULTI, STOCH, MATRIX, DOMINO),
  and eight small boxes for the tracks (solid = selected, a dash = muted). The clock source is shown by the **Sync** LED
  (lit when the clock is external) and in Config or on the Shift + Division screen.
- **Overview:** the whole selected track at a glance (notes by pitch, up to 8 per step), the playhead, and a bar under
  the 16 steps currently on the pads. In Matriceal mode it shows the five matrices instead.
- **Info line:** scale and page, or the held step's notes, or the Euclid pattern, or `SONG 2/4  BAR 3/4` while a song plays.
  Messages ("TRANSPOSE +1", "ARP ON", "SAVED 03 ACID") appear here too.
- **Four cells,** one per encoder, always showing what that encoder does *right now*. They change with the context:
  velocity / low note / gate / direction normally; velocity / note / gate / probability while a step is held;
  BPM / swing / scale / root with Shift; hits / length / rotation / direction (Multi: lane) in Euclid mode; the arp's, LFO's, division's
  or sync settings while those buttons are held. Turning an encoder also shows its value large for a moment.
- **Yes/no boxes** (Enc 1 push = yes, Back = no) for clearing a track, loading or deleting a project, duplicating a page,
  and switching the gates to 10 V.

![Shift page](docs/screens/2_shift.png)

---

## Controls reference

`Hold` = keep pressed while doing the next thing. `Tap` = press and release.

### Everywhere

| Control | Action |
|---|---|
| **Play** / **Stop** | Play continues from where it stopped; **Shift + Play** restarts from the beginning. **Stop** twice rewinds |
| **SEQ 1-4** | Select tracks 1-4. **Shift + SEQ 1-4** selects tracks 5-8 (the selected track's bar LED blinks while it is one of 5-8) |
| **Mute** + SEQ 1-4 | Mute or unmute that track (with Shift for 5-8). Muting stops its notes |
| **16 / 32 / 48 / 64** | View that page of 16 steps |
| Hold **End** + 16 / 32 / 48 / 64 | Set the track length (the LEDs show the current length while End is held) |
| **Shift + Enc 1 / 2 / 3 / 4** | Tempo / swing (50-75 %) / scale / root |
| **Shift + Back** | Open the Config menu. **Back** closes it |
| **Save**, **Load** | Open the save dialog / the project list |
| **Undo**, **Shift + Undo** | Undo / redo (10 levels each way) |

### Step editing (the step view)

| Control | Action |
|---|---|
| Pad tap | Add or remove that note on that step (the note is previewed, see [Preview](#keyboard-preview-and-hold)) |
| Hold a pad, tap another pad **in the same row** | Range fill: every step between the two gets that note (on the page you are viewing). If the note is already on both ends, the whole run is cleared. Existing steps keep their settings |
| Hold a pad, turn **Enc 1 / 2 / 3 / 4** | That step's velocity / **ratchet** / gate length / probability or **trig condition** (Enc 2 scrolls the rows only when no step is held) |
| Hold a pad, **Shift** + **Enc 1** | That step's **lock**: a control change value sent when the step plays (OFF, then 64, up and down in twos). Works on empty steps too |
| Hold a pad, **Shift** + **Enc 2** | That step's **micro-timing** (TIME): start the step earlier or later than its grid line, -12 to +12 ticks |
| **Enc 1 / 3 / 4** | New-note velocity / gate length / track direction (FWD, REV, PING, RAND) |
| **Enc 2** (push = reset) | Scroll the pad rows one scale degree per click; hold **Mod** to jump an octave. The cell shows the note of the bottom pad |
| **Shift + Up / Down** | Transpose the whole track +1 / -1 semitone |
| **Shift + Right / Left** | Transpose +1 / -1 octave. Refused ("OUT OF RANGE") if any note would leave 0-127 |
| Hold **Mod** + arrows | Same transposes, but only the 16 steps of the page you are viewing |
| **Copy**, **Paste** | Copy the track / paste onto the selected track |
| Hold a step + **Copy**, **Paste** | Mono, Chord, Poly: copy that one step with all its settings (notes, velocity, gate, probability, ratchet, timing, lock, repeat, accumulator) / paste it over the held step, **at the pitch of the pad you press** (a chord or several notes move together, by scale rows). Either order works (hold the step and press the button, or hold the button and tap the step). Works across pages and tracks; Undo reverses it. The whole-track Copy and Paste act when the button is let go |
| **Shift + Copy**, **Shift + Paste** | Copy the 16 steps on the pads (a page) / paste them onto the page you are viewing, on any track. The page clipboard is separate from the track clipboard |
| **Shift + Init** (x2) | Duplicate: copy the viewed page onto the next one and lengthen the track to include it. Asks first if that page has notes |
| **Init** | Clear the track (asks first; Undo brings it back) |
| **Random** | Tap: fill the track with random notes in the scale, or random lanes in Multi (in Matrix mode: re-roll the selected matrix; in Stoch mode: re-roll from the track's stochastic settings) |
| **Hold Random** + encoders | Set what the next tap draws (Mono, Poly, Chord, Multi): **Enc 1** density (AUTO = 35-64 %, or 0-100 %), **Enc 2** most lanes per step, 1-8 (Multi only), **Enc 3 / 4** lowest / highest velocity. Letting go after turning does not roll. Shared by all tracks, not saved |
| **Shift + Random** | Euclidean mode on/off (see below) |

### The performance buttons

| Button | Action |
|---|---|
| **Keyboard** | Pads become a live keyboard / back to step view |
| **Shift + Keyboard** | Preview on/off |
| **Arp** | Tap: arp on/off for the track. Hold + encoders: edit it |
| **Shift + Arp** | Hold (latch) on/off |
| **LFO** | Tap: LFO on/off for the track. Hold + encoders: edit it |
| **Rec** | Arm/disarm live recording (with a count-in if REC COUNT is set, see [Record](#record)) |
| **Division** | Hold + Enc 1: the track's clock division |
| **Shift + Division** | Hold + encoders: clock source and sync options |
| **Arranger** | Open/close the song editor |

### Euclidean mode (Shift + Random)

![Euclidean mode](docs/screens/4_euclid.png)

Outside Multi, entering it replaces the track's notes with E(hits, steps), using the track's first note or the scale root. **Enc 1** sets
hits, **Enc 2** steps (1-64, repeated across the track), **Enc 3** rotation; tapping a pad sets the pitch. The Random
button's second LED lights while it is on. Undo restores the old notes. Switching track or undoing leaves the mode.

**In a Multi track** each lane gets its own rhythm, and the other lanes are left alone. **Enc 4** or a tap on a pad row picks the
lane; **Enc 1-3** set its hits, steps and rotation. Entering the mode or picking a lane changes nothing: the lane is rewritten
when you turn Enc 1-3 (one Undo level per lane). The rhythms are not saved as settings, only the notes they made.

---

## Editing steps

The 16 x 8 pads show one page (16 steps) of the selected track and 8 scale degrees. A pad tap toggles a note;
holding a pad and turning an encoder edits that step. Pad brightness follows velocity; the scale's root rows have a
faint marker, beat columns have a dim marker, and the playhead column lights white.

- **Gate length** (hold a step, **Enc 3**) is in ticks (96 per quarter note, 24 per step) from 1 to 96, then in **whole steps from 5 to 128** (shown as `12ST`).
  Past 96 ticks each click adds a step (hold **Mod** to move 8 at a time). A step is the track's own step, so a track on 1/8 counts 48 ticks per step.
  So a gate of 16 steps on a 16-step track holds the note until the pattern loops. A new note on the same track cuts the previous one, and the loop restarts
  the step, so a note longer than its track is cut and retriggered at the loop. The Stochastic gate range stays in ticks (1-96).
- **Probability and trig conditions** (hold a step, **Enc 4**, shown as `PROB`): one list, as on the Elektron boxes. It starts with 22 stepped percentages (**1, 2, 4, 6, 9, 13, 19, 25, 33, 41, 50, 59, 67, 75, 81, 87, 91, 94, 96, 98, 99, 100 %**, symmetrical around 50), then the conditions:

  | Condition | The step plays... |
  |---|---|
  | **A:B** (1:2, 2:2, 1:3 ... 8:8) | on the A-th of every B passes through the track's pattern |
  | **1ST** / **!1ST** | only on the first pass since Play (or since the pattern started) / on every pass but the first |
  | **LST** / **!LST** | only on the last pass before the song section ends or the queued pattern starts / on every other pass. With neither coming, LST never plays and !LST always does |
  | **PRE** / **!PRE** | if the last condition evaluated on this track passed / failed |
  | **NEI** / **!NEI** | if the last condition evaluated on the track before this one (the one with the next lower number) passed / failed. Track 1 has no neighbour: NEI never plays, !NEI always does |
  | **FILL** / **!FILL** | while the Perform page's **Fill** pad (row 4, column 4) is held / is not held |

  A pass is one trip through the track's steps (a ping-pong pass is there and back); passes are counted per track, restart with Play and with a new pattern, and follow the track's own length and division. A percentage that is rolled counts as an evaluated condition for PRE and NEI; a plain 100 % step does not. The conditions are deterministic, so the same pattern plays the same way every time. On the Perform page, **ALL** makes every step play whatever its condition, and the **DENS** macro still thins out the steps whose condition passed. Probability values from older projects (5 %, 10 %...) still play as they were; turning the encoder moves to the nearest value of the list. Projects that use conditions keep them in the same byte as before, so older firmware reads them as 100 %.
- **Direction** is per track: forward, reverse, ping-pong or random.
- **Tracks have independent lengths** (16/32/48/64) so they drift against each other.
- Notes outside the current scale (after a transpose, say) show dim on the pad just below them.

---

## Track modes

Each track has a **mode**, set in the Config menu (Shift + Back) in the **TRACK** rows at the top, for the track that is
selected: select the track first, then open the menu. The header shows the mode.

| Mode | What a step holds |
|---|---|
| **MONO** (default) | One note. Tapping a pad puts that note on the step, replacing the old one; tapping the same note clears it |
| **POLY** | Up to 8 notes, tapped one by one |
| **CHORD** | One root note; the notes that play are built from the track's chord settings |
| **MULTI** | A drum machine: each pad row is a lane with its own note |
| **STOCH** | One note per step like Mono, but the pattern evolves while it plays |
| **MATRIX** | Polyrhythmic and generative: five 4x4 matrices with their own lengths and speeds |
| **DOMINO** | Two layers: triggers, and a note sequence they step through (see [Domino](#domino)) |
| **SAGA** | Up to 64 stages, each with its own duration (see [Saga](#saga-stages)) |
| **DRIFT** | Generative ambient: 8 lanes on 8 channels (see [Drift](#drift-ambient)) |

Switching mode never rewrites your notes. A Poly step with several notes keeps them when the track is Mono or Chord;
only the first plays and shows, and switching back to Poly brings the rest back. (They are not kept when you save, see
[Saved project format](#saved-project-format).) Range fill follows the mode.

### Repeat and accumulator

Mono, Chord and Poly tracks. **Hold a step that has notes and press Right** to turn the encoders to its **repeat** page, press
**Right** again for its **accumulator** page, and once more to come back.

| Page | Encoder | Setting |
|---|---|---|
| Repeat | Enc 1 | **HITS**: how often the step fires, 1-8 |
| Repeat | Enc 2 | **LEN**: how many steps the hits are spread over, 1-8. The track stays on the step that long, so what follows starts later |
| Repeat | Enc 3 | **RAMP**: FLAT, UP (louder) or DOWN (softer) across the hits |
| Accumulator | Enc 1 | **ACCUM**: scale steps added each time the step plays, -24 to +24, or OFF |

The Config menu holds the track's accumulator settings: **ACC HIGH** and **ACC LOW** (default +12 and -12), **ACC MODE**
(**WRAP** carries on from the other limit, **CLIP** restarts at the other limit, **BOUNCE** turns round, **HOLD** stays) and
**ACC COUNTS** (**ALL**: every hit moves; **STEPS**: once each time the step comes round, its repeats play the same note;
**REPEATS**: each chain of repeats climbs from the written note). A chord moves as one. The first time a step plays it plays
as written. Play and a pattern change put every accumulator back to zero. With repeats, the gate scales with the time between
hits, and ratchets subdivide each hit. Both settings are saved with the project; older OXIDE versions cannot read such a
project, and a project that uses them on very many steps as well as everything else is refused with **PROJECT TOO BIG**. The
LST trig condition does not allow for the extra time of long repeats.

### Saga (stages)

Instead of a grid of equal steps, a Saga track is a row of **stages**, each lasting as long as you like, as in the Saga mode of
the OXI ONE MKII (a simpler take on it). Rows 1-4 of the pads are 64 stages, played in order; empty pads are skipped. Rows 7-8
are a keyboard in the current scale.

| To do this | Press |
|---|---|
| Add a stage | Tap an empty pad (4 steps long to begin with) |
| Mute or unmute it (red when muted; it stays in time as a rest) | Tap it |
| Set its notes, up to 4 | Hold it and tap keys |
| Delete it | Hold it, **Shift + Left** |

Hold a stage and turn the encoders: **DUR** (1-100 steps), **VEL**, **GATE** (a share of the stage), **PROB** (a percentage or a
trig condition). **Right** gives its next pages: **TIME** (micro-timing), **RAND** (the notes may stray up to 12 scale steps,
together) and **RATCH**; then **repeat** (the hits are spread over the stage) and **accumulator**. The screen shows the length
of one pass in steps. **Random** makes 16 new stages. The track's direction applies; its length and the song's page do not.
Not in Saga: record, Euclid, step and page copy. A project with a Saga track needs this version or newer: older ones show its
slot as empty and may overwrite it.

### Drift (ambient)

A generative mode for ambient music. Each of the 8 pad rows is a **lane**: a voice with its own MIDI channel (lane 1 on
channel 1 and so on) playing a slowly evolving line over a chord progression in the project's scale. Use sounds with long
releases. Notes are generated as it plays, so nothing needs to be written.

| To do this | Press |
|---|---|
| Switch a lane on or off | Tap its row |
| Set a lane | Hold its row: **ROLE**, **CHAN**, **OCT**, **LEVEL** |
| A lane's own pages | Hold its row and press **Right** (see below) |
| Shape the piece | Encoders: **DENS**, **LEN** (note length), **EVOLV** (how fast it evolves), **BRITE** (register) |
| Freeze what is playing into a loop | **Hold** (again to carry on) |
| A new idea | **Random** |

Roles: **DRONE** (very long low notes), **PAD** (slow chord tones), **MELO** (melody: a short motif that slowly changes), **SPARK**
(sparkle: rare high notes).

Each lane can go its own way. Every setting here starts at **AUTO**, which is what the role does:

| Page | Setting | |
|---|---|---|
| 2 | **RATE** | Beats from one turn to the next: 1 to 61 |
| | **CHNCE** | The chance it plays on a turn: 0-100 % |
| | **LEN** | Note length, 10-200 % of a turn. A lane plays one note at a time, so its next note cuts the last |
| | **NOTES** | ROOT, 5TH (root and fifth), CHORD, COLOR (the notes around the chord) or SCALE |
| 3 | **RANGE** | 1-3 octaves |
| | **PHRS** | Notes before the motif comes round: 1-16 |
| | **VEL** | Velocity variation, 0-50 |
 Lanes have cycles of different lengths, so the whole takes a very long time to repeat. A new note never sits
a semitone from one still sounding on the track. The same settings sound the same every time. The settings belong to the
pattern and are kept in its first 18 steps: use an empty track, since notes there are overwritten by the first change.

### Domino

Rhythm and pitch are two separate layers, as in the Domino mode of the OXI ONE MKII (a simpler take on it). Every trigger
plays the next step of the note sequence, so a 16-step rhythm against 7 notes keeps shifting before it repeats.

| Pad rows (from the top) | |
|---|---|
| 1-2 | **Notes**, 32 steps. Hold one and tap keys to add or remove up to 4 notes. A tap clears a step, or puts the last key played on an empty one |
| 3-6 | **Triggers**, 64 steps. Tap to switch on or off |
| 7-8 | **Keyboard** in the current scale, bottom row lowest; Enc 2 press resets its octave |

- **Lengths:** hold **End** and tap the last step, in either layer. The note length starts at 32.
- Hold a trigger step for its velocity, ratchet, gate and probability (and **Right** for repeat). Hold a note step for its
  accumulator.
- Each trigger, and each **repeat** of it, moves the note sequence on. **Ratchets** replay the same note. An empty note step
  is a rest. The sequence starts over when the transport starts.
- **Shift + arrows** transpose. **Random** makes new triggers and notes. Not in Domino: record, Euclid, step and page copy.
- A project with a Domino track needs this version or newer: earlier builds, including OXIDE 2.5, show its slot as empty and may overwrite it.

### Chord

Chord tracks add four Config rows: **CHORD TYPE** (maj, min, sus2, sus4, dim, aug, maj7, min7, dom7, m7b5, 6, m6, add9),
**VOICING** (root position, 1st-3rd inversion), **SPREAD** (close, open 1, open 2, wide) and **STRUM** (0-24 ticks between
the chord's notes; 0 = all together). A step stores only the **root**: the chord quality, voicing, spread and strum belong to
the track (a different quality per step is not possible yet). Chords are built from fixed semitone patterns, not from the
scale's own chord qualities. Holding a chord step shows its root and chord name.

### Multitrack

A MULTI track is a drum machine on one track. The 8 pad rows are 8 **lanes** (the bottom row is lane 1). Tap a pad to put a hit
of that lane on the step, tap it again to remove it. Lane notes default to General MIDI drums, bottom to top: kick 36, snare 38,
closed hat 42, open hat 46, clap 39, low tom 41, mid tom 45, crash 49. Change them in Config, in the **LANE n NOTE** rows. Each lane
can have its **own MIDI channel** (**LANE n CHAN**, 1-16, or TRACK to use the track's channel; lanes that share a note number share
the first of their channels). The track keeps one gate/CV output (CV follows the lowest note hit). Pad presses audition the
lane's note.

- **Mute a lane:** hold **Mute** and tap any pad on its row; tap again the same way to bring it back. A muted row shows faint
  red and its hits dim. Lane mutes are not saved: they clear when a project is loaded.
- **Solo a lane:** **Shift + Mute** + tap its row. Several lanes can be soloed; tap again to release one. Not saved either.
- **Lane length:** hold **End** and tap the step that should be the lane's last: the lane then loops on its own, against the
  others (kick on 16, hat on 12, percussion on 7). The steps beyond it go dark and the row shows its own playhead. Tap the
  track's last step to put the lane back with the track. A lane cannot be longer than the track. When lanes differ, velocity,
  probability and ratchet come from the track's current step, or from the lane's own step if the current one is empty.
- **Lane level:** Config > **LANE n LVL**, 10-150 % of the step's velocity.

Lane lengths and levels are saved with the project (older OXIDE versions cannot read a project that uses them).

- **All 8 lanes can hit on the same step** (a step stores 8 slots; Poly steps hold 8 notes too). A project that uses more than 4 on a step is saved in file version 20, which an older OXIDE cannot read; other projects keep their older format.
- Steps store lane numbers, so changing a lane's note re-pitches everything on it, and **Transpose is refused**
  ("NOT IN MULTI"). Notes placed before switching a pitched track to MULTI are not lanes: they stay stored and silent.

### Stochastic

A STOCH track makes evolving melodies. It has an ordinary pattern, shown on the pads, and each time a step is about to play it may
be **re-rolled**: you watch the pattern change under your fingers. Config rows:

| Row | Meaning |
|---|---|
| **DENSITY** | A re-rolled step becomes a note with this chance (the rest are rests) |
| **LOW NOTE / HIGH NOTE** | The pitch range notes are drawn from |
| **WEIGHTS** | **FLAT** (every scale tone alike), **ROOT** (root and fifth most, then thirds), **WALK** (notes near the previous one: stepwise lines) |
| **MUTATE** | The chance a step is re-rolled each time it plays. 0 = a plain loop you can edit by hand, 100 = every step new on every pass |
| **VEL LOW / VEL HIGH** | Each drawn note gets a random velocity in this range. HIGH = OFF uses the main screen's VEL |
| **GATE LOW / GATE HIGH** | Each drawn note gets a random gate (ticks, 1-96). HIGH = OFF uses the main screen's GATE |

Notes are always **snapped to the scale and root** you set (Shift + Enc 3/4), so the melody stays in key. **Random** re-rolls the
whole track from these settings. You can still tap pads to write notes yourself, and Mute stops the evolving for that track.
Defaults: 60 % density, C3 to C5, flat weights, 30 % mutate, velocity and gate from the main screen.

### Matriceal

![The five matrices](docs/screens/11_matrix.png)

A MATRIX track ignores steps. It has **five 4x4 matrices** of 16 cells, each cell a level from 0 to 7:

| Matrix | What a cell sets |
|---|---|
| **NOTE** | A scale degree 0-7 above the track's base note, plus 0-2 **octaves**. **Its speed is the track's rhythm**: every time it steps, a note event happens |
| **INTRVL** | A shift of that degree, -3 to +4 (level 3 = no shift) |
| **VELOC** | How hard (level 0-7 = velocity 16 to 121) |
| **GATE** | How long (3, 6, 12, 18, 24, 36, 48, 72 ticks) |
| **PROB** | The chance the event sounds: 0, 15, 30, 45, 60, 75, 90, 100 % |

Each matrix has its own **length** (1-16 cells, read row by row) and **speed** (/4, /3, /2, x1, x1.5, x2, x3, x4 relative to a
16th note). The four other matrices run on their own clocks and are read each time the NOTE matrix steps, so matrices of
different lengths drift against each other into long polyrhythms. Everything is snapped to the scale and root.

**Octaves:** hold **Mod** and tap a pad on the NOTE matrix: that cell goes up one scale octave, a second Mod-tap two, a third back
to none. A plain tap changes the pitch and **keeps** the octave. An octave is as many degrees as the scale has notes, so it is
always a true octave. On the pads an octave-up cell is paler, two up nearly white; on the screen it shows as one or two dots above
the cell's bar.

**Ratchets:** on the NOTE matrix, **hold a cell's pad and turn Enc 2** (the cell reads RATCH): OFF, 2X, 3X, 4X, 2X+, 4X+, 2X-, 4X- (+ gets louder, - softer).
The note then repeats that many times, evenly, within that cell's time (a cell too fast to split plays once). A ratcheted cell shows a white foot on its
bottom pad. Enc 2 is the matrix length again as soon as you let go. Undo covers it.

**Trig conditions in the PROB matrix:** hold a cell's pad on the PROB matrix and turn **Enc 2** (the cell reads PROB): the 8 percentages, then every trig condition of the steps, `1:2` ... `8:8`, `1ST`, `LST`, `PRE`, `NEI`, `FILL` and their `!` opposites (the same list as a step's PROB, see Probability and trig conditions above). The condition is checked each time the PROB matrix is read, that is for each note event, and a "pass" is one trip round the **NOTE** matrix (its length at its speed): `1:2` plays the 1st, 3rd, 5th ... trip, `1ST` only the first trip since Play, `LST` the last one before the song section or the queued pattern ends. `PRE` and `NEI` follow the last event evaluated on this track or on the one before it, as they do for steps (a percentage that is rolled counts too). A cell with a condition shows as a short pale bar on the pads (dotted on the screen); a tap on it only shows its name, so turn Enc 2 back to a percentage to change it. The DENS macro still thins the events. With cells of different conditions and different lengths on PROB (and NOTE) you get long evolving variations. Saved with the project (file version 19, only when a cell uses a condition).

**Controls:** the pads show the selected matrix as 16 bars, one column per cell: tap a pad to set that cell's level (columns past
the length are dim). **Enc 1** picks the matrix, **Enc 2** its length, **Enc 3** its speed, **Enc 4** the base note (an octave a
click). **Random** re-rolls the selected matrix, **Init** resets all five. Transpose, Euclid and step copy/paste do not apply
("NOT IN MATRIX"). Arp and Rec are not available in Matrix mode; the LFO works on velocity and gate.

---

## Ratchets, locks, bank and program, humanize, track swing and CV modulation

**Ratchet (per step).** Hold a step that has notes and turn **Enc 2** (RATCH): OFF, then 2, 3 or 4 hits in the step, evenly spaced, each in three flavours:
flat (`2X`), getting louder (`2X+`) or softer (`2X-`). A chord retriggers as a whole. Each hit is as long as the step's gate would be if the step were
that many times shorter (never longer than the gap). A ratchet follows the track's clock division, is cut by the next step like any note, and does
nothing on a track with its Arp on (the arp already retriggers). In Matrix mode ratchets are per NOTE cell, see [Matriceal](#matriceal). Steps with a ratchet show a dot on the second line of the overview.

**Parameter lock (per step).** Hold a step (empty ones too), hold **Shift** and turn **Enc 1** (LOCK): the step now sends a MIDI control change
when it plays, on the track's channel, with that value (OFF, 64 on the first click up, then 0-127 in twos; below 0 it goes back to OFF). The control change
number is **LOCK CC** in Config (default 74, the filter on many synths) and is the same for the whole track, so one track carries one locked parameter.
A lock is sent whether or not the step's notes pass their probability. Steps with a lock show a dot on the top line of the overview. Undo covers both.

**Bank and program change (per track).** In Config, each track has **BANK MSB**, **BANK LSB** and **PROGRAM** (each OFF by default). Whenever the transport starts
(Play, Shift + Play, or an incoming MIDI/jack start) OXIDE sends, before the first note and for every track that has something set, in this order: control change 0
(bank MSB), control change 32 (bank LSB), program change, all on that track's MIDI channel (a Multitrack also sends on each lane's own channel). That covers playing a
pattern or a song alike, because a song is just the transport running. PROGRAM is shown 1-128 like most synth displays (it is sent as 0-127). **SEND NOW** (turn
the encoder) sends the selected track's settings straight away, without playing, to set a synth up. They are saved with the project. The same settings are sent again every time you press Play, not only the first time after loading.

**Humanize (per track).** **HUMAN TIME** delays each step by a random 0 to 8 ticks (at 100 %), **HUMAN VEL** adds a random +/-30 to the velocity (at 100 %).
Notes are only ever late, never early. Both are OFF by default, and then nothing random is drawn at all.

**Micro-timing.** Hold a step with notes and press **Shift**: **Enc 2** (TIME) moves the step off the grid, as on the Elektron boxes. The unit is one tick, **1/384 of a whole note** (24 ticks make a 16th step, so ±12 is up to half a step; at 120 BPM a tick is about 5 ms). The steps of the list are 1, 2, 3, 4, 6, 9 and 12 ticks, earlier (minus) or later (plus); OFF is on the grid. A negative value starts the step *before* its grid line: the sequencer decides each step half a step ahead to make that possible. The first step of a pass (the very first one after Play, or after a pattern change) is on the grid and cannot come early, but a step after a loop can. Micro-timing adds to swing and to humanize, and swing plus a late nudge cannot push a step past half a step. On a track running faster than 16ths the range is cut to half its step. It is saved with the project (in spare bits of the ratchet byte: an older OXIDE just plays the step on the grid) and works with ratchets, locks and conditions. Matrix tracks do not use it.

**Track swing.** **TRK SWING** gives a track its own swing (50-75 %) instead of the global one on Shift + Enc 2. GLOBAL (the default) follows the global swing.

**CV modulation.** **CV MODE** decides what a track's CV output carries: **PITCH** (the default), **LFO** (the track's LFO, 0 to +5 V, 0 V while the LFO is off), or
**LOCK** (the last lock value that played, 0 to +5 V, so the CV follows the same value as the control change). Gate and MIDI notes are unchanged. Use it
to modulate a modular filter from a sequence while a MIDI track plays the notes.

---

## Keyboard, Preview and Hold

- **Keyboard** turns the pads into a live keyboard on the selected track (its MIDI channel and CV). Each pad is a scale degree:
  one degree up per column and a third (three degrees) up per row; scale roots are brighter. **Enc 2** scrolls the range. In a Chord
  track a pad plays the whole chord; in a Multitrack each row is a drum lane. Press Keyboard again to go back to the step view.
- **Keyboard layouts.** In Keyboard view, **Enc 4** (the cell reads KEYS) picks how the pads are laid out, and the screen shows its name:
  **SCALE** (the default: scale degrees, rows a third of the scale apart), **CHROM** (every semitone, rows a fourth apart, like a guitar or a Linnstrument),
  **PIANO** (pairs of rows: white keys below, the black keys above them between the whites, each pair an octave higher, starting on the C at or below the bottom pad)
  and **SCALE OCT** (scale degrees, rows an octave apart). CHROM and PIANO ignore the scale; roots are lit brighter in every layout, and black keys are dim.
  Enc 2 still moves the whole keyboard (Mod = octave); on a Matrix track the encoders do the same in Keyboard view (leave it to edit the matrix). Chord and Hold work in every layout; Multitrack tracks keep their drum rows. The layout is not saved with the project.
- **Shift + Keyboard = Preview.** With Preview on (the default), pressing a pad in the step view also sounds it while the
  sequencer is stopped. With it off, step edits are silent. The Preview LED shows the state.
- **Shift + Arp = Hold** (the Arp "hold" LED): keyboard notes stay on after you let go. Tap a latched pad again to turn it off; in a
  Chord track the next chord replaces the latched one. Switching track or leaving Keyboard view releases everything (Hold lets
  an arpeggio keep running, see below).

---

### Playing from a MIDI keyboard

A keyboard sending on the selected track's MIDI channel (USB, TRS input or Bluetooth) **plays that track**: its MIDI output,
CV and gates, through its arpeggiator if that is on and the sequencer is running. With Rec armed the notes are recorded too.
The notes are played as they come (not forced into the scale). On a Multi track a key that matches a lane's note goes to that
lane's channel. What a key plays is not sent back to the port it came in on (USB stays silent for a USB keyboard), so a
computer that echoes MIDI cannot loop it.

## Arpeggiator

Per track. **Tap Arp** to switch it on or off for the selected track (its LED shows the state). **Hold Arp** and turn the encoders to edit it;
nothing is switched if you turned an encoder before letting go. Works in **Mono, Poly, Chord and Stoch** tracks (not Multi or Matrix).

| Encoder (while Arp is held) | Setting |
|---|---|
| **PATT** (Enc 1) | UP, DOWN, UP-DN, DN-UP, RAND, ORDER (as entered) |
| **RATE** (Enc 2) | 1/8, 1/8T, 1/16, 1/16T, 1/32, 1/32T |
| **OCT** (Enc 3) | 1-4 octaves |
| **LEN** (Enc 4) | How long the arpeggio runs: `1 ST`-`16 ST` (steps of this track), `NEXT` (until the next step that plays) or `GATE` (as long as the step's own gate, at most 4 steps) |

The notes of a step (the chord, in a Chord track) are played one after another instead of together. The default length is 4 steps, and empty
steps in between don't cut it. Each arp note's own length (10-100 % of the rate) is **ARP GATE** in Config, next to **ARP LENGTH**.

**On the keyboard** (Keyboard view, while the transport runs) held pads feed the arp instead of sounding together, on the clock grid.
With **Hold** the arpeggio keeps going after you let go, and when you leave Keyboard view, until you tap the pads again or switch Hold off.

---

## LFO

Per track, a cycle that follows the transport (it does nothing while stopped). **Tap LFO** to switch it on or off; **hold LFO** and turn the encoders:

| Encoder (while LFO is held) | Setting |
|---|---|
| **SHAPE** (Enc 1) | SINE, TRI, SAW+ (up), SAW- (down), SQR (square), RAND (a new random value each cycle) |
| **RATE** (Enc 2) | One cycle = 1/16, 1/8, 1/4, 1/2, 1 BAR, 2 BAR, 4 BAR, 8 BAR |
| **DEPTH** (Enc 3) | 0-100 % |
| **DEST** (Enc 4) | CC, VEL, GATE, ARP, STRUM |

| Destination | Effect |
|---|---|
| **CC** | Sends a MIDI control change on the track's channel, around the middle value 64 (at 100 % depth it covers 0-127). The CC number is **LFO CC** in Config (default 1, the mod wheel). A value is sent only when it changes |
| **VEL** | Moves each note's velocity by up to +/-63 |
| **GATE** | Scales each note's length, from 0 to 2x at full depth |
| **ARP** | Speeds the arpeggiator up (to 2x) or slows it (to 1.5x) |
| **STRUM** | Sweeps a Chord track's strum by up to +/-12 ticks around its setting |

Velocity and gate also work on Matrix tracks. The LFO reaches a CV output through the CV/Gate assignment (mode MOD, source LFO) or CV MODE.

---

## Record

**Rec** arms recording (its LED lights, and blinks while the transport runs) and switches to Keyboard view. While the transport runs:

- every pad you play, **or key on a MIDI keyboard sending on the selected track's channel** (any MIDI input, USB or TRS), goes into the
  track at the **nearest step** (the second half of a step counts for the next one);
- a note on an **empty** step takes the **length you held it for**; a note on a step that has notes joins it (Poly) or replaces it
  (Mono, Chord, Stoch). In a Multitrack, pads and keys are lanes (a MIDI key must match a lane's note);
- the notes of one take are **one undo level** (a gap of more than 0.8 s starts a new level);
- press Rec again to stop. Not available in Matrix mode.

Switching track while armed records onto the new track.

**Count-in.** Set **REC COUNT** in Config to **1, 2 or 4 bars** (OFF by default) to get time to prepare. With Rec armed, **Play** then counts in first: the sequencer waits, the screen counts the beats down (`COUNT-IN 8`... `1`) and the Rec LED blinks fast; when it ends, the sequencer starts (from the top with **Shift + Play**, otherwise where it stopped) and recording is live. The MIDI start signal and the start/stop jack go out only at that moment, so external gear starts with the sequencer, while the MIDI clock keeps running during the count-in. If the transport already runs when you arm Rec, the recording starts after the count-in's bars counted from the next bar, and the sequence keeps playing meanwhile. Turn **COUNT CLICK** on to also send a metronome on **MIDI channel 10** to a drum machine or synth: one note on every beat, louder on the bar's first. Choose the note with **CLICK NOTE** (default 37); each step of the encoder plays the note at once, so you can pick the instrument of your kit by ear. Pressing Rec again during a count-in cancels the recording and starts the sequencer at once, and Stop cancels everything. The count-in works with the internal clock only (with an external clock the sequencer must follow its master). Both settings are saved with the project.

---

## Clock division

Hold **Division** and turn **Enc 1** (or use **CLOCK DIV** in Config): how long one step of the selected track lasts.

`1/2` · `1/4` · `1/8` · `1/8T` · **`1/16`** (normal) · `1/16T` · `1/32` · `1/32T`

A track at 1/8 plays half as fast as one at 1/16, 1/16T plays three steps in the time of two. Combined with different track
lengths this gives polyrhythms and long cycles. Swing follows the track's own steps; an arp's length in steps counts the track's
steps. The Division LED lights when the track isn't at 1/16; a tap shows the current value. (Matrix tracks have their own speeds.)

---

## Clock and sync

![Header and sync screen](docs/screens/12_header_mode_clock.png)

Hold **Shift + Division** and turn the encoders (the same four settings are in the Config menu, saved with the project):

| Cell | Setting |
|---|---|
| **SRC** | Clock source: `INT`, `MIDI`, `JK 4` (jack, 4 PPQN), `JK 24` (jack, 24 PPQN). Changing it stops the transport |
| **OUT** | Pulses per quarter note of the jack clock out: 1, 2, **4** (default), 8, 24 |
| **MCLK** | MIDI clock out: `OFF`, `INT` (default: only while this unit is the master), `ALL` (also while following an external clock) |
| **S/S** | Send MIDI start / continue / stop (when MIDI clock is sent). Default on |

---

## Arranger (song mode)

![The arranger](docs/screens/13_arranger.png)

The **Arranger** button opens the song editor (its LED lights; a second LED shows the song is on). A song is a list of up to **32 sections**,
played one after another and looping. Each section has:

- **bars:** how long it lasts (1-32 bars of 16 steps of 1/16);
- **mutes:** which tracks are silent in it;
- **page:** `P1`-`P4` means every track plays **only that page** (16 steps) of its pattern, restarting it when the section starts (a track
  shorter than that page keeps looping itself); `ALL` leaves the tracks playing their whole pattern.

- **pattern:** which of the project's [16 patterns](#patterns) the section plays (shown as `#3` after the section's name). The pattern changes at the start
  of the section; with no pattern set the section plays whatever pattern is already in the tracks.

So with four pages per track and up to 16 patterns you can chain a whole arrangement: pick a pattern per section, set its length in bars, and use jump
to loop or reorder sections.

| Control (in the editor) | Action |
|---|---|
| **Enc 1** | Pick a row: the first is **SONG** on/off, then the sections, the last row adds a section |
| **Enc 2** / push **Enc 1** on SONG | Song on/off. On a section: its page |
| **Enc 3** | On SONG: LOOP or ONCE (play once, stop and rewind at the end). On a section: its bars |
| **Shift + Enc 2** | The section's **transpose**, -12 to +12 semitones (shown in the title and after the name; drums in a Multitrack keep their notes) |
| **Shift + Enc 3** | The section's **jump**: where it goes when it ends (NEXT, or a section number). A jump to itself holds the section until you change it |
| **Enc 4** | Move the section up/down the list |
| Push **Enc 1** on `+ ADD SECTION` | Append a copy of the last section |
| **Copy** | Duplicate the section after itself |
| **Init** | Delete the section |
| **Pads**, columns 1-8 | Mute/unmute that track in this section (lit = plays) |
| **Pads**, columns 9-12 / 13 | Page 1-4 / ALL |
| **Pads**, bottom row | The section's **pattern**, 1-16 (lit = this one, dim = holds notes); tap the lit one again for "leave the pattern as it is" |
| **Mod + Enc 2** | The same pattern choice from the encoder (0 = leave as is) |
| **Play**, **Stop**, **Back** | Play and stop work inside the editor; Back (or Arranger) closes it |

While a song plays, the main screen shows `SONG 2/4  BAR 3/4`. Sections change at the **bar line**; **Shift + Play** starts the song from the
top. The song's mutes overrule the Mute buttons. When you switch the song off, tracks keep the last section's mutes (unmute them by hand).
The song is saved with the project.

---

## Patterns

A project holds up to **16 patterns**. A pattern is the steps of **all 8 tracks** (their notes, gates, ratchets, locks, lengths, directions, and a Matrix track's
matrices); everything else (track modes, chords, arp, LFO, routing, the song, scale, tempo) is shared by all patterns. One pattern is *current*: it is what the
pads show and edit, and it plays.

**Shift + Arranger** opens the **pattern page**. The bottom pad row is patterns 1-16 (white = current, coloured = holds notes, dim = empty):

| Control (in the pattern page) | Action |
|---|---|
| Tap a pad | Play and edit that pattern (the playing notes are cut; the clock does not stop) |
| Hold **Copy**, tap a pad | Copy that pattern ("PATTERN n COPIED") |
| Hold **Paste**, tap a pad | Paste the copied pattern there (also over the current one). If the target holds notes it asks for a second tap ("OVERWRITE n: TAP AGAIN"). The copy is remembered, so you can paste it into several patterns; it is the pattern as it is at the moment you paste |
| Hold **Init**, tap a pad | Empty that pattern (also asks for a second tap if it holds notes) |
| **Play**, **Stop**, **Back** | Back (or Shift + Arranger) closes the page |

The main screen shows `#3` in front of the scale on the info line when you are not on pattern 1. A **song** can chain patterns: give each section a pattern
in the [Arranger](#arranger-song-mode). The undo history belongs to the current pattern and is cleared when the pattern changes.

**Memory:** the 15 patterns that are not current are kept packed in a pool of 36 KB, empty ones taking about 100 bytes and a sparse mono pattern a few hundred.
If the pool is full a switch or copy is refused ("PATTERN MEMORY FULL") and nothing changes; empty a pattern you don't use to make room. The pool is saved with the project
(see below); a project that never leaves pattern 1 uses no pool.

---

## Modulation lanes

Every track has **4 modulation lanes** (32 in all). A lane is a row of up to **128 values** (0-127) with a **length and a speed of its own**, so a 5-step lane can run
against a 16-step note sequence and make a polyrhythm. Lanes keep running whatever the track's mode is, and they follow the transport like the notes do.

**Open the page with the Step/Chord button** (it lights while the page is open); Back or the same button closes it. The pads are the lane as a **bar graph**, 16 steps
at a time: tap a pad to set that step (the top row is 127, the bottom row 0); the column the lane is on lights up while playing. Left / Right turn the page, and SEQ 1-4
(with Shift 5-8) pick another track.

| Control (in the modulation page) | Action |
|---|---|
| **Enc 1** | Pick a parameter row |
| **Enc 2** | Change it (hold **Shift** for steps of 8 on numbers) |
| **Enc 3** | Pick the lane 1-4. **Push** = mute or unmute that lane |
| **Enc 4** | The live knob: sets the lane's value now (it holds until the lane reaches its next step). With **Rec** armed and the transport running it also **writes the value into the step the lane is on**, which records the knob's movement |
| **Init** | Clear the lane's steps |
| **Play**, **Stop** | Work as everywhere |

**Parameters of a lane**

| Row | What it does |
|---|---|
| SEND AS | OFF, **CC** (any controller number), **BEND** (pitch bend), **AFTER** (channel aftertouch) or **PROG** (program change), on the track's MIDI channel |
| CC NUMBER | The control change number (type CC) |
| MIN / MAX | The lane's 0-127 values are scaled into MIN..MAX, to keep a sweep in a musical range; a MAX below MIN inverts the lane |
| SMOOTH | Glide from one step to the next instead of stepping (not for program changes) |
| TO CV OUT | Also send the lane to one of the 8 CV outputs, 0 to +5 V (that output then carries the lane instead of the pitch or the LFO) |
| LENGTH | 1 to 128 steps |
| SPEED | The lane's clock division (the same list as the Division button) |
| DEST 1, DEST 2 | Up to **two internal parameters** the lane moves at the same time, each with its own **AMOUNT** and **OFFSET** (-100 to +100 % of the parameter's range) |

**Internal destinations:** VEL (velocity), GATE, PROB (step probability), TRANSP (transpose, up to 12 semitones either way), ARP RATE, ARP OCT, ARP GATE,
LFO RATE, LFO DEP (depth), LFO SHP (shape) and CHORD (the chord type of a Chord track). A destination is `base + OFFSET + AMOUNT x the lane's value`, kept inside the
parameter's range; a lane that is muted or set to nothing has no effect. A lane can send MIDI, go to a CV output and move two parameters all at once.

**Per pattern:** a lane's steps, length and speed belong to the **pattern** (every pattern can have different movements), while its routing (type, CC, range,
destinations, CV output) belongs to the project. Lanes are saved with the project.

---

## Harmonizer

A track can **harmonize** to another track: every note it plays is moved to the **nearest note of what that other track played last**, so a melody or bass line
always lands inside the current chord. Typical use: a Chord track on track 1 plays the progression, and a Mono bass and a Poly or Stochastic lead on other tracks follow it.

Set it in the **Config menu** (Shift + Back) for the selected track: **HARMONIZE** = OFF or TRACK 1-8 (not itself). It is available in every mode except Multitrack (drums keep their notes).

- The target is the **pitch classes** of the notes the source track played most recently (a Chord track's whole chord, a Poly track's step, a Mono track's note). A note moves to the closest of them in any
  octave; when two are equally near it goes down. Notes that land on the same pitch are played once.
- Until the source track has played something (after Play or Shift + Play) the harmonizing track plays its notes as written. If the source is muted, its last chord stays in force.
- It works on Mono, Poly, Chord, Stochastic and Matriceal tracks, after the song's and the modulation lanes' transpose. A harmonizing track can itself be followed by a third track.
- The setting is part of the project (saved as format version 17).

---

## Perform page

**Shift + Mod** opens it (the Mod LED lights); **Back** or **Shift + Mod** leaves it and puts everything back to neutral. The transport keeps running and the
screen keeps showing the selected track (SEQ 1-4, with Shift 5-8, change which). It changes how the project *plays*, never what it contains: no step is edited
and none of it is saved.

| Pads (top row to bottom) | Columns 1-8 | Columns 9-16 |
|---|---|---|
| **Row 1** | Tap = performance **mute** of that track, **Shift + tap** = **solo** (lit = plays, white = solo). Separate from the Mute buttons and the song's mutes | **Patterns 1-8**: tap to launch it at the **next bar** (blinks until then); tap again to cancel. With the transport stopped it switches at once |
| **Row 2** | **Repeat**: while held, the track plays its last notes again at the repeat rate | **Patterns 9-16** |
| **Row 3** | **HALF** speed, **DOUBLE** speed, **REVERSE** (forward tracks go backwards and the other way round), **ALL** (every step plays, ignoring probability): each only while held. Columns 5-8: transpose **-12, -5, +5, +12** while held (not Multi drums) | |
| **Row 4** | Repeat rate: **1/8, 1/16, 1/32** (columns 1-3). Column 4: **FILL** (held, or latched): the FILL / !FILL trig conditions. Column 8: back to neutral | |
| **Row 5** | The **effect pads** (columns 1-8), described below | |
| **Row 6** | **Play/stop cycle**: columns 1-8 = tracks 1-8, columns 9-16 = the unit (from half a step to 4 bars), described below | |
| **Row 7** | **Random play**: columns 1-8 = tracks 1-8, described below | |
| **Row 8** | Random play settings: columns 1-3 **weights** (FLAT, ROOT, WALK), columns 4-6 **range** (pattern, +/- octave, wide) | |

| Encoder | Macro | Neutral (push the encoder) |
|---|---|---|
| **Enc 1** | **TRANS**: -12..+12 semitones | 0 |
| **Enc 2** | **GATE**: 25-200 % of every note's length | 100 % |
| **Enc 3** | **DENS**: the share of notes that play, 0-100 % (on top of each step's probability) | 100 % |
| **Enc 4** | **HUMAN**: extra humanize (timing and velocity), 0-100 %; the larger of this and the track's own setting applies | 0 % |

**Row 5 effect pads**, columns 1 to 8. Each works while held, or as a toggle when LATCH is on:

| Column | Pad | Effect |
|---|---|---|
| 1 | **KILL** | Every track is silent and sounding notes are cut. It beats mutes and solo; the tracks come back at their next step |
| 2 | **LATCH** | A tap switches latching on: afterwards a tap on repeat, half/double, reverse, ALL, transpose or any effect pad switches it on, a second tap off, so your hands are free for the encoders. Switching LATCH off lets every latched pad go |
| 3 | **ACCENT** | Velocities x1.5 (up to 127). **Shift + tap = FADE**: x0.5. The two exclude each other |
| 4 | **SCATTER** | Each note event lands an octave up, an octave down or on its own pitch, at random (a chord moves as one; drum lanes keep their notes) |
| 5 | **SNAPSHOT** | **Shift + tap** stores the performance mutes, solos and the four macros; a **tap** recalls them (the pad glows once a snapshot exists). Kept in RAM until power-off, never saved |
| 6 | **SWING** | Extra shuffle on every track: +12 points on the swing, up to 75 % |
| 7 | **TAPE** | Tape stop: the internal tempo slows to a near halt in about 0.8 s and returns in 0.2 s after release. It follows the MIDI clock output; with an external clock it has no effect |
| 8 | **JUMP** | Launches (at the next bar) a **random** other pattern that holds notes; **Shift + tap** = the next such pattern |

**Row 6, play/stop cycle.** A tap on a track's pad (columns 1-8) makes that track **play for a while, then stop for a while, and repeat**, which brings variation to a performance without touching the mutes. A second tap switches it off. It starts at the **next unit boundary** and begins with the play part. **Shift + tap** on a pad that is on steps through the **ratio** (play : stop): **1:1, 2:1, 3:1, 1:2, 1:3** (the status line shows it); on a pad that is off it just starts with the track's last ratio. Columns 9-16 set the **unit** that the ratio counts in: **1/2 step, 1 step, 2 steps, 1 beat, 2 beats, 1 bar (default), 2 bars, 4 bars** (the left ones make fast stutters and gates, the right ones slow variations); changing it restarts the running cycles at the next boundary. A pad is bright while its track plays and dim while it is stopped; the notes still sounding are cut when a stop part begins. It works together with the other pads (Kill, mutes, Latch...), is never saved, and is cleared by Reset and when the page is left.

**Rows 7-8, random play.** A tap on a track's pad in row 7 (columns 1-8) switches **random play** on for that track: the track keeps its **rhythm**, but the notes are drawn fresh at playback time, as in a Stochastic track (always on the scale and root). Nothing is written to the pattern, so switching it off brings your notes straight back. **Shift + tap** on an active pad steps the **amount** through 25, 50 (default), 75 and 100 % of the notes (the pad glows brighter for more). Row 8 sets, for all tracks: the **weights** in columns 1-3 (**FLAT** every scale tone alike, **ROOT** root and fifth most, **WALK** notes near the previous one) and the **range** in columns 4-6 (**PATTERN**: the pattern's own lowest to highest note, at least a fifth wide; **+/- OCTAVE** (default): an octave beyond it each way; **WIDE**: the track's Stochastic LOW NOTE to HIGH NOTE). Chord tracks draw the root and keep the chord type, Poly steps keep their intervals, Multi tracks hit random lanes and Matrix tracks draw a random pitch for each event. The DENS macro, probability, transpose, the Harmonizer and the other pads apply after the draw.

On the page, the pads of rows 2 to 6 (columns 1 to 8) are lit in the **colour of their track** (column 1 = track 1 ...), bright when active and dim otherwise, so your per-track colours carry over; the function of a pad is given by its position.

**Activity pads** (rows 3-4, columns 9-16): one column per track. The upper pad flashes with every note the track starts (harder = brighter) and the lower pad stays lit while a note sounds, so you see each track's rhythm, mutes, repeats and speed changes.

Half and double speed change every track's step length; a pattern switch restarts the tracks from their first step. The Perform state costs about 20 bytes of RAM
and is reset when a project loads.

---

## Undo and redo

**Undo** steps back one change, up to **10 levels**; **Shift + Undo** redoes, up to 10 levels (any new edit clears what could be redone). Undo
follows the track that changed, so it may switch to it, and the status line says how many levels are left. The Undo LED lights while there is
something to undo. It covers: tapping a note on/off, range fill, clear, paste, random, transpose, page duplicate, Euclid, editing a held step's
velocity/gate/probability (one level per hold), recording (one level per take), and matrix cell taps, length and speed.

It does **not** cover changing a track's mode, chord/lane/stochastic settings, arp/LFO, tempo, scale, the song, or other Config items.
Loading a project clears the history.

---

## Projects: save, load, delete

![The load list](docs/screens/9_load_list.png)

Up to **20 named projects** in the OXI ONE's external flash. **Nothing is written until you confirm a save, and nothing is erased until you confirm a delete.**

- **Save** opens the save dialog. **Enc 1** picks the slot (1-20), and the **top three pad rows are a keyboard** (the screen shows the 48 keys in
  the same 16 columns as the pads: A-Z, 0-9, space and a few symbols). Tap a pad to type at the cursor; **Enc 2** moves the cursor, **Enc 3**
  changes the character under it, **Undo** is backspace, **Init** clears the name. Press **Save** (or push Enc 1) to confirm, **Back** to cancel.
  Saving over a different existing project asks first.
- **Load** opens the project list (`*` marks the project you are working on). **Enc 1** scrolls; **Load** or push Enc 1 loads it (it asks first:
  unsaved edits are lost).
- **Delete:** in the project list, press **Init** on a project. It asks first and **there is no undo**: both of its flash sectors are erased and
  nothing else is touched.
- A project stores: all 8 tracks and mutes, track modes and their settings (chords, lanes and lane channels, stochastic settings and ranges,
  matrices), arp, LFO and clock division per track, the song, tempo, swing, scale, root, pad window, clock source, MIDI channels, clock/sync options,
  and LED/screen brightness. It does **not** store the gate level: loading never switches the gates to 10 V.
- When you switch on, the **newest** project is loaded (read only).

![The save dialog](docs/screens/10_save.png)

---

## Back up and restore your projects

The OXIDE Installer (1.2 or newer) can copy your projects to a file and put them back.

1. With OXIDE running (not the bootloader), connect USB, **stop the sequencer** and set **Config > BACKUP** to **ON**.
2. In the installer press **Back up...** (or `oxide_installer.py --backup projects.oxbackup`).
3. To put them back press **Restore...** (or `--restore projects.oxbackup`). Each project goes into the slot it came from and
   **replaces what is saved there**; other slots are not touched. Then load a project as usual.
4. Switch **BACKUP** off. It is also off after every power-on; while it is off the unit refuses all backup requests.

A restore is written next to the project it replaces, which only stops counting once the new one has passed its check, so a
damaged file or a pulled cable leaves the old project. OXIDE erases its flash at a limited rate, so restoring many projects
can pause for a while. The backup holds what OXIDE saved (patterns, settings, names), not the official firmware's projects,
settings or calibration.

## Config menu

![The config menu](docs/screens/8_menu.png)

**Shift + Back** opens it; **Enc 1** picks a row, **Enc 2** changes it. Play, Stop and Save still work inside it. The rows for the **selected
track** come first, then the global rows.

| Section | Row | Values |
|---|---|---|
| TRACK n | **TRACK MODE** | MONO, POLY, CHORD, MULTI, STOCH, MATRIX, DOMINO, SAGA, DRIFT |
| | CHORD TYPE / VOICING / SPREAD / STRUM | Chord tracks only |
| | LANE n NOTE, LANE n CHAN | Multi tracks only (8 lanes each) |
| | DENSITY, LOW NOTE, HIGH NOTE, WEIGHTS, MUTATE, VEL LOW/HIGH, GATE LOW/HIGH | Stoch tracks only |
| | CLOCK DIV | 1/2 ... 1/32T (not in Matrix mode) |
| | ARP LENGTH, ARP GATE | Not in Multi or Matrix mode |
| | HUMAN TIME / HUMAN VEL | OFF, 5-100 % |
| | TRK SWING | GLOBAL, or 50-75 % for this track |
| | CV MODE | PITCH, LFO, LOCK (the older shortcut: a pitch output of that track follows its LFO or its last lock instead) |
| | LOCK CC | 0-127 (not in Matrix mode) |
| | BANK MSB / BANK LSB | OFF, 0-127: sent as control changes 0 and 32 when playing starts |
| | PROGRAM | OFF, 1-128: a program change sent when playing starts |
| | SEND NOW | turn the encoder to send this track's bank and program immediately |
| | HARMONIZE | OFF or TRACK 1-8: this track's notes snap to the chord that track played last (see [Harmonizer](#harmonizer)) |
| | COLOR | DEFAULT or one of 12 colours (red … white) for this track's pads; saved with the project (it shares the MIDI-channel byte, so older projects load unchanged) |
| | LFO CC | 0-127 |
| MIDI | T1-T8 CHANNEL | 1-16 per track (default: track n on channel n) |
| ANALOG | GATE V OUT | 5V / 10V (10 V asks for confirmation) |
| SYSTEM | CLOCK SRC | INT, MIDI, JACK4, JACK24 |
| | CLK OUT PPQ | 1, 2, 4, 8, 24 |
| | MIDI CLOCK | OFF, INT, ALWAYS |
| | MIDI START | ON, OFF |
| | CV/GATE | Turn it to open the CV/Gate assignment page (see [Outputs](#outputs-midi-cv-gates-clock)) |
| | GRID MIDI | Turn it to open the [Grid page](#grid-page) |
| | GRID MONOME | Turn it to open the [monome grid mode](#monome-grid-mode) |
| | BLUETOOTH | OFF or ON: the Bluetooth MIDI link (see [Bluetooth MIDI](#bluetooth-midi)). Saved with the project |
| | BT IN/OUT | Bytes received from and sent to the Bluetooth chip (last three digits), to check the link |
| | REC COUNT, COUNT CLICK, CLICK NOTE | Count-in before recording: OFF, 1, 2 or 4 bars; a MIDI metronome on channel 10 (OFF / MIDI 10); and its note (0-127, default 37, sounds when you change it). Saved with the project |
| | PAD LEDS, BUTTON LED, SCREEN | Brightness (pads 10-100 %, buttons 0-7, screen 1-16), saved with the project |
| | BACKUP | ON lets the OXIDE Installer back up and restore projects (OFF at every power-on) |
| | FIRMWARE | `OXIDE2.6` |

---

## Outputs: MIDI, CV, gates, clock

| Output | Track n (1-8) |
|---|---|
| **MIDI** (USB and TRS) | Notes on channel n (changeable per track; per lane in Multi). LFO and modulation-lane messages (CC, pitch bend, aftertouch, program change) on the same channel |
| **CV n** | By default the pitch of the lowest held note, 1 V/oct, 0 V = C2 (-3 V to +5 V). With **CV MODE** = LFO or LOCK the output carries the track's LFO or its last step lock instead, 0 to +5 V (no pitch). A [modulation lane](#modulation-lanes) routed to this output (TO CV OUT) takes it over, 0 to +5 V. No velocity CV |
| **Gate n** | High while a note is held (5 V, or 10 V if you switch it in Config). The CV settles about 0.4 ms before the gate rises |
| **Clock OUT** | 4 pulses per quarter note by default (1, 2, 4, 8 or 24, see [Clock and sync](#clock-and-sync)); the ring is high while running |
| **MIDI clock / start / stop** | On USB and TRS, as set by MIDI CLOCK and MIDI START |

### Bluetooth MIDI

The OXI ONE MK1 has a separate Bluetooth chip (a Nordic nRF52832). The firmware it ships with does not talk to OXIDE, so OXIDE works with the open Bluetooth MIDI firmware of the OXI ONE SDK (`examples/ble_midi`, which makes the unit a standard **BLE-MIDI** device called **OXI ONE Custom** that macOS, iOS, Android and Windows apps can use). Installing it replaces the chip's own firmware: go back by installing OXI's official firmware again.

1. Put the unit in bootloader mode and, in the OXIDE Installer (1.1 or newer), press **Bluetooth chip...** and confirm: it downloads `OXIDE-BT-chip-2.6.zip` from the release and installs the updater inside (by hand: unzip it and use **Use a file...** on the `.syx`, or the `.bin` with `oxi_flash_raw.py`). It writes the Bluetooth chip and shows DONE; press **Shift** on the unit to return to bootloader mode.
2. Install OXIDE as usual.
3. In **Config**, turn **BLUETOOTH** to ON, and connect from your computer or phone (macOS: Audio MIDI Setup > Bluetooth Configuration; iOS and Android: a BLE-MIDI app).

Everything OXIDE sends to USB and the TRS jack (notes, control changes, clock and start/stop) also goes out over Bluetooth, and notes and clock from Bluetooth are handled like those from USB (keyboard recording, MIDI clock sync). The Bluetooth chip image is built from the OXI ONE SDK's `examples/ble_midi` (MIT) with Nordic's nRF5 SDK 16.0.0; its configuration files keep Nordic's licence, which allows use with Nordic chips only. Limits, from the SDK's firmware: the unit waits to be connected to (it does not connect to other Bluetooth devices), there is no pairing, and the chip is held in reset (off) while BLUETOOTH is OFF.

### Grid page

A minimal **grid controller mode** for a computer, norns, Max or Max for Live: Config > **GRID** (turn the encoder) turns the 16 x 8 pads and the four encoders into a MIDI controller; **Back** leaves it. The sequencer keeps running and Play / Stop still work. It is plain MIDI on **channel 16** over **USB and Bluetooth** (never the TRS jack), not the monome serial protocol (so serialosc and libmonome do not see it as a monome; you read MIDI and write a few lines of glue).

| Direction | Message | Meaning |
|---|---|---|
| unit to host | note on 127 / note off, note **y x 16 + x** | pad at column x (0-15) and row y (0-7, **top row first**) pressed / released |
| unit to host | CC **16-19**, value 64 + the turn (clamped to 1-127) | encoder 1-4 turned (relative; fast turns give bigger steps) |
| unit to host | CC 123 | sent when you leave the page (all notes off) |
| host to unit | note on, velocity **v** | lights that pad: bits 4-6 of v = hue (0 white, 1 red, 2 orange, 3 yellow, 4 green, 5 cyan, 6 blue, 7 magenta), bits 0-3 = level 0-15 (0 = off) |
| host to unit | note off, or note on with velocity 0 | that pad off |
| host to unit | CC 0 (any value) | every pad off |

So a red pad at full level is velocity 31 (`1 << 4 | 15`), a green one 79. The pads start dark (a faint glow shows that the page is on). The cells show the messages received and sent. `tools/oxi_grid_demo.py` (needs `python-rtmidi`) sweeps a rainbow over the pads and lights a pad while you hold it, as a test. LED updates are one message per pad, which is fine over USB; over Bluetooth a full frame of 128 pads is slower. Other channels are not touched by the page, so the notes a keyboard plays on channel 1-15 still record as usual (the Grid page itself does not record).

#### Monome grid mode

**Config > GRID MONOME** (turn the encoder) makes the unit a **monome grid** (128, 16 x 8) for norns, serialosc, Max and Max for Live, VCV Rack, SuperCollider and other hosts that speak the monome serial protocol ("mext"). Use a USB **data** cable. **Back** leaves the mode.

- **What happens:** the USB connection re-enumerates (USB MIDI drops for about half a second) and the unit shows a USB serial port next to its MIDI port, with the USB names a monome host looks for: manufacturer and product `monome`, and a serial number `m` plus 7 digits (made from the chip's ID, so it is the same every time). Leaving the mode restores the normal names. A host such as norns or serialosc should then list it as a grid of 16 x 8.
- **Protocol:** the device side of mext, following libmonome: the system queries (query, id `oxi-monome`, grid size 16 x 8, offsets, firmware version), the LED messages (on, off, all, 8 x 8 map, row, column, global intensity, and the 16-level messages: one LED, all, map, row and column, four bits a level) and key up / down messages. Ring, tilt and encoder messages are read and ignored. The LEDs are white, 16 levels under the grid's intensity.
- **Unlike the official firmware,** the sequencer keeps running underneath (the pads belong to the host while the mode is on), and the MIDI interface stays on the bus next to the serial port; Bluetooth MIDI works as usual. The Grid page's cells show the USB link (`WAIT` until a host opens the port), the bytes received and the key messages sent.
- **Testing without serialosc:** `tools/oxi_monome_check.py` (Linux, standard library only) does the host side of the handshake, prints what the unit answers, sweeps the LEDs and prints key presses. The protocol code is `src/mext.c`, tested on the PC (`test/test_mext.c`).
- **Not tried yet on real hosts** (norns, serialosc, Max) when this was written: if a host does not list the grid, the USB names and the serial number are the first things to look at (`lsusb -v` shows them).

### CV/Gate assignment

In Config, turn **CV/GATE** to open the page (**Back** leaves it). As on the original firmware, the 16 pad columns are split in two: **columns 1-8 are CV 1-8 and columns 9-16 are Gate 1-8**. Tapping a pad selects that output.

- **Top four rows: the source track.** Tap a row to make that output follow track 1-4; hold **Shift** to see and pick track 5-8 (the rows then show tracks 5-8, and go back to 1-4 when you let go). **Enc 4** (SEQ) also sets it. Several outputs may follow the same track.
- **Bottom four rows: the mode.** Picking one loads that mode's defaults. The encoders show the parameters of the selected output:

| Output | Mode (row 5 to 8) | Encoders |
|---|---|---|
| **CV** | **PITCH** | **VOICE** (LOW = the lowest held note, 1-4 = that note counted from the lowest, for chords and poly tracks), **OFFST** (-24 to +24 semitones), **FMT** (1 V/oct or 1.2 V/oct) |
| | **VELOCITY** | The step's velocity as 0 to +5 V, held until the next note |
| | **ENVELOPE** | An attack / decay envelope on every note, 0 to +5 V: **ATTK** and **DECAY**, about 1 ms to 2 s |
| | **MOD** | **SRC**: the track's LFO, its last step LOCK, or one of its four modulation LANES, as 0 to +5 V |
| **Gate** | **GATE** | **KIND**: GATE (high while a note is held), V-TRIG (a short positive pulse, shown `VTRIG`) or S-TRIG (idle high, a short low pulse, shown `STRIG`); **LEN** (the pulse length, 1-100 ms); **LANE**: in a Multitrack, only that lane (ALL = every lane), so each gate can be one drum |
| | **CLOCK** | **PPQ**: a 5 ms pulse at 1, 2, 4, 8 or 24 pulses per quarter note while the transport runs |
| | **ACCENT** | A gate only for notes whose velocity reaches **THRSH**; **LANE** as above |
| | **THRESH** | High while the track's **SRC** (LFO, LOCK or a lane) is above **LEVEL** (0-100 %) |

**Undo** steps back through the page's changes and **Shift + Undo** forward again, 10 levels each way (a burst of encoder turns is one level; the Undo LED lights when there is something to undo). The history is cleared when a project loads.

The default is the factory routing: CV n and Gate n follow track n, pitch of the lowest held note and a gate. A lane routed to a CV output (TO CV OUT) still takes that output over. The assignment is saved with the project; a project on the factory routing keeps its older file format, so only projects that change it need this version of OXIDE. Hz/V pitch is not offered, and incoming MIDI CC or aftertouch is not a CV source.

The device appears over USB as a MIDI device named **OXIDE**.

---

## Safety, and what OXIDE writes to flash

OXIDE follows the SDK's rules ([AGENTS.md](https://github.com/OXI-Instruments/OXI-ONE-MK1-SDK/blob/main/AGENTS.md) there):

- It **never writes the processor's internal flash**, which holds the bootloader, and it does not touch the option bytes.
- It writes the **external flash only when you confirm a save or a delete**, never automatically or on a timer.
- The SDK protects the first 8 KB of the external flash (the official settings and your unit's factory CV calibration) and limits how fast sectors
  can be erased; OXIDE also checks every erase and stops if one is refused.
- **Pattern pool:** a project that uses patterns also writes its pool to up to 10 more sectors per copy, at **0x510000-0x6A0000** (1.6 MB, 20 slots x 2 copies x 10 sectors).
  The same rules apply to them: a sector is only erased if it is blank or already one of ours, a foreign sector in the way locks the save, and the pool of the newest copy
  is never touched by a save (it goes to the older copy, then the main sector, so a power cut keeps the previous project whole).
- **Where:** 160 KB at flash address **0x4C0000** (about 4.8 MB into the 8 MB chip): 20 slots of two 4 KB sectors, and another 160 KB right after
  it (to 0x510000) of spill sectors, one per copy, used only by a project that does not fit one sector. A save writes the older copy of its slot
  (its spill sector first, then its main sector), so a power cut mid-save keeps the previous copy. That spot was chosen from a **read-only map of one unit's flash**: the official firmware's
  data is at the start (up to about 2.3 MB) and in a few sectors at the very end, with about 5 MB blank in between.
  **Your unit may differ**, so the firmware only ever erases a sector that is **blank or already holds one of its own saves** (this includes the spill sectors);
  anything else is treated as someone else's data, the slot shows as `(LOCKED)` and is refused.
- A save briefly pauses playback (about 20 ms).
- The gate level is never switched to 10 V by loading a project; the Config menu asks first.
- The debug build also logs a read-only map of the flash (`oxi_one_debug.py log`), one character per 64 KB.

Earlier builds saved at the very end of the flash; those saves are no longer listed (their data is untouched).

---

## Saved project format

A project is a 16-byte header plus an image of up to about 5.2 KB. Versions up to 11 fit one 4 KB sector; **version 12** continues in the copy's
**spill sector** (with its own 16-byte header, `"OXSP"`, tied to the save by its counter) when the image is longer than 4080 bytes; the checksum covers the whole
image, so a copy whose spill sector is missing or damaged simply counts as unreadable and the other copy is used. The header is `"OXSQ"` (kept from the earlier name so existing saves still load), a version, a save counter and a CRC-32 over the image.
The image is variable length so that a full 8-track project fits:

| Version | Added |
|---|---|
| 3 | the first, unnamed format (all tracks Poly) |
| 4 | names |
| 5 | track modes and chord settings |
| 6 | multitrack lane notes |
| 7 | stochastic settings |
| 8 | matriceal matrices (packed 3 bits per cell) |
| 9 | an octave for each NOTE-matrix cell |
| 10 | arpeggiator and LFO; steps of Mono, Chord, Stoch and Matrix tracks keep **one note** (Poly and Multi keep four; version 20 adds notes 5-8) |
| 11 | clock division, lane MIDI channels, stochastic ranges, the song, sync options |
| 12 | ratchet and lock per step; humanize, track swing, CV mode and lock CC per track; song transpose, jump and once; the spill sector |
| 13 | bank select (MSB, LSB) and program per track |
| 14 | a ratchet code for each NOTE cell of a Matrix track |
| 15 | patterns: the current pattern number, each song section's pattern, and the pool of the other patterns in extra sectors (written only when a project uses patterns; otherwise a project is still saved as version 14) |
| 16 | modulation lanes: each lane's routing (12 bytes x 32), and the live pattern's lane values after the pattern pool in the extra sectors; the other patterns' lanes are inside the pool (written only when a project uses lanes) |
| 17 | the harmonizer source of each track (8 bytes; written only when a track harmonizes) |
| 18 | the CV and gate assignment of the 8 + 8 outputs (written only when one is not on its factory routing) |
| 19 | the PROB cells of Matrix tracks with their trig conditions (a byte a cell; written only when a cell holds a condition) |
| 20 | notes 5-8 of every step of Poly and Multi tracks (written only when a step holds more than 4 notes; an older OXIDE cannot read such a project) |
| 21 | repeat and accumulator: each track's limits, mode and trigger, then two bytes for each step that uses either (written only when something does; an older OXIDE cannot read such a project) |
| 22 | Multi tracks: each lane's own length and level (written only when one is set; an older OXIDE cannot read such a project) |

**All older versions still load** (missing settings take their defaults). Lane notes and matrices are only kept for tracks that are in
that mode when you save; the extra notes of a non-Poly track are not kept. The format code is `src/persist.c`.

---

## Development

### Layout

| Path | What |
|---|---|
| `src/seq.c`, `seq.h` | The engine: ticks (96 per quarter note, 24 per step), steps, modes, arp, LFO, division, song, stochastic and matrix logic. No hardware calls: it reports notes through callbacks, so it builds and tests on a PC |
| `src/persist.c`, `persist.h` | Projects in the external flash (all versions, delete, the erase safety rules) |
| `src/undo.c`, `undo.h` | The 10-level undo/redo history |
| `src/euclid.c`, `euclid.h` | Euclidean rhythm generator |
| `src/main.c` | The hardware glue: pads, buttons, encoders, LEDs, MIDI/CV/gates/clock, menus, dialogs, the arranger editor |
| `src/ui.c`, `ui.h`, `gfx.c`, `gfx.h`, `font.h` | Screen drawing into a frame buffer (pure code: also used by the PC preview) |
| `src/scales.h` | The 12 scales |
| `test/` | Host unit tests |
| `preview/` | Renders the screens on a PC |
| `tools/oxi_flash_raw.py` | Linux uploader through ALSA raw MIDI |
| `tools/oxi_grid_demo.py` | Demo and test of the Grid page over USB MIDI |
| `tools/oxi_monome_check.py` | Test of the monome grid mode: the host side of the monome handshake |
| `src/mext.c`, `mext.h` | The monome serial protocol (device side), host-testable |
| `src/monome_usb.c` | The USB serial port and the `monome` USB names of the grid mode |
| `installer/` | OXIDE Installer: the GUI (Tk) and its core (GitHub releases, checksum, MIDI upload) |
| `.github/workflows/installer.yml` | Builds the installer for Windows and Linux and attaches it to a release |
| `flash.sh` | Build, wait for bootloader mode, upload |
| `docs/screens/` | The rendered screen images used in this README |

### Tests (no hardware)

```sh
S="-fsanitize=address,undefined -g -Wall -Wextra -Isrc -I../sdk/bsp/include"
gcc $S test/test_seq.c   src/seq.c src/euclid.c -o test/test_seq   && test/test_seq      # engine
gcc $S test/test_fx.c    src/seq.c             -o test/test_fx    && test/test_fx       # arp and LFO
gcc $S test/test_ext.c   src/seq.c             -o test/test_ext   && test/test_ext      # division, song, ranges, rec helper
gcc $S test/test_perf.c  src/seq.c             -o test/test_perf  && test/test_perf     # ratchets, locks, humanize, swing, CV, song extras
gcc $S test/test_mod.c   src/seq.c             -o test/test_mod   && test/test_mod       # modulation lanes
gcc $S test/test_undo.c  src/undo.c src/seq.c  -o test/test_undo  && test/test_undo
gcc $S test/test_perform.c src/seq.c           -o test/test_perform && test/test_perform  # the Perform layer
gcc $S test/test_cond.c  src/seq.c             -o test/test_cond   && test/test_cond      # trig conditions
gcc $S test/test_outs.c  src/seq.c             -o test/test_outs   && test/test_outs      # CV / gate assignment data
gcc $S test/test_nudge.c src/seq.c             -o test/test_nudge  && test/test_nudge     # micro-timing
gcc $S test/test_mxcond.c src/seq.c            -o test/test_mxcond && test/test_mxcond    # trig conditions in the PROB matrix
gcc $S test/test_mext.c src/mext.c             -o test/test_mext   && test/test_mext      # monome serial protocol
gcc $S test/test_euclid.c src/euclid.c         -o test/test_euclid && test/test_euclid
gcc $S test/test_persist.c test/stub_storage.c src/persist.c src/seq.c -o test/test_persist && test/test_persist
gcc $S test/backup_pipe.c test/stub_storage.c src/backup.c src/persist.c src/seq.c src/euclid.c -o test/backup_pipe && python3 installer/test_backup.py test/backup_pipe
```

`test_persist` runs against a RAM stand-in for the SDK's storage layer with the same protection and erase rules. It checks round-trips of every
mode, compatibility with older versions (including hand-built version 10 and 11 projects), the worst-case size, spilling into a second sector, foreign data being left alone, torn writes,
refused erases, deleting, and that nothing is written outside the project area.

### Previewing the screens

```sh
gcc -Isrc preview/preview.c src/ui.c src/gfx.c src/seq.c -o /tmp/preview && mkdir -p preview/out && /tmp/preview
python3 -I preview/to_png.py preview/out      # needs Pillow
```

### Debugging on the unit

The default build includes the SDK's USB debug interface: `python3 ../sdk/tools/oxi_one_debug.py --port OXIDE info` and `... crash` read the
unit's state and the last crash. Build with `-DOXIDE_DEBUG=OFF` to leave it out.

---

## Troubleshooting

- **"Waiting for the OXI ONE FW Update MIDI port" never finishes:** the unit is not in bootloader mode or the cable is charge-only. Switch it off, hold
  **Mute**, switch it on (the display stays blank), and use a data cable. `amidi -l` (Linux) should list `OXI ONE FW Update`.
- **The upload stalls or the unit never answers on Linux:** use `tools/oxi_flash_raw.py` (see [Flash](#flash)).
- **A project slot shows `(LOCKED)`:** its flash sectors hold data that is not OXIDE's, so it is never touched. Use another slot.
- **"SAVE WAIT, RETRY" / "DELETE WAIT, RETRY":** the SDK limits how fast flash sectors may be erased. Wait a moment and try again.
- **Arp plays one note or stops early:** the arp runs for its **LEN** (default 4 steps). Hold Arp and turn Enc 4 to lengthen it.
- **Notes hang or the wrong channel is used in Multi mode:** lanes that share a note number share one channel (the first).
- **Rec records nothing:** it needs the transport running and any count-in over, a non-Matrix track, and for MIDI keys the same channel as the selected track.
- **A track is silent after switching the song off:** the song's mutes stay; unmute the track with Mute + SEQ.

---

## Limits and not done yet

- **Per-step chord types** (a different chord quality per step) are not built: every step of a Chord track shares the track's chord. (Since version 12
  a project can use a second flash sector, so there is room for it now.)
- Bluetooth MIDI needs the optional Bluetooth chip firmware (see [Bluetooth MIDI](#bluetooth-midi)).
- A pattern holds steps and matrices, not settings: track modes, chords, arp, LFO and the like are the same in every pattern, and a mode change affects all of them.
- An output carries one thing at a time: its pitch, velocity, envelope, a modulation (CV/Gate assignment, or CV MODE), or a modulation lane. Modulation lanes have no smoothing of their own on MIDI beyond the SMOOTH glide, and the four encoders are not live macros outside the modulation page.
- A ratchet plays the step's notes together (a chord is not strummed again on the repeats); an arpeggiator ignores ratchets.
- At most 8 notes per step, 8 tracks, 64 steps per track, 16 patterns per project (36 KB of pattern memory), 20 projects, 32 song sections.
- Only the **OXI ONE MK1** is supported.
- OXIDE has been tested on one unit; the newest features (ratchets, locks, humanize, CV modulation, the song's transpose, jump and once, and the two-sector project format) have had the least hardware testing.

---

## Credits and licence

OXIDE is built on the OXI ONE MK1 SDK by OXI Instruments (MIT licence), which is not included here: it is expected next to this repository as `sdk/`.
"OXI ONE" and "OXI Instruments" belong to their owners; this project is independent of them.

OXIDE is free software: you can redistribute it and/or modify it under the terms of the **GNU General Public License, version 3 or (at your option) any later
version**. See [`LICENSE`](LICENSE). It is distributed in the hope that it will be useful, but **without any warranty**; use it at your own risk (see the safety section).
If you distribute a modified OXIDE (the source or a firmware image built from it), the GPL requires you to give the recipients the corresponding source under the same licence.

Copyright (C) 2026 eldontyrellcorp and contributors. The SDK and the libraries it brings are under their own permissive licences, listed in
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
