# MkAudio

Sound event runtime for games, part of the [MealKit](https://github.com/MealKit-Engine/MealKit) tool family. Free, MIT.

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
- bus effects: high-pass and 3-band EQ, compressor (also driven by another bus: a sidechain), echo, reverb, limiter
- instance limits with stealing (oldest, quietest, none), cooldowns, same-frame grouping
- voice management: a cap on mixed voices, inaudible loops become virtual and resume in place
- subtitles for sounds that carry a caption key
- dialogue lines: `say("hello", pos)` plays one line at a time, the higher priority first; a line that waited too long is dropped and its subtitle lasts as long as the line
- clip banks: events with `bank forest` have their clips in memory only between `loadBank("forest")` and `unloadBank("forest")`; `Desc::clipBudgetBytes` logs a warning when the clips in memory pass it
- occlusion: the game reports how blocked each 3D voice is (`emitters()` → its own rays → `setOcclusion()`), the voice gets quieter and muffled
- reverb (Freeverb) on buses that ask for it, moving smoothly to new values (`setReverb`, e.g. from reverb zones)
- ducking (a bus goes down while another one sounds) and snapshots (sets of bus volume/low-pass, faded in and out: `setSnapshot("pause", true)`)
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

- A **parameter** takes the value set on the sound (`play`, `setParam`), then its `.source`, then `setGlobalParam`, then its default. The game can pass a state instead of a number: `mixer.play("step", at, {mkaudio::stateParam("surface", "wood")})`, `mixer.setParam(h, "surface", "wood")`. It stays in its range and moves at most `.speed` a second; a new sound starts at its value.
- **Modulators** move once per `update()`, and volumes are eased over 10 ms in between, so an lfo works up to about 20 Hz. An `adsr` begins with the sound; if it turns the event's volume, `stop()` plays its release first. A `follower` reads the level of a bus.
- **Curves** on the same volume or pitch multiply, on lowpass the lowest counts.
- A **group** picks from its clips and what is inside it. In a switch `when` is a state or a number (the nearest within 0.5 plays, else a child without `when`, else nothing). In a blend it is the value where that child is full. Without `.param` a group goes by the event's `param`.
- `Mixer::values` and `Mixer::parts` say what moves and what plays right now.

The runtime doesn't play these yet, it only reads and writes them: tracks and `.at`, `.part start` and `end`, markers, `length`, `loopStart`, a clip's `.from`, `.to`, `.fadeIn` and `.fadeOut`, `chance`, `avoid`, `scatter*`, and `shuffle` (which plays like `random`).

An event without parts and parameters runs exactly as before: it gets nothing extra to compute. `fadeIn` does nothing on a looping event, with or without them, as it always was: existing files keep their sound (an `adsr` with an attack fades a loop in).

Files without any of this are still written as format 2, byte for byte as before, so older versions read them. `mkaudio/Events.h` has the whole format, and `changePreset`, `setBase`, `expandClips` and `forEachClip` for tools.

`mkaudio::loadEventFile` reads it (keys left out keep their defaults) and `saveEventFile` writes it back the same way.

Clip files are opened from disk by default. When they live in a pack file or memory, set `Desc::readFile` (path → whole file bytes); the mixer reads clips, streamed music included, through it.

## MkAudio (the authoring tool)

`MkAudio` is the app sound designers use: a list of events, every setting of an event with distance graphs and curves to edit point by point (double-click adds, drag moves, right-click has the shapes), parameters and modulators with a graph that moves while the sound plays, clips picked from the project's `assets/`, buses with parents, mix volumes, reverb, ducking and live meters, music tracks (stems, tempo, transitions; preview with the stem parameter and stingers), snapshots (preview on/off) and a reverb preview, preview through the same runtime the game uses (a slider for each parameter, names for its states, distance and occlusion; a measured parameter can be overridden), undo, and a live connection to a running MealKit game or editor of the project (play the event in the game, see the game's voices, dialogue lines and buses; saving updates the game at once).

**Playing**: the Preview panel (and the Music tab, for a track) has play or pause, stop, loop and the time, under the waveform of what plays. A press on a waveform plays from that point, a drag moves through the sound, and the flag it leaves is where play starts the next time; stop goes back to the flag, a second stop to the beginning. Space plays or pauses, F5 plays from the start, Esc stops, L loops. The waveforms in a clip list play that file alone, without the event's volume, pitch or bus. "..." in the Preview panel has the rest: say the event as a dialogue line, play it in the game. The library side is `Mixer::pause`, `seek`, `playhead`, `playFile` and `playMusicFrom`.

```sh
build/linux/bin/MkAudio --project   # build/<os>/bin <MealKit project folder>
```

Every action is in one command table: Ctrl+P opens the command palette, F1 lists the shortcuts (click one to change it; kept in `shortcuts.txt` in the app's folder), and `--command <name>` / `--palette <text>` drive them from the command line.

Without a project it starts on the suite's recent projects and [Open folder...]. The project menu at the right of the menu bar switches projects (unsaved edits are asked about first) and opens this one in the editor or another tool. The status bar at the bottom shows unsaved work, the file and the number of events.

Golden render tests: `MkAudio --golden --project <folder>` renders every event alone without a device (2D, fixed seed, parameters at their defaults) and compares its loudness over time (rms and peak per 10 ms, in dB) with `<project>/tests/audio/<event>.golden`, within 1.5 dB above -60 dB, so a changed clip, curve or bus fails while float noise between compilers does not. A missing file is written; `--update` rewrites them after an intended change, `--event <name>` runs one. It prints `GOLDEN ok|new|updated|FAIL <event>` and exits with 1 on a failure. The library side is `mkaudio/Golden.h` (`renderEnvelope`, `compareEnvelopes`).

**Loudness**: the Loudness panel shows how loud the preview is as people hear it (LUFS, ITU-R BS.1770: now, over 3 s, over the whole time) and its highest true peak, and **Measure loudness** lists every event and music track at its game volume, so one that is far louder than the rest stands out. A sound louder than 0 dBTP distorts: turn on **Limiter** in a bus's effects (`limiter true`, `ceiling <dB>`; usually on `master`), which turns the bus down for the moments that would pass the ceiling (5 ms look-ahead). Neither costs anything when off. Without a window: `MkAudio --loudness --project <folder> [--event <name>] [--max-peak <dB>]` prints the same table and exits with 1 when a sound can't be read or passes the peak. The library side is `mkaudio/Loudness.h` (`LoudnessMeter`), `Mixer::setLoudnessMeter` and `mkaudio/Golden.h` (`measureEvent`, `measureMusic`).

**Bring to** in the same panel sets the volume of the selected event, or of every event, so its loudest 400 ms comes to the level you give (`mkaudio::matchedVolume`).

**Presets** keep values many events share, e.g. the distance and volume of every footstep. Pick one in the **Preset** row of an event, or choose "Make a preset from this event" there (its clips, parts and subtitle stay its own). What differs from the preset is bold; a click on its name offers **Back to the preset**. The presets are a section above the events: click one to edit it, and every event made from it follows, except where it has a value of its own. Renaming one renames it in those events, and deleting one leaves them their values. What no longer fits after a change (a volume of a group the preset doesn't have any more) is dropped, and a notice lists it. An event made of parts shows its groups, tracks and clips to read and hear; edit those in the file for now.

**Problems** checks the events as you edit: missing or unreadable clips, buses nobody defined, settings that do nothing, stems of different lengths, loops that aren't whole bars, long clips kept in memory, audio files nothing uses. A click shows the event. Without a window: `MkAudio --check --project <folder> [--max-memory <MB>] [--strict]` prints `CHECK error|warning ...` and exits with 1 on an error (with `--strict` also on a warning). The library side is `mkaudio/Check.h`.

**Profiler** shows the last 30 seconds of the preview or of the running game: how many sounds were mixed, the time they took, the master level, a row per event with a mark where a sound was dropped and why, and the memory each bank takes. It records only while its tab is open. A game with an older engine (before mkaudio 0.7.1) shows neither the drops nor the banks.

**File > Export Event to WAV...** writes the selected event as the game would play it alone (24-bit, 48 kHz, with its bus effects). `MkAudio --render <out folder> --project <folder> [--event <name>]` does it for every event. The library side is `renderEvent` and `writeWav` in `mkaudio/Golden.h`.

The MealKit editor lists it in its **Tools** menu when the folder with `MkAudio` and `mealkit-tool.txt` is in `%LOCALAPPDATA%\MealKit\tools\` (or pass `--tool-path build/<os>/bin` to the editor). Built with SDL3 and Dear ImGui.

## Build

```sh
cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release   # build/<os>: windows, linux, macos
cmake --build build/linux
ctest --test-dir build/linux --output-on-failure   # mixes without an audio device
```

The library, the tests and the tool are built when this folder is the top-level project (`MKAUDIO_BUILD_TESTS`, `MKAUDIO_BUILD_TOOL`).

C++20. To use it from another CMake project, `add_subdirectory` this folder and link `mkaudio`; set `MKAUDIO_MINIAUDIO_DIR` and `MKAUDIO_STB_DIR` if your project already has miniaudio and stb_vorbis, otherwise the copies in `third_party/` are used.
The library includes no engine headers, so it can be used outside MealKit. MealKit vendors a pinned copy in its `third_party/mkaudio/`.

## Third-party code

| Library | Version | License | Use |
|---|---|---|---|
| [miniaudio](https://github.com/mackron/miniaudio) | 0.11.25+1df46ae (CVE-2026-32837 fix) | MIT-0 | devices, node graph, decoding, 3D |
| [stb_vorbis](https://github.com/nothings/stb) | v1.22 (stb 2c980bb) | MIT / public domain | Ogg Vorbis streaming |
| [SDL](https://github.com/libsdl-org/SDL) | 3.4.18 | Zlib | tool only: window, input, drawing |
| [Dear ImGui](https://github.com/ocornut/imgui) | v1.92.9b-docking (b48d1af) | MIT | tool only: user interface |
| [mkcontract](https://github.com/MealKit-Engine/MealKit-Contract) | see `third_party/mkcontract/VERSION.txt` | MIT | tool only: MealKit tool contract (live connection), copied with that repo's `tools/vendor.ps1` |
| [MkKit](https://github.com/MealKit-Engine/MkKit) | see `third_party/mkkit/VERSION.txt` | MIT | tool only: suite theme, widgets, strings, copied with that repo's `tools/vendor.ps1` |

## License

MIT, see `LICENSE`.
