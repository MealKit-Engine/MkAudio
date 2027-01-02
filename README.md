# MkAudio

Sound event runtime for games, part of the [MealKit Engine](https://github.com/MealKit-Engine/MealKit) tool family. Free, MIT.

> **Beta (v0.x).** MealKit is under active development: APIs and file formats may change between versions, and projects are moved forward with the upgrade tool. Feedback and bug reports are welcome.

Game code plays an **event name** with parameters; how it sounds is data a sound designer edits:

```cpp
mkaudio::Mixer mixer;
mixer.init();
mixer.setEvents(events);                                   // std::vector<mkaudio::EventDef>
mixer.play("hit", {x, y, z}, {{"speed", 6.0f}});           // every frame: mixer.update(dt)
mixer.playMusic("explore");                                // switches on the next bar
mixer.stinger("victory", mkaudio::Quantize::Beat);
```

The runtime (`mkaudio::Mixer`, built on [miniaudio](https://github.com/mackron/miniaudio)) handles, FMOD/Wwise style:

- containers: random (never the same clip twice in a row, clips can be likelier than others), sequence, switch, blend (crossfade along a parameter)
- a start delay, fade in and out, and playing again after a random pause (birds, creaks)
- random volume and pitch, parameter curves for volume, pitch and low-pass
- 3D position with three falloff shapes and Doppler, buses with volume and peak meters
- events inside events (`event:NAME` as a clip), and `playWith` for a sound the game chooses at run time
- VCA faders: one volume over several buses, wherever they are in the tree
- bus effects: high-pass and 3-band EQ, compressor (also driven by another bus: a sidechain), echo, reverb, limiter
- 19 kinds of effects in any order on buses and on single events (distortion, chorus, flanger, pitch, tremolo, radio, convolution with a recording of a room, ...), and sends to other buses
- HDR: a loud sound pushes the quiet ones down instead of clipping
- instance limits with stealing (oldest, quietest, none), cooldowns, same-frame grouping
- voice management: a cap on mixed voices, inaudible loops become virtual and resume in place
- subtitles for sounds that carry a caption key
- dialogue lines: `say("hello", pos)` plays one line at a time, the higher priority first; a line that waited too long is dropped and its subtitle lasts as long as the line
- clip banks: events with `bank forest` have their clips in memory only between `loadBank("forest")` and `unloadBank("forest")`; `Desc::clipBudgetBytes` logs a warning when the clips in memory pass it
- loading beside the game: `Desc::loadInBackground` decodes the clips without a bank on the host's jobs (`bankLoaded("")` says when they are there) and has them read the files of streams and music; what needs a file that isn't read yet begins a moment later
- occlusion: the game reports how blocked each 3D voice is (`emitters()` → its own rays → `setOcclusion()`), the voice gets quieter and muffled
- reverb (Freeverb) on buses that ask for it, moving smoothly to new values (`setReverb`, e.g. from reverb zones)
- ducking (a bus goes down while another one sounds) and snapshots (bus volumes, low-pass and effect values, faded in and out by priority and intensity: `setSnapshot("pause", true)`), output presets for headphones, TV or night (`setOutput`)
- game values that move the mix: a curve from a global parameter turns a bus (volume, low-pass, effect values, sends) or a snapshot's intensity, without code of the game's
- interactive music: tracks with BPM and time signature switch on the next beat or bar, scheduled to the PCM frame, with a crossfade;
  a loop region, so an intro plays once; stems that come in one by one along a parameter (`setGlobalParam("tension", x)`), stingers on the next beat/bar

Events and buses live in one text file that merges in git (`mkaudio/Events.h`, in a MealKit project `assets/sounds.events`):

```text
# MealKit audio events. Edit them in MkAudio or by hand
@format audio-events 2

mixbus ambience
parent music
volume 0.6

mixbus music
eqMid -2
compressor true
sidechain voice

mixbus sfx
reverb true

mixbus master
limiter true
ceiling -1

snapshot pause
fade 0.25
volume music 0.6
lowpass sfx 900

music explore
stems music/explore_bass.ogg music/explore_drums.ogg
bpm 96
stemParam tension

event hit
clips sounds/hit_1.wav sounds/hit_2.wav sounds/hit_3.wav
param speed
paramMax 15
volumeAtMin 0.2

event birds
clips sounds/bird_1.wav sounds/bird_2.wav
weights 3 1
repeatMin 4
repeatMax 12
falloff inverse
bank forest
```

### Presets and parts (format 3)

An event can start from a **preset** and be made of **parts**: parameters, modulators, curves, and clips, groups and tracks inside each other. A header line declares a part, `<id>.<key> <value>` sets it, and `<id>.in <parent>` nests it, so every line says what it belongs to and two people's changes merge line by line.

```text
@format audio-events 3

preset footstep
volumeRandom 0.1
maxDistance 25

event step
base footstep
container switch
param surface
parameter surface
surface.max 1
surface.state grass 0
surface.state wood 1
group grass shuffle
grass.clips sounds/grass_1.wav sounds/grass_2.wav sounds/grass_3.wav
grass.when grass
clip wood sounds/wood.wav
wood.when wood
wood.volume 0.8

event engine
clips sounds/engine.wav
loop true
parameter rpm
rpm.max 7000
rpm.speed 4000
modulator shake lfo
shake.rate 6
curve rpm pitch 0:0.6 3000:1:smooth 7000:1.5
curve shake volume 0:0.9 1:1
```

| Line | Declares |
|---|---|
| `parameter ID` | a value of the game or a built-in one (`.source distance`, `angle`, `speed`), with a range, a speed limit and names for values (`.state`) |
| `modulator ID lfo\|adsr\|follower` | something that moves by itself, 0 to 1 |
| `curve SOURCE TARGET X:Y[:SHAPE] ...` | a parameter or modulator on `volume`, `pitch` or `lowpass` of the event or of one part (`wood.volume`); shapes: `hold`, `smooth`, `in`, `out`, `exp` |
| `clip ID PATH`, `group ID CONTAINER`, `track ID` | the structure |
| `marker ID SECONDS` | a named time |

An event keeps the preset's values where it has no line of its own. A part of the preset is changed in place (`wood.volume 1`), a header of a kind replaces all parts of that kind, and `none curves` (`parameters`, `modulators`, `structure`, `markers`) drops them.

How it plays:

- A **parameter** takes the value set on the sound (`play`, `setParam`), then its `.source`, then `setGlobalParam`, then its default. The game can pass a state instead of a number: `mixer.play("step", at, {mkaudio::stateParam("surface", "wood")})`, `mixer.setParam(h, "surface", "wood")`. It stays in its range and moves at most `.speed` a second; a new sound starts at its value. A number that isn't finite, or a state the parameter doesn't have, leaves the last value as it is.
- **Modulators** move once per `update()`, and volumes are eased over 10 ms in between, so an lfo works up to about 20 Hz. An `adsr` begins with the sound; if it turns the event's volume, `stop()` plays its release first. A `follower` reads the level of a bus.
- **Curves** on the same volume or pitch multiply, on lowpass the lowest counts.
- A **group** picks from its clips and what is inside it. In a switch `when` is a state or a number (the nearest within 0.5 plays, else a child without `when`, else nothing). In a blend it is the value where that child is full. Without `.param` a group goes by the event's `param`.
- `Mixer::values` and `Mixer::parts` say what moves and what plays right now.

Picking and placing (these also work in an event that is only a list of clips):

- `shuffle` plays every clip once in random order, then again. `avoid N` keeps a random container from picking its last N once more (1 by default). Both count per event and per group, and go on when the file is read again.
- `chance` 0.3: three plays in ten sound (the others are dropped with the reason `chance`; a repeating event waits for its next turn). `ID.chance` leaves that part out.
- `scatterMin`, `scatterMax`, `scatterHeight`: each play sounds at a random place on a ring around its position. 2D plays have none.
- `ID.from`, `ID.to`, `ID.fadeIn` and `ID.fadeOut` cut and fade a clip, in seconds of the file. A clip that loops fades in once and never out.
- `ID.loopFrom` and `ID.loopTo` are the loop region of a clip that loops: it plays from `ID.from` to `loopTo` once, then `loopFrom` to `loopTo` again and again, exact to the sample. Left out they are `ID.from` and the end of what plays. Only for clips in memory: a streamed one loops whole (and so does one whose region can't be, which the checks report).

An event gets a **timeline** from a `track`, a start or end part, a `length`, or an `.at` in a layer:

- What is on a track plays at its `.at` (seconds), exact to the frame. Groups on tracks pick as always, and layers inside have times of their own. Everything outside of tracks begins at 0. Pitch changes the clips, not their times.
- `loop true` brings the whole round: from `loopStart` to `length` (0: where the last part ends), and each round is picked again, up to 0.2 s before it begins: a parameter that changes later counts from the round after. A clip that plays once rings on over the seam, one that loops is cut there. With only start and end parts and nothing else of a timeline, the clips loop by themselves as before.
- `ID.part start` plays first and the rest comes right after it; the rest is picked up to 0.2 s before the start part ends, not when the sound is played. `ID.part end` plays when the sound is stopped, while the rest fades (at least 10 ms) and goes on coming round. Stopped during its start part, a sound skips the rest. While its end part plays, a sound still counts for `maxInstances`. It doesn't come when the sound is paused, out of hearing, pushed out by another, or stopped a second time.
- `fadeIn` works on a looping event with a timeline. A timeline out of hearing goes on counting and comes back where it would be, also when it doesn't loop.

Markers are only read and written so far. `folder weapons/guns`, `tag loud combat` and `color e06c4a` sort the tool's list: the mixer doesn't read them, and a preset doesn't hand them on.

An event without parts and parameters runs exactly as before: it gets nothing extra to compute. `fadeIn` does nothing on a looping event without a timeline, as it always was: existing files keep their sound (an `adsr` with an attack fades a loop in).

Files without any of this are still written as format 2, byte for byte as before, so older versions read them. A version before 0.8 reads a format 3 file too, but only warns and leaves out what it doesn't know. `mkaudio/Events.h` has the whole format, and `changePreset`, `setBase`, `applyChange` (one edit for several events), `expandClips` and `forEachClip` for tools.

### Mixing: effects, sends, HDR, snapshots (format 3)

```text
mixbus hall                      # a return is a bus like any other
effect verb convolution
verb.ir sounds/ir/church.wav
verb.dry 0

mixbus weapons
parent sfx
send hall 0.25
effect glue compressor
glue.threshold -20
effect grit distortion
grit.drive 6

event radio_call
clips sounds/call.wav
effect phone radio
phone.mix 0.9
send hall 0.1
parameter far
curve far send.hall 0:0 1:1
curve far phone.noise 0:0 1:0.3

snapshot underwater
priority 10
volume music 0.4
set weapons grit.drive 0
set weapons send.hall 0.8
set sfx eqHigh -12

snapshot night
output true
set master night.on true
```

| Line | Where | Meaning |
|---|---|---|
| `effect ID KIND` | mixbus, event, preset | the order of the lines is the order the sound goes through. The first 8 of a bus and 4 of an event play |
| `ID.key VALUE` | the same | a value of it, from the table below. `ID.on false`: bypassed |
| `send BUS AMOUNT` | the same | a copy to another bus, 0 to 4, after effects and volume. 8 per bus, 4 per event; the last line of a bus counts |
| `priority N`, `output true`, `set BUS WHAT VALUE` | snapshot | WHAT: `ID.key`, `ID.on`, `send.BUS`, or a number of the bus itself (`eqHigh`, `compThreshold`, `ceiling`, `duckVolume`, ...) |
| `loudness DB` | event, preset | how loud it is in the world, for HDR (0) |
| `hdrWindow DB`, `hdrRelease SECONDS` | mixbus | HDR (0 = off, 0.5) |

#### A game value moves a bus or a snapshot

```text
mixbus sfx
send hall 1
parameter health
health.max 100
health.default 100
curve health volume 0:0.4 100:1
curve health lowpass 0:800:exp 100:20000
curve health send.hall 0:0.8 100:0

snapshot underwater
parameter depth
depth.max 5
curve depth intensity 0:0 5:1
volume music 0.4
```

A `parameter` of a `mixbus` or `snapshot` block is declared as in an event and has the value of the global parameter of that name (`setGlobalParam`, a `do ... set` line
of an event; in MealKit also a reaction of `assets/game.feedback` with `globalParam`), else its default, else its `min`. `.speed` limits how fast it moves.

| Curve of | Target | The value |
|---|---|---|
| a bus | `volume` | times the volume of the file |
| a bus | `lowpass` | Hz, 0 = off; of this and the snapshots the lowest counts |
| a bus | `send.BUS` | times the amount of that `send` line |
| a bus | `ID.key`, `ID.on`, or a number of the bus (`eqHigh`, `compThreshold`, ...) | the value itself; snapshots set from there, and `setEffect` has no say |
| a snapshot | `intensity` | 0 to 1: how much of it is heard. It is then on by itself (`setSnapshot` has no say), `setSnapshotIntensity` multiplies it, and it moves within the snapshot's `fade` |

An output preset takes no curve. `Mixer::resetMixParams` forgets the values these curves go by (a match is over). A file with such lines is a format 3; an older reader
plays it without them and warns.

| Kind | Keys: default (range) |
|---|---|
| `eq` | `highpass` 0 Hz (0 = off, to 20000), `eqLow` `eqMid` `eqHigh` 0 dB (±24), `eqLowHz` 200, `eqMidHz` 1000, `eqHighHz` 5000 (20 to 20000) |
| `compressor` | `threshold` -18 dB (-80 to 0), `ratio` 4 (1 to 50), `attack` 0.01 s (0 to 1), `release` 0.2 s (0 to 5), `makeup` 0 dB (±24), `sidechain BUS` (empty: its own sound) |
| `echo` | `time` 0.3 s (0.001 to 2), `feedback` 0.35 (0 to 0.95), `mix` 0.3 (0 to 1) |
| `reverb` | `room` `damp` 0.5, `width` 1, `wet` 0.3, `dry` 1 (0 to 1) |
| `limiter` | `ceiling` -1 dB (-60 to 0). The sound comes 5 ms later |
| `distortion` | `drive` 12 dB (0 to 60), `tone` 8000 Hz (100 to 20000 = off), `mix` 1 (0 to 1) |
| `chorus` | `rate` 0.8 Hz (0.01 to 20), `depth` 6 ms (0 to 30), `mix` 0.5 (0 to 1) |
| `flanger` | `rate` 0.3 Hz (0.01 to 20), `depth` 3 ms (0 to 10), `feedback` 0.5 (±0.95), `mix` 0.5 (0 to 1) |
| `pitch` | `semitones` 0 (±24), `mix` 1 (0 to 1). The sound comes about 25 ms later |
| `tremolo` | `rate` 5 Hz (0.01 to 40), `depth` 0.5 (0 to 1) |
| `radio` | `low` 300 Hz (20 to 5000), `high` 3400 Hz (200 to 20000), `drive` 12 dB (0 to 60), `noise` 0.02, `mix` 1 (0 to 1) |
| `convolution` | `ir FILE`, `wet` 0.3, `dry` 1 (0 to 1), `gain` 0 dB (±24). Recordings are brought to one loudness, only 10 s of them count, and the wet sound comes 512 frames (about 11 ms) later |
| `stereo` | `width` 1 (0 = mono, to 2), `cross` 0 (0 to 1: each ear hears some of the other side, for headphones) |
| `filter` | `type` lowpass (`highpass`, `bandpass`, `notch`, `peak`), `cutoff` 1000 Hz (20 to 20000), `q` 0.71 (0.1 to 20), `gain` 0 dB (±24, of a peak) |
| `gate` | `threshold` -40 dB (-80 to 0), `range` -80 dB (how far down it turns), `attack` 0.002 s (0 to 0.5), `hold` 0.05 s (0 to 2), `release` 0.15 s (0 to 5) |
| `phaser` | `rate` 0.4 Hz (0.01 to 20), `depth` 0.8 (0 to 1), `feedback` 0.4 (±0.95), `mix` 0.5 (0 to 1) |
| `crusher` | `bits` 8 (1 to 16), `sampleRate` 11025 Hz (100 to 48000), `mix` 1 (0 to 1) |
| `parametric` | four bands: `freq1` 100 to `freq4` 8000 Hz (100, 500, 2000, 8000; 20 to 20000), `gain1`..`gain4` 0 dB (±24), `q1`..`q4` 1 (0.1 to 20) |
| `multiband` | `lowSplit` 200 Hz (40 to 1000), `highSplit` 2500 Hz (1000 to 12000), `lowThreshold` `midThreshold` `highThreshold` -18 dB (-80 to 0), `ratio` 3 (1 to 50), `attack` 0.01 s (0 to 1), `release` 0.15 s (0 to 5), `lowGain` `midGain` `highGain` 0 dB (±24) |

The tool draws the curve of an `eq`, `filter` or `parametric` above its values; `effectResponseDb` is that curve in code.

**VCA faders.** `vca NAME VOLUME` (before the first block, with the materials) makes a fader, and `vca NAME` under a `mixbus` puts that bus on it. It turns each of its buses, on top of their own volume, without routing anything. The game's `setVcaVolume(name, volume)` comes on top. In the tool the faders are above the buses, and a bus picks one in its menu (**VCA fader**).

`mkaudio::effectKeys(kind)` and `busKeys()` are these tables in code. A value outside its range plays as the nearest one.

- **On a bus** the effects come after the older ones it has at a fixed place (`eqLow`, `compressor`, `echoTime`, `reverb`) and before its `limiter`. The bus volume and what `setBusVolume` leaves go in. Values move within about 20 ms, and turning an effect on or off fades over 10 ms.
- **On an event** every sound has effects of its own; its volume and distance come after them. When the sound ends `playing` is false at once, but its effects ring on until they are quiet, 10 s at most, and 32 sounds at a time. A `convolution` belongs on a bus: on an event each sound works out its own.
- **Sends** lead to a bus, which can have effects, a parent and sends again. One that would lead back to its own bus, through sends and parents, is left out with a warning (the earlier line of the file wins), and so is one of `master`. Each bus on the way takes one frame, so a copy that goes through one more bus than the dry sound comes one frame later.
- **Curves** of an event can turn `send.BUS` (times the amount) and `ID.key` (the value itself).
- **HDR**: the loudest sound on a bus with `hdrWindow` plays at full level, the others as many dB under it as they are quieter in the world, and what is more than the window under it isn't heard and frees its voice. Its loudness is `loudness` plus what volume and distance make of it, so a far explosion can still be the loudest. With a window of 30, a gun (0) under an explosion (20) plays at -20 dB, a step (-20) is gone, and both come back within `hdrRelease`. Alone, the step plays at -20 dB. It counts for all buses inside; music takes no part (use `duckBy`).
- **Snapshots** of one priority multiply their volumes as before. One of a higher priority covers the volume and low-pass that lower ones set on the same bus, as far as it is on. `set` values start at the file's value and go to the snapshot's, lower priorities first; frequencies, times and ratios move evenly in octaves. `set` can't turn on the older `echoTime` or `compressor` of a bus that the file has off; for `effect` lines `ID.on` does.
- **Output presets** (`output true`) are for how the player listens. `setOutput` turns on one at a time and `setSnapshot` none. They come on top of all snapshots, whatever the priority.

A project without these lines gets no node, buffer or extra work from them. A version before 0.12 warns about the lines and plays without.

### Actions: what an event does beside sounding

`do WHEN VERB ...` lines of an event or preset, so a designer can change other sounds, the mix or the music without game code:

```text
event boss_roar
clips sounds/roar.wav
do start snapshot fear on
do start stop birds fade 1
do start play rumble with            # follows this sound and stops with it
do start music boss after 0.5
do end snapshot fear off
do end set weather storm
```

WHEN is `start` or `end`. The verbs are `play EVENT` (where this sound is, with its parameters; `with` keeps it to this sound), `stop EVENT` (of its own name: the others), `snapshot NAME on|off`, `set PARAMETER VALUE` (global) and `music TRACK|none`. Each takes `after SECONDS`, and `stop` and `music none` a `fade SECONDS`. A `start` action that still waits is dropped when the sound is stopped or cut, but not when it is over by itself. A sound that never started does nothing, and `stopAll` starts nothing. In the tool this is the **Actions** section of the Event panel, and Problems reports names that aren't there and events that start each other for ever.

### Events inside events, and sounds from the game

A clip called `event:NAME` isn't a file: where it would play, that event starts. So a random or sequence list can choose between events (`clips event:yell event:grunt`), and a timeline or layer can hold one at its time (`clip late event:boom` with `late.at 0.5`). The inner event plays with its own bus and settings, where the outer one is and with its parameters; `weight`, `volume` and `pitch` of the part count. The outer sound lasts until the inner ones are over, stopping it stops them, and they go at most 8 deep. In the tool this is **Add event** under the clips.

`playWith("say", "path/to/recording.wav", position)` (and `play2DWith`) plays an event with a sound the game chose, for a recording of the player or a downloaded line. The file takes the place of the part called `slot`, or without one of every clip that would play; bus, volume, effects and 3D are the event's. The length of a timeline is still that of the clips in the file, so give such an event a `length` or a loop if it needs one.

### API

`mkaudio::loadEventFile` reads it (keys left out keep their defaults) and `saveEventFile` writes it back the same way.

Clip files are opened from disk by default. When they live in a pack file or memory, set `Desc::readFile` (path → whole file bytes); the mixer reads clips, streamed music included, through it.

Mixing from the game:

- `setSnapshotIntensity("underwater", 0.5f)`: how much of a snapshot is heard, moving within its fade.
- `setOutput("night")`: the output preset the player chose, `""` for none. Call it as often as you like: the same name does nothing, a name the file doesn't have (yet) is logged once and starts as soon as it is there, and it stays when definitions are read again.
- `setEffect("weapons", "grit", "drive", 12.0f)`: a value of a bus's effect (or `"on"`), until the next `setBuses`. Snapshots go from there.
- `buses()` has each bus's sends and effects as they are now with what compressors and limiters turn down, `snapshots()` intensity and priority, `hdr()` the loudest level of each HDR bus, and `voices()` what HDR does to a sound.
- `stopAll()` also cuts what still rings.

For tools, and none of it costs anything while it isn't used:

- `Mixer::setAudition` mutes and solos events and buses. Silenced sounds go on unheard and come back where they would be.
- `Mixer::setSpectrum("sfx")` and `spectrum(bands, db)` give the spectrum of one bus, 20 Hz to 20 kHz.
- `Mixer::reloadClip(file)` reads a clip again after its file changed; sounds and music go on at their place with the new one, and convolutions take a new recording. While a program is still writing the file it returns false and the old one stays: try again later.
- `Desc::streamFromMemory` lets streams play from the whole file in memory (`Stats::streamBytes`). Set it wherever files can change while they play: miniaudio crashes when a file it streams from the disk is written over in place. It sounds the same; a shipped game leaves it off.
- `mkaudio/Clips.h`: `readWavMarks` reads the markers and the loop in a WAV, `groupClips` finds files that are one sound (`hit_1.wav` .. `hit_5.wav`).

## MkAudio (the authoring tool)

`MkAudio` is the app sound designers use: a list of events, every setting of an event with distance graphs and curves to edit point by point (double-click adds, drag moves, right-click has the shapes), parameters and modulators with a graph that moves while the sound plays, clips picked from the project's `assets/`, buses with parents, mix volumes, reverb, ducking and live meters, music tracks (stems, tempo, transitions; preview with the stem parameter and stingers), snapshots and a reverb preview, preview through the same runtime the game uses (a slider for each parameter, names for its states, distance and occlusion; a measured parameter can be overridden), undo, and a live connection to a running MealKit game or editor of the project (play the event in the game, see the game's voices, dialogue lines and buses; saving updates the game at once).

**Playing**: the Preview panel (and the Music tab, for a track) has play or pause, stop, loop and the time, under the waveform of what plays. A press on a waveform plays from that point, a drag moves through the sound, and the flag it leaves is where play starts the next time; stop goes back to the flag, a second stop to the beginning. Space plays or pauses, F5 plays from the start, Esc stops, L loops. The waveforms in a clip list play that file alone, without the event's volume, pitch or bus. "..." in the Preview panel has the rest: say the event as a dialogue line, play it in the game. The library side is `Mixer::pause`, `seek`, `playhead`, `playFile` and `playMusicFrom`.

```sh
build/linux/bin/MkAudio --project   # build/<os>/bin <MealKit project folder>
```

Every action is in one command table: Ctrl+P opens the command palette, F1 lists the shortcuts (click one to change it; kept in `shortcuts.txt` in the app's folder), and `--command <name>` / `--palette <text>` drive them from the command line.

Without a project it starts on the suite's recent projects and [Open folder...]. The project menu at the right of the menu bar switches projects (unsaved edits are asked about first) and opens this one in the editor or another tool. Unsaved work is kept in the user's folder every 10 seconds; after a crash the next start offers to recover it. The **History** panel lists every undo step by name, and a click goes to it. The status bar at the bottom shows unsaved work, the file and the number of events.

Golden render tests: `MkAudio --golden --project <folder>` renders every event alone without a device (2D, fixed seed, parameters at their defaults) and compares its loudness over time (rms and peak per 10 ms, in dB) with `<project>/tests/audio/<event>.golden`, within 1.5 dB above -60 dB, so a changed clip, curve or bus fails while float noise between compilers does not. A missing file is written; `--update` rewrites them after an intended change, `--event <name>` runs one, and `--music` adds the music tracks (`<track>.music.golden`; a `<track>.script` beside it says what happens in the render, one line each: `SECONDS param NAME VALUE`, `play TRACK`, `goto SECTION`, `stinger EVENT`). It prints `GOLDEN ok|new|updated|FAIL <event>` and exits with 1 on a failure. The library side is `mkaudio/Golden.h` (`renderEnvelope`, `compareEnvelopes`).

**Loudness**: the Loudness panel shows how loud the preview is as people hear it (LUFS, ITU-R BS.1770: now, over 3 s, over the whole time) and its highest true peak, and **Measure loudness** lists every event and music track at its game volume, so one that is far louder than the rest stands out. A sound louder than 0 dBTP distorts: turn on **Limiter** in a bus's effects (`limiter true`, `ceiling <dB>`; usually on `master`), which turns the bus down for the moments that would pass the ceiling (5 ms look-ahead). Neither costs anything when off. Without a window: `MkAudio --loudness --project <folder> [--event <name>] [--max-peak <dB>]` prints the same table and exits with 1 when a sound can't be read or passes the peak. The library side is `mkaudio/Loudness.h` (`LoudnessMeter`), `Mixer::setLoudnessMeter` and `mkaudio/Golden.h` (`measureEvent`, `measureMusic`).

**Spectrum** in the same panel shows how loud each pitch of a bus is now, with a line for the peaks (`Mixer::setSpectrum`).

**Bring to** in the same panel sets the volume of the selected event, or of every event, so its loudest 400 ms comes to the level you give (`mkaudio::matchedVolume`).

**Presets** keep values many events share, e.g. the distance and volume of every footstep. Pick one in the **Preset** row of an event, or choose "Make a preset from this event" there (its clips, parts and subtitle stay its own). What differs from the preset is bold; a click on its name offers **Back to the preset**. The presets are a section above the events: click one to edit it, and every event made from it follows, except where it has a value of its own. Renaming one renames it in those events, and deleting one leaves them their values. What no longer fits after a change (a volume of a group the preset doesn't have any more) is dropped, and a notice lists it.

**Clips, groups and tracks**: the Clips section of an event is a tree. Drag a row to reorder it, onto a group to put it in, or under **Start**, **Sustain** and **End**; Ctrl+click picks several, a right-click has the rest (group them, take a group apart, duplicate, play at the start or when the game stops it), Delete removes them. The button at the right end of a row opens its settings: container, "Don't repeat", the parameter a switch goes by and the value a part plays at, chance, weight, volume, pitch, trim, fades, loop. A plain clip becomes a part with its first setting, and the event sounds the same. In a preset's event a part of its own is bold, and so is each setting inside it.

**The event list** has folders, tags and colors, kept in the events file: drag rows onto a folder, a right-click has the rest, and `tag:combat` in the search finds a tag. Ctrl and Shift click select several events: what you change in the Event panel then goes to all of them, and "(mixed)" marks a setting that differs. Mute and solo (row menu, and M and S in the Buses panel) are only for listening and never saved; the status bar says when they are on.

**The mixer** (Buses panel) has a strip for each bus: its effects, its sends, level with peak, fader, mute and solo, and a yellow line for what compressors and limiters turn down. A bus stands after the one it goes into, buses others send to at the right, `master` last. **Faders | Table** switches to the list. A click on a name changes what the bus goes into. A click on an effect opens its values, its dot turns it off, and a drag moves it to another place or bus (Ctrl copies). **Built in** holds the effects every bus has at a fixed place; "Change to free order" there turns EQ, compressor and echo into effects you can move. **+ Send** gives a copy to another bus, or makes a new one with a reverb for it. A fader or knob drags up and down, Shift is finer, a double-click is 0 dB.

**Effects and sends** of an event are a section of the Event panel, also of a preset and of several events at once. Curves can move their values and the sends. A convolution belongs on a bus: on an event every sound would calculate its own.

**Snapshots** (Mix panel) hold a volume and low-pass per bus and any effect value, send or number of a bus, with a priority and an intensity to try. **Set from here** is the quick way: while it is on, the Buses panel has a colored frame, and what you move there goes into the snapshot instead of the bus. **Output** adds the presets a player can choose from (headphones, TV, night) as effects on `master` that are off until then. The Loudness panel turns the chosen one off while it shows.

**HDR** is a switch in the "Built in" effects of a bus. Events under it get a **Loudness** in the Event panel: how loud they are in the world, with steps for a footstep, talking, a gun and an explosion. The strip then shows the window that is heard, with a line for each sound.

**Hear edits before saving** (Live panel, on at first) sends unsaved edits, mute and solo to the running game while you drag. Nothing is written: the game goes back to its file when you turn it off or close MkAudio. A game with an older engine says so there and still updates when you save.

**Assets** panel (a tab beside Events): the project's audio files with a search. Drag one onto an event's clips, a clip field, the event list or the Music panel, or to the window of another tool, or from there to here.

**Settings** (Ctrl+,) has the language, theme (dark, light, high contrast), size of everything and of text for the whole suite. **View > Layouts** keeps panel arrangements under a name. **Manual** (Shift+F1) opens the manual at this tool.

**Dropped files**: drop `.wav`, `.ogg`, `.mp3` and `.flac` files on the event list to make events (files that differ only in their number, `hit_1.wav` .. `hit_5.wav`, become one; event names are ASCII, so a Korean file name is written in Latin letters and other writing becomes `sound_` and a few digits), on the Event panel to add clips, on the Music panel to make a track with the files as stems. Files from outside are copied to `assets/sounds/`; the same file isn't copied twice, and another one of the same name gets a number, so nothing is written over. An `.mp3` or `.flac` becomes a `.wav` on the way in (16 bit, 24 for a FLAC that has more), since the mixer plays WAV and Ogg; one that is already under `assets/` gets the `.wav` beside it. Undo takes the events back, not the copies. When another program renders over a clip, MkAudio and the running game read it again.

**The waveform** of a selected clip opens large: the wheel zooms to the mouse, the middle button moves along, the lines at its sides trim, the dots at the top fade, and with Loop on the bar at the bottom is the part that repeats. Trim and loop points snap to where the wave crosses zero (hold Alt not to). **Play the seam** starts a second before the loop goes back and keeps playing while you move the points. Markers and a loop an audio editor wrote into a WAV are shown, and **Copy into the event** takes them. The first stem of a music track has the same for its loop and its markers. The audio file is never changed.

**Versions**: the clock beside the name lists what an event was in this session; a click plays one, "Go back to this" brings it back. The button next to it keeps the event as A while you go on in B, and `` ` `` switches between them.

**Soundboard** and **Top view** (View menu, closed at first) are for hearing sounds together. Drag events onto a board, give each a volume, a place, a start time and "Again every", and **Play all**; "In the game" starts them in the running game too, at its listener. In the top view, drag the sounds and the listener, and the tip of its arrow to turn it: distance and loudness follow at once. Boards are kept per project in your user folder, not in the project.

**Space** in the Event panel has the distances, the size (near a large sound it comes from all around) and a cone: louder in front, once game code says with `setDirection` where the front is. Drag the two angles on the dial. **Distance curves** adds a ready curve: duller far away, no direction up close, wide up close, more of a send far away. In the Preview panel you turn the sound, put a wall in between and switch **Headphones** on (HRTF, only in a build with Steam Audio). In the Top view an arrow shows where a sound with a cone faces.

**Materials** (View menu, closed at first) says what each kind of wall lets through: its volume and low-pass, by the `surface` of the object in the scene. `default` is for all others. The play button in a row plays the selected event through one such wall. Problems lists surfaces of the scenes that have no material. The Profiler lists for each 3D sound its distance, listener, how much is blocked and whether it comes through a portal, and draws the rooms, portals and listeners of the game from above (of an older engine, only which rooms the portals join).

**Timeline** (a tab at the bottom) puts clips and groups at times on tracks. "Use a timeline" moves what the event plays onto a first track without changing its sound; clips of a looping event go on looping by themselves where rounds of the whole would sound different. Drag a block to move it, also to another track; its edges trim, the dots in its upper corners fade. Blocks snap to each other, markers and the ruler's flags (hold Alt not to). A press on the ruler plays from there; the flags in its lower half are the end of the event and, with Loop on, where each further round starts. A double-click in the marker row adds a marker, a right-click on a track adds a clip at that time. The wheel zooms, Shift+wheel moves along. While it plays, the parts that are heard light up here, in the tree and in the Preview panel. Stop lets an end part play like the game does; a second stop cuts it.

**Markers** are named times the game is told about when the sound passes them. M adds one at the playhead, of the selected event or, while the Music panel has the focus, of the track; a right-click on the large waveform adds one there. The **Markers** section of the Event and Music panels lists them by time, with their names. Drag one on the waveform or in the timeline: in music it goes from beat to beat, elsewhere it snaps to what is near (hold Shift or Alt not to).

**Music with sections**: "Use sections" under the waveform of a track names its intro and its loop, and it sounds the same until you change something. The ribbon above the waveform shows the sections: drag one or its edges (from bar to bar, Shift for anywhere), right-click to split one or to change the tempo there. Below it are the jumps of the section you clicked: where to, at which point, on which condition. The earliest point comes first; at the same point the first line that fits wins, and a drag changes the order. The buttons above go to a section at the next bar, and the sliders stand for what the game says.

**Stems** with their own settings have a name, a volume, a curve for a parameter and a group that picks which of them play. A track has 8 stems at most, those in groups included. **Transitions to this track** says how the music goes over from one track or section to this one, where it lands and what fills the gap; **Try** plays it. A **playlist** (the + button) plays tracks in order, shuffled or at random. **Under stingers** turns a track down while a stinger plays. Renaming a track, section, marker, stem or parameter also renames it where other lines use it. With a running game, its sections and the whole track can be played there too.

**Callbacks**, a closed section at the end of the Preview panel, lists the last 20 things a listener of the game would hear while you play: started, ended and why, markers, bars and beats (`Mixer::listen`). It listens only while it is open.

**File > Write name header...** writes the names of events, music, snapshots, buses, parameters and markers as C++ constants, so a wrong name doesn't compile, and remembers the place for the next time in your user folder. A MealKit game doesn't need it: its build makes the header itself. Without a window: `MkAudio --header <file> --project <folder>` writes it and prints `HEADER ok|written|FAIL <file>` (`ok`: it was the same already and stays untouched), and `MkAudio --check --header <file> --project <folder>` fails when that file is missing or has other names. Two names that make the same constant (`ui.click`, `ui_click`) are both left out, and Problems says so. The library side is `mkaudio/Names.h`.

**Dialogue.** An event with a `dialogue` name is one line of a situation. Code says `say("greet", {{"health", 0.2f}})` and hears the line whose speaker and conditions are true, the one with the most conditions first. *Subtitle and dialogue* in the Event panel sets the dialogue, speaker, condition (`health < 0.3 and situation = combat`), the subtitle with its text in the preview language, later subtitles of a long line (also flags on the large waveform) and the mouth value: how far a mouth opens, and the lip shape of the vowel it hears (`mouthShapeOf("guard")`), in any language. The **Dialogue** panel says a line with values you choose, here or in the game, and tells why each other line isn't picked. Texts are written into `assets/strings/<language>.txt` with Save. Only the lines you changed are touched.

**Dialogue > Export table...** and **Import table...** exchange all lines with a spreadsheet as CSV (UTF-8). Columns: `id`, `dialogue`, `speaker`, `if`, `file`, `priority`, `base` and one `text.<language>` for each language. Only `id` is needed, a column that isn't there and an empty text change nothing. The event of a row is `line.<id>`, a new line without a `file` gets `voices/<speaker>/<id>.wav`, and `Stop there! {2.4} I said stop.` shows the second part from 2.4 s on (`{2.4}` with nothing behind it: no subtitle from there on, `{2.4} {todo}`: not translated yet). When an event `guard` and an event `line.guard` are both lines, the second has its whole name as the id. An import shows what is new, changed or gone before it does anything, and is one undo step. Without a window: `MkAudio --import-dialogue <file.csv> --project <folder>`. It exits with 0 also when rows or cells were left out, so look for `DIALOGUE warning` in what it prints. It writes nothing and exits with 1 when `sounds.events` has lines this version can't read.

**Recordings** lists the voice of each line in each language. A clip `voices/guard/hurt.wav` is looked for in `assets/voices/<language>/guard/hurt.wav`, then in the voices of the fallback language (English, else the first). Drop a WAV file on a cell to put it there, a recording is never overwritten. *Export missing...* writes the list for a recording session. *Make placeholders* lets a text-to-speech program on your computer speak what is missing. You choose it in **Dialogue > Voice program...**: the whole path of its file (not a `.bat` or `.cmd`), and its arguments one per line, for example

```text
--input
{textfile}
--output
{out}
```

It has to write a WAV file to `{out}` within 60 seconds and exit with 0. The setting is kept in your user folder, never in the project. Placeholders are listed in `assets/voices/placeholders.txt` with a hash, so a file you record over one counts as recorded. Problems warns about them. Without a window: `MkAudio --recordings --project <folder> [--language <code>]` prints `RECORDINGS missing|placeholder <language> <file> <event>` and exits with 0, also when lines are missing.

**Sounds without a file.** *Sound without a file* below the clips of an event adds wind, an engine or a short UI sound that MkAudio makes while it plays, or a ready one to begin with (storm, lorry, click, confirm...). Its values are sliders, a double-click brings the first value back, and **+** beside one lets a parameter move it: the storm of the game turns up the wind, the revs of a car turn the engine. *Add a gas pedal* makes the parameters `rpm` and `gas` of an engine, and then the pedal button lets you hear it rev. Wind and engines need *Loop*. *New variation* plays another roll of the dice, *Keep this one* makes it the one that always plays. *Render to WAV...* writes a file you can edit elsewhere, and offers to play that instead.

**Recording a session.** *Record* in the Profiler keeps what the preview or a running game played for up to 30 minutes: sounds, buses, music, parameters and what was dropped, with *With sound* also the last two minutes of what was heard. After *Stop recording*, drag on the time bar to see any moment again (Space plays it, the mouse wheel goes frame by frame). *Save recording...* writes a `.mkas` file, and *Live* goes back to what plays now. When the game crashes, the recording up to the last second is still there. Below the time strips, **CPU** shows how much of its time the audio thread needs and what each bus costs (measured only while it is open), and *Clips in memory* shows the banks, with *Unload* to hear the preview without one.

**Compression** in the Event panel says how the export packs the clips of an event: automatic (the project's setting for each platform), none, Ogg Vorbis or Opus. *Listen as shipped* lets a running game pack the first clip and plays the result, with its size before and after.

**Problems** checks the events as you edit: missing or unreadable clips, buses nobody defined, settings that do nothing, stems of different lengths, loops that aren't whole bars, long clips kept in memory, audio files nothing uses. In a project with code (a `CMakeLists.txt`), also names that code or `assets/game.feedback` plays and nobody defined (a double-click makes the event), and events nothing plays. For names built in code, a comment `// sounds: step_* door` says which are used. A click shows the event. Without a window: `MkAudio --check --project <folder> [--code <folder>]... [--max-memory <MB>] [--strict]` prints `CHECK error|warning ...` and exits with 1 on an error (with `--strict` also on a warning). The library side is `mkaudio/Check.h`.

**Profiler** shows the last 30 seconds of the preview or of the running game: how many sounds were mixed, the time they took, the master level, a row per event with a mark where a sound was dropped and why, and the memory each bank takes. It records only while its tab is open. A game with an older engine (before mkaudio 0.7.1) shows neither the drops nor the banks.

**Changing the file from a script or an AI agent**: `MkAudio --write sounds.events --from <text file> --project <folder> [--base <text file>] [--dry-run]` takes the whole new text, checks it like `--check`, prints the difference and writes it. A mistake the new text brings in keeps the file as it is and exits with 1; `--dry-run` never writes. `MkAudio --undo-write sounds.events --project <folder>` takes the newest one back, unless the file was changed since. `MkAudio --check-files --project <folder>` says what is wrong with the file that is there. How it works is in MealKit-Contract `docs/CONTRACT.md` "Writing asset files".

**Where a clip is used, and renaming it**: right-click a clip of an event. The window lists every place in the project that names the file and changes them with it; **Edit > Undo asset rename** takes the newest rename back. A voice file is renamed in all languages at once. Without a window: `MkAudio --uses <asset>`, `--rename-asset <asset> --to <path> [--dry-run] [--anyway]` and `--undo-rename [--dry-run]`, each with `--project <folder>`, for any asset of the project. How it works is in MealKit-Contract `docs/CONTRACT.md` "Asset references".

**File > Export Event to WAV...** writes the selected event as the game would play it alone (24-bit, 48 kHz, with its bus effects). `MkAudio --render <out folder> --project <folder> [--event <name>]` does it for every event. The library side is `renderEvent` and `writeWav` in `mkaudio/Golden.h`.

MkEditor lists it in its **Tools** menu when the folder with `MkAudio` and `mealkit-tool.txt` is in `%LOCALAPPDATA%\MealKit\tools\` (or pass `--tool-path build/<os>/bin` to the editor). Built with SDL3 and Dear ImGui.

## Build

```sh
cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release   # build/<os>: windows, linux, macos
cmake --build build/linux
ctest --test-dir build/linux --output-on-failure   # mixes without an audio device; mkaudio_window_* compares the window with tests/window
MKKIT_GOLDEN_UPDATE=1 ctest --test-dir build/linux -R mkaudio_window   # approves changed windows: look at the pictures before you commit them
```

`tests/regress/regress.sh <sample-coop checkout>` compares what files of format 2 sound like with 0.7.0, sample by sample (Linux, builds 0.7.0 once).

The library, the tests and the tool are built when this folder is the top-level project (`MKAUDIO_BUILD_TESTS`, `MKAUDIO_BUILD_TOOL`).

C++20. To use it from another CMake project, `add_subdirectory` this folder and link `mkaudio`; set `MKAUDIO_MINIAUDIO_DIR` and `MKAUDIO_STB_DIR` if your project already has miniaudio and stb_vorbis, otherwise the copies in `third_party/` are used.
The library includes no engine headers, so it can be used outside MealKit. MealKit vendors a pinned copy in its `third_party/mkaudio/`.

## Third-party code

| Library | Version | License | Use |
|---|---|---|---|
| [miniaudio](https://github.com/mackron/miniaudio) | 0.11.25+1df46ae (CVE-2026-32837 fix) | MIT-0 | devices, node graph, decoding, 3D |
| [dr_mp3, dr_flac](https://github.com/mackron/dr_libs) | dr_mp3 0.7.5, dr_flac 0.13.5 (dr_libs 48837c8) | public domain / MIT-0 | tool only: MP3 and FLAC imported as WAV |
| [stb_vorbis](https://github.com/nothings/stb) | v1.22 (stb 2c980bb) | MIT / public domain | Ogg Vorbis streaming; patched for broken files (lines marked `MealKit:`) |
| [SDL](https://github.com/libsdl-org/SDL) | 3.4.18 | Zlib | tool only: window, input, drawing |
| [Dear ImGui](https://github.com/ocornut/imgui) | v1.92.9b-docking (b48d1af) | MIT | tool only: user interface |
| [mkcontract](https://github.com/MealKit-Engine/MealKit-Contract) | see `third_party/mkcontract/VERSION.txt` | MIT | tool only: MealKit tool contract (live connection), copied with that repo's `tools/vendor.ps1` |
| [MkKit](https://github.com/MealKit-Engine/MkKit) | see `third_party/mkkit/VERSION.txt` | MIT | tool only: suite theme, widgets, strings, copied with that repo's `tools/vendor.ps1` |

## Third-party notices

`THIRD_PARTY_NOTICES.txt` holds the licenses of everything the program links or ships; every package has it. It is written by
`pwsh -NoProfile -File tools/gen_notices.ps1` from `third_party/<lib>/mealkit.txt` and the libraries' own license files, never by hand.
A new library needs that `mealkit.txt`; the `mkaudio_notices` test fails without it, or when the file is out of date (also after copying in
another version of MkKit or another library of ours).

## License

MIT, see `LICENSE`.
