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

`mkaudio::loadEventFile` reads it (keys left out keep their defaults) and `saveEventFile` writes it back the same way.

Clip files are opened from disk by default. When they live in a pack file or memory, set `Desc::readFile` (path → whole file bytes); the mixer reads clips, streamed music included, through it.

## MkAudio (the authoring tool)

`MkAudio` is the app sound designers use: a list of events, every setting of an event with curve and distance graphs, clips picked from the project's `assets/`, buses with parents, mix volumes, reverb, ducking and live meters, music tracks (stems, tempo, transitions; preview with the stem parameter and stingers), snapshots (preview on/off) and a reverb preview, preview through the same runtime the game uses (parameter, distance and occlusion sliders), undo, and a live connection to a running MealKit game or editor of the project (play the event in the game, see the game's voices, dialogue lines and buses; saving updates the game at once).

**Playing**: the Preview panel (and the Music tab, for a track) has play or pause, stop, loop and the time, under the waveform of what plays. A press on a waveform plays from that point, a drag moves through the sound, and the flag it leaves is where play starts the next time; stop goes back to the flag, a second stop to the beginning. Space plays or pauses, F5 plays from the start, Esc stops, L loops. The waveforms in a clip list play that file alone, without the event's volume, pitch or bus. "..." in the Preview panel has the rest: say the event as a dialogue line, play it in the game. The library side is `Mixer::pause`, `seek`, `playhead`, `playFile` and `playMusicFrom`.

```sh
build/linux/bin/MkAudio --project   # build/<os>/bin <MealKit project folder>
```

Every action is in one command table: Ctrl+P opens the command palette, F1 lists the shortcuts (click one to change it; kept in `shortcuts.txt` in the app's folder), and `--command <name>` / `--palette <text>` drive them from the command line.

Without a project it starts on the suite's recent projects and [Open folder...]. The project menu at the right of the menu bar switches projects (unsaved edits are asked about first) and opens this one in the editor or another tool. The status bar at the bottom shows unsaved work, the file and the number of events.

Golden render tests: `MkAudio --golden --project <folder>` renders every event alone without a device (2D, fixed seed, parameters at their defaults) and compares its loudness over time (rms and peak per 10 ms, in dB) with `<project>/tests/audio/<event>.golden`, within 1.5 dB above -60 dB, so a changed clip, curve or bus fails while float noise between compilers does not. A missing file is written; `--update` rewrites them after an intended change, `--event <name>` runs one. It prints `GOLDEN ok|new|updated|FAIL <event>` and exits with 1 on a failure. The library side is `mkaudio/Golden.h` (`renderEnvelope`, `compareEnvelopes`).

**Loudness**: the Loudness panel shows how loud the preview is as people hear it (LUFS, ITU-R BS.1770: now, over 3 s, over the whole time) and its highest true peak, and **Measure loudness** lists every event and music track at its game volume, so one that is far louder than the rest stands out. A sound louder than 0 dBTP distorts: turn on **Limiter** in a bus's effects (`limiter true`, `ceiling <dB>`; usually on `master`), which turns the bus down for the moments that would pass the ceiling (5 ms look-ahead). Neither costs anything when off. Without a window: `MkAudio --loudness --project <folder> [--event <name>] [--max-peak <dB>]` prints the same table and exits with 1 when a sound can't be read or passes the peak. The library side is `mkaudio/Loudness.h` (`LoudnessMeter`), `Mixer::setLoudnessMeter` and `mkaudio/Golden.h` (`measureEvent`, `measureMusic`).

**Bring to** in the same panel sets the volume of the selected event, or of every event, so its loudest 400 ms comes to the level you give (`mkaudio::matchedVolume`).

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
