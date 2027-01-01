# Olympus Studio

A multitrack studio for the Pantheon plugins with audio and MIDI tracks, VST®3/AU hosting, live recording, stem rendering, and a 120-tool MCP server with which an agent that cannot hear can read, measure, and compare the sound.

**Format:** Standalone app (macOS · Linux CI; hosts VST3 + AU on macOS) + `OlympusMcp` stdio server

![Olympus Showcase](docs/showcase.gif)

*Headless render of the window in 30 frames: the playhead runs through the session with the meters live, then the Vocal and Drums (with Bass, linked to Drums by the group `Rhythm`) record from `8 s`, the take in red.*

## Theme

**Name origin:** *Olympus* is the mountain where the Greek gods live and act together; *Studio* is where the work is made: tracks, MIDI, automation, recording, stem render and an MCP server, in one window. (CMake targets and namespaces use the short name `Olympus`. It is an app, not a plugin: it lives in `apps/`.)

### Core philosophy

- **Place now, edit later.** The point is to get the chains onto the stems quickly, by hand or by an agent, and to keep every setting in a project file, so nothing is final. Open any plugin from its chain, change it, save.
- **Any plugin it finds.** It hosts every VST3 (and, on macOS, Audio Unit) plugin the folders hold, the suite's own and third-party ones alike, and nothing else. Hestia's instances (which listen to each other) still work across the stems. The setting *scanSuiteOnly* in `settings.xml` narrows this to the suite's own plugins.
- **A studio that says what it does not do.** Audio and MIDI tracks, buses, sends, groups with VCA faders, layered clips with crossfades, automation written live (Read, Touch, Latch, Write), punch and loop recording with take lanes and comping, input monitoring, MIDI keyboards and MIDI files. Clips stretch and pitch-shift without touching their files, but only when asked (over MCP); a tempo change moves the grid, not the audio. Not here: a clip launcher, video or notation.
- **Nothing is hidden from the agent.** The server reads and sets every setting of a plugin by the names the plugin gives them, loads its presets, and says why anything it cannot do failed.

## See it

| View | Preview | What to look at |
|---|---|---|
| **Arrangement** | ![Olympus Studio](docs/screenshot.png) | Four tracks at `96 bpm`, each in its own colour (the bar at the left of its header); Bass and Drums in the group `Rhythm`; the vocal's three takes in sub-lanes, take 3 lit, and a comp at `13–14 s` on the main lane, where take 2's sub-lane is lit (the comp plays) and take 3's is dimmed; the punch range `12–16 s` as the red bar above the ruler; the drums' volume lane in Touch; the chords' gain line dipping to `−6 dB` mid-clip. Look at the `TAKES` sub-lanes, the punch bar and the gain line. |
| **Recording a Take** | ![Olympus recording a take](docs/screenshot-record.png) | Vocal (`IN 1`) and Drums (`IN 3+4`) armed, so their `R` lamps are lit; Bass is armed too, through the group `Rhythm`. The take runs in red from `8 s` on the armed lanes; the Vocal's `MON` lamp is lit (MON Auto); the master meter and the `REC` clock in the top bar. The punch is off for this take, so its bar is dim. Look at the red `R` lamps, the `MON` lamp and the take strip. |
| **Piano roll** | ![Olympus piano roll with a step pattern and a sustain lane](docs/screenshot-pianoroll.png) | The piano roll of a one-bar drum clip written with `STEPS...` (a 16-step pattern on three pitches), the velocity lane under it, and the `CTRL` lane open on `Sustain (64)` with three events (a headless render; Sustain selected in the combo). Look at the CTRL lane and the `STEPS...` button. |
| **Mixer & VCA** | ![Olympus mixer with a VCA](docs/screenshot-mixer.png) | The same session with the mixer open: a strip per track in its colour, the VCA strip `Rhythm` at `−2.0 dB` (one fader over Bass and Drums), each track's fader and gain in dB, and the `Ø` (polarity) button at the foot of each strip, all off. Look at the `Rhythm` strip and the `Ø` buttons. The arrangement above is shorter here, so its lower tracks are cut off by the mixer panel. |

### UI colour legend

Uses the shared [root UI colour legend](../../README.md#ui-colour-legend-hardwareh) (`good` also marks the `CORRECTION ON` lamp; `bad` also flags the active take strip and missing plugins).

## Try it

See [Quick launch](../../README.md#quick-launch) to build and run Olympus (optionally passing a `.olympus` project file).

| Workflow | Action / Setting | What you see / hear / measure |
|---|---|---|
| **Build track chains & mix** | Drop stems (WAV/AIFF/FLAC/MP3/M4A/Ogg/CAF) or `.mid/.midi`, `+ MIDI` for `BasicSynth`, click `FX` → `Add plugin...`, `AUTO` for curves | Stereo tracks auto-resample to device rate; double-click MIDI clip for **Piano Roll** & **Velocity Lane**. |
| **Headphone correction (`MONITOR`)** | Click `+` in `MONITOR` strip, add correction last, shift-click or `CORRECTION / BYPASS` to toggle | Runs on playback only (`monitor.xml`); never baked into stems or `mix.wav`; warns if latency `> 30 ms`. |
| **Record from interface** | Pick `IN` (`In 1`, `In 1+2`), arm `R` (meter shows live input), set `MON` (`AUTO` or `IN`) to hear the input on headphones, optionally set `COUNT` (0, 1 or 2 bars of clicks) and `PUNCH` (`I` and `O` set its ends; needs layered clips), press `REC` (or `R`), stop (`Space` / `REC`). | Audio writes 32-bit float WAVs to `<project> Recordings/` (or `~/Music/Olympus Recordings/`); lands minus round-trip + monitor + max track latency, trimmed to the punch range. |
| **Render stems / export** | **Render stems** (`32-bit float` default, `24`/`16-bit`, or `Mix only`) or **Export** (`mix.wav`) | Writes `01-Vocal.wav` etc. + `mix.wav` aligned (chain latency trimmed, up to `1 min` tail); all tracks run block-by-block so Hestia listens across stems. |
| **Agent mixing (`OlympusMcp`)** | *"Add stems in `~/song/`, put Hestia and Hermes on each, Aegis on vocal, save `song.olympus`, render stems"* | `120` MCP tools edit via `Editor` undo; saving `.olympus` externally auto-reloads a clean window (or prompts if dirty). |

**Loop takes.** With the loop on and layered clips, `REC` records each pass of the loop as a take, one on top of the last. `TAKES` on the track header opens a lane per take: a drag across a take's lane comps that range, and a click on its `Take N` label puts that take on top.

**Inputs.** Choose the input device in `AUDIO`: its first two inputs are switched on, the others under "Active input channels".

**MIDI keyboards.**

- Turn on the keyboard's MIDI input in `AUDIO` (every MIDI input the device lists is on by default), arm a MIDI track and play it: it sounds live even while stopped.
- `REC` keeps its notes and puts them on the track as a MIDI clip at the stop, placed earlier by the output and chain latencies only (the keyboard's own delay is not in it).
- A MIDI track alone is a valid REC: no file is written.

> [!TIP]
> **Shortcuts:** Double-click faders/knobs to reset to `0 dB`/default, shift-click a `MONITOR` plugin to bypass, and use `,` / `.` for markers (`Home` / `End` for audio bounds).

> [!NOTE]
> **Tempo, stretch & local monitor:** Changing tempo (`20–300 bpm`) moves the grid, never the audio; a beat-locked clip, MIDI clip or marker moves to its beat. An audio clip keeps its length in seconds, a MIDI clip, locked or not, its length in beats (stretching is a separate, explicit step: `stretch_clip`, `conform_to_tempo`); `monitor.xml` stays per-machine beside `settings.xml` and independent of `.olympus` projects.

> [!IMPORTANT]
> **Latency & sample-rate adopt:** Opening a project at a different device sample rate resamples buffers once, scales clips/markers/loop, and clears undo; takes subtract round-trip + monitor + longest track chain + master chain latency.

> [!WARNING]
> **Unverified hardware & crash guards:** Playback/recording on a real interface has not been checked by ear (`MONITOR` tested with stand-in `Test Gain`); `.pedal` files guard scans/startup (**PLUGINS > Forget blacklisted plugins**).

> [!CAUTION]
> **Watch `CLIP` and disk drop-outs:** `CLIP` latches red at `0 dBFS` before the device safety rail (pull faders down before `16/24-bit` WAV export); disk stalls during recording drop frames without padding.

## Reference

### Controls & capabilities

One line per capability; each links to its details in [docs/REFERENCE.md](docs/REFERENCE.md), or [docs/MCP.md](docs/MCP.md) for the server.

| Area | What it does |
|---|---|
| [Tracks](docs/REFERENCE.md#tracks) | Audio, MIDI and buses; [reorder and duplicate](docs/REFERENCE.md#track-order) them |
| [Clips](docs/REFERENCE.md#clips) | Split, trim, fade, [layer with crossfades](docs/REFERENCE.md#layers-and-crossfades), [gain line](docs/REFERENCE.md#clip-gain-line) |
| [Stretch and pitch](docs/REFERENCE.md#stretch-and-pitch) | Without changing the file |
| [Playlists](docs/REFERENCE.md#playlists) | Several versions of a track's clips |
| [Ripple edits](docs/REFERENCE.md#ripple-edits) | Later clips follow a delete or a move |
| [Region effects](docs/REFERENCE.md#region-effects) | A plugin chain on one clip |
| [Automation](docs/REFERENCE.md#automation) | Volume, pan and plugin lanes, drawn or written live |
| [Tempo map](docs/REFERENCE.md#tempo-map-and-grid) | Tempos, glides, time signatures, markers, grid |
| [Mixing](docs/REFERENCE.md#mixing) | Faders, groups with VCAs, solo, insert and mute points, sidechains, width, scenes |
| [Recording](docs/REFERENCE.md#recording) | Loop takes with comping, punch, count-in, input monitoring |
| [MIDI](docs/REFERENCE.md#midi) | Notes, step sequencer, controller lanes, MIDI files |
| [Export](docs/REFERENCE.md#export) | Profiles, loudness targets, ranges, stems; every file is measured |
| [Projects](docs/REFERENCE.md#project-files-and-undo) | Undo, autosave, [templates](docs/REFERENCE.md#templates), [session import](docs/REFERENCE.md#import-a-session) |
| [Plugins](docs/REFERENCE.md#plugins) | VST3 and Audio Units, with crash guards |
| [MCP tools](docs/MCP.md#the-tools) | Read and edit everything above |
| [Agent safety](docs/MCP.md#trying-undoing-and-repeating) | Batches, dry runs, snapshots, a journal |
| [Sounds I have](docs/MCP.md#what-the-user-has-of-a-plugin) | Which models, kits and libraries of a plugin the user has; an agent is told, and refused a missing one |
| [Listening tools](docs/MCP.md#listening-for-an-agent-that-cannot-hear) | The sound described in words and numbers |

### Signal flow

```
Audio Clips / MIDI (BasicSynth) ──► [Pre-fader slots] ──► [Track Vol/Pan] ──► [Post-fader slots] ──┐
                                                        (stereo, latency-aligned)                  ▼
Audio Inputs ──► [Recorder: 32-bit float WAV] ──(stop: -latency clip)──► Timeline           [Master Fader]
                                                                            ┌──────────────────────┴──────────────────────┐
                                                                            ▼                                             ▼
                                                        (Playback: MONITOR Chain ─► 0 dBFS Hold ─► Out)   (Render: Stems + mix.wav, ≤ 3 hr, ≤ 1 min tail)
```

### Measured

- **What `OlympusTests` and `OlympusUiCheck` prove**, claim by claim with its test group: [docs/MEASURED.md](docs/MEASURED.md).
- **CI:** Runs `OlympusTests` + `OlympusUiCheck` on Linux ([.github/workflows/olympus.yml](../../.github/workflows/olympus.yml)) using stand-in `test::GainPlugin`; pass `OLYMPUS_PLUGIN_DIR=$PWD/plugins/hermes/build` to test a real VST3.

### Limits

- **Measured load is this process, offline, not the device.** `get_engine_stats` plays the session through `processBlock` in this process with no audio device; its load says nothing about the device's buffer, driver or other applications.
  - The window's own figures (`engine.json`) cover its last run: from the first tick that sees a play or record to the stop, counted from the run's start (its counts are baselined, and a new project or an open resets the engine's stats).
- **What Olympus does not do** is in [docs/LIMITS.md](docs/LIMITS.md), what is left to fix or check in [TODO.md](../../docs/TODO.md), and the rules for new work in [docs/RULES.md](docs/RULES.md); which shipped designs were adopted, built on top or are Olympus' own is in [Credits and design lineage](#credits-and-design-lineage).
- **Tempo map.** The audio does not follow a tempo change.
  - A point can ramp linearly (in beats) to the next point's bpm, and the map can hold several meters; both are saved (project version 5 or later) and set by `set_tempo_map` or from the ruler's menu, which is pinned by tests `[78]` to `[80]`.
  - A clip, a MIDI clip or a marker is sample-locked by default; `set_clip` (`lock`; on a MIDI track the same `lock` sets its MIDI clip) and `add_marker` (`lock`) lock it to its beat, and a tempo change moves a locked item to that beat in the same undo step (`set_tempo_map` lists the `moves`, dry run too).
  - Every MIDI clip, locked or not and on every playlist, keeps its length in beats, so its notes are never cut by a slower tempo; there and back gives the same length to the sample.
  - A sample-locked one keeps its start while its length grows, so clips placed back to back can overlap: lock them to beats to keep them back to back.
- **Parallel tracks are off by default.** `parallelTracks` in settings.xml turns on helper threads that render the independent tracks (the output is the same bytes, tested in [91]); `PLUGINS` > `Run tracks in parallel` is the switch. `get_engine_stats` takes `parallel` for one measure. The renders stay serial. On a real device (an M-series Mac with ten cores, ten tracks of two plugins, blocks of 512) they took 1.1 to 1.4 ms where one thread took 4.0 to 4.5 ms, with no break after a switch or a change of device; `scripts/proofs/olympus-device.py` measures it on yours.
- **Stretching is offline and has not been listened to.** Quality is checked by numbers (pitch, level, where clicks land) on test signals only, never by ear or on real music.
  - The result is rendered whole before the clip changes. The window does it on a worker and shows `Rendering the clip` when it takes over `100 ms`, with edits held; the server answers when it is done: on the development Mac `60 s` of stereo took about `1.2 s` to stretch and `3 s` to pitch-shift. It runs again when a project opens or the rate changes.
  - Sustained sound can change character, more at large ratios.
  - `conform_to_tempo` follows the detected transients, so soft attacks can be missed: use `dry_run` first.
- **The listening tools measure, they do not judge:** whether a melody, a groove or a sound is good is for the user's ears. Chords read from the sound of a dense mix can be wrong (reading them from MIDI notes is safer), a tempo guessed from a file can be half or double, and a plugin's side input is not fed while it is measured.
- Fader/pan live in track headers; plugin UIs open in separate windows (no inline panel).
- **Loop recording:** needs layered clips (refused at `REC` otherwise); each pass is cut at the stop, and a pass under `100 ms` is dropped; a note held across the loop's wrap ends at the loop's end; a take with a punch is not a loop take (the punch wins).
- **Recording & hardware unverified by ear:** Never tested on a real audio interface, the macOS microphone prompt, a real disk stall (`~6 s` writer buffer) or a real third-party correction plugin.
  - On a slow disk stopping a take shows `Writing the take` until its files are closed, then reads them back on the UI thread.
  - Punch-in, loop recording, comping, take lanes, input monitoring and MIDI keyboard input have not been played on real hardware either.
- **Scanning & UI details:** Plugin scanning runs on the message thread (hangs caught on next launch via `.pedal`). CI is Linux only.

## Build & develop

See [root Build & develop](../../README.md#build--develop) for shared prerequisites and image-generation rules, [Quick launch](../../README.md#quick-launch) to run the app, and [CLAUDE.md](CLAUDE.md) for invariants.

```bash
scripts/build.sh olympus            # OlympusTests and OlympusUiCheck
scripts/build.sh olympus snap       # docs/screenshot.png, screenshot-record.png, screenshot-mixer.png and screenshot-pianoroll.png
scripts/showcase.sh olympus         # regenerate docs/showcase.gif
scripts/build.sh olympus app        # standalone app
scripts/build.sh olympus OlympusMcp # 120-tool MCP stdio server
OLYMPUS_PLUGIN_DIR=$PWD/plugins/hermes/build scripts/build.sh olympus tests
# and that load_preset finds the settings a preset names, by the ids of that plugin:
OLYMPUS_PRESET_IDS=trim,ref_trim,listen OLYMPUS_PLUGIN_DIR=$PWD/plugins/hermes/build scripts/build.sh olympus tests
scripts/build.sh olympus OlympusPlaybackProbe   # then run it: the listening test's stand-in, below
```

**When playback stutters or is silent.** `OlympusPlaybackProbe <project.olympus> <plugin folder> [seconds] [buffer] [rate] [start] [solo track] [capture.wav]` plays a real project as the window does, and keeps what the device was given in `capture.wav`.

- It opens the project with its real plugins (the folder holds only the plugins it uses, so the scan stays short), and plays it through the window's own device path in real time, with the window's timer and paints running.
- It prints the callback's mean and worst time against the block's length, the blocks that ran over, the blocks the session's lock missed, the silent blocks, and the peak per second; `solo track` times one plugin alone.
- The app itself writes `~/Library/Logs/Olympus/diagnostics.log` (a line each second when a block ran over, a playing transport's block was silent, or the device gave no output).
- When its window stops answering for three seconds, it writes a `freeze-<time>.txt` stack sample beside it.

Plain CMake & MCP registration (from `apps/olympus`):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target Olympus OlympusMcp -j 10
./build/OlympusMcp_artefacts/Release/OlympusMcp [--plugins <folder>] [--project <file.olympus>]
claude mcp add olympus -- /path/to/pantheon-suite/apps/olympus/build/OlympusMcp_artefacts/Release/OlympusMcp
```

## Credits and design lineage

Olympus' foundations follow the ideas of [Ardour](https://ardour.org), the open-source studio (GPL-2.0-or-later), whose designs for time, the processing graph, transport, regions and playlists, the mixer, and export have been proven over twenty years. **No Ardour code is in this repository**: each design was taken as an idea and written fresh (the licence check per file: [docs/RULES.md](docs/RULES.md)). Credit and thanks to the Ardour authors.

Three columns: **Adopted** is the idea taken from Ardour and re-implemented; **Built on top** is the agent's surface (MCP tools) over that idea; **Olympus' own** is a design choice made here.

| Area | Adopted (idea, re-implemented) | Built on top (agent side) | Olympus' own |
|---|---|---|---|
| **Time** | positions in audio time or beat time (ticks per beat), tempo ramps, several meters, conversion through the tempo map | `get_tempo_map`, `set_tempo_map` with `dry_run` and the list of items that moved, `convert_time` | clips, MIDI clips and markers are sample-locked unless locked to a beat; a project takes a newer version only when it uses the new data |
| **Delay compensation** | each route delayed by its own latency (main output and every send) | | the offline render and live playback share the delay lines, so they match sample for sample |
| **Transport** | one state machine for play, stop and locate, ramped | | a plain C++ table of state and event, tested pair by pair |
| **Recorder shutdown** | a take's files closed off the UI thread | | the window waits 100 ms, then shows `Writing the take` and refuses what would break the close |
| **Parallel tracks** | tracks run by dependency level on real-time workers | the `parallel` argument of `get_engine_stats` | only a track's own part runs beside others, shared destinations are written in serial order, so the bytes match; plugins that share state run on the caller; off by default |
| **Engine stats** | | `get_engine_stats`: offline load per block, track and plugin, with advice; `engine.json` from the window | the whole feature |
| **Stretch and pitch** | time stretch with transient protection, warp points, pitch shift, transient detection, strip silence | `stretch_clip`, `detect_transients`, `strip_silence`, `conform_to_tempo`, with `dry_run` | our own phase vocoder in `shared/dsp`; a stretch always renders from the file, never from the last render |
| **Playlists** | several playlists per track, one plays | `list_playlists`, `new_playlist`, `switch_playlist`, `rename_playlist`, `delete_playlist` | a playlist holds audio and MIDI clips; tracks without playlists are unchanged |
| **Ripple edits** | later clips follow a delete or a move | `ripple`, `ripple_tracks` and `dry_run` on `move_clip` and `delete_clip` | the tracks to shift are named by the caller; markers, loop, punch and automation stay |
| **Region effects** | plugins on one region rather than on the whole track | `set_clip_effects` with `dry_run` | rendered offline from the original to a new WAV: nothing runs per clip during playback, and loading a project runs no plugin |
| **Mixer scenes** | a recallable snapshot of the mixer | `save_scene`, `recall_scene`, `list_scenes`, `delete_scene` | `diff_scenes`, the dry run and the report of what a recall skipped |
| **Solo-isolate and solo-safe** | a track that another's solo does not silence, and a solo that cannot be changed | `solo_isolate` and `solo_safe` on `set_track` | a group link passes over a safe track, and a scene recall reports the solo it left |
| **Insert points** | plugins before or after the fader | `set_plugin_point`, `point` on `add_plugin` | a flag on the slot: the chain keeps its order and slot numbers |
| **Mute points** | a mute point for pre-fader sends | `mute_pre_sends` on `set_track` | one flag per track, and the solo rule: another's solo still silences it |
| **Sidechain routing** | a plugin keyed from another track's signal | `route_sidechain`, `sidechainTrack` on `add_plugin` and `set_plugin_wet` | the refusal names the plugin that has no sidechain input and changes nothing; the check is in `Session::setSlotSidechain`, so every path gets it |
| **Stereo width** | a width or balance panner, here a mid-and-side width before the balance | `width` on `set_track` | the width comes before the fader, so pre-fader sends keep the chain's output; a width of 1 changes no byte |
| **Export** | named export profiles, ranges, a target level, dither, a measurement of what was written | `export_mix` with `profile`, `ranges`, `normalise_to`, `dry_run` and an `analysis` block | the render path is untouched: the float mix is cut and converted after it; a loudness target never passes the true-peak ceiling; files are moved in only when all are made |
| **MIDI editing** | note operators (quantise with strength and swing, legato, transform) | `describe_midi`, `transform_notes` with a selection spec and `dry_run` | the operators were Olympus' own (the piano roll); the server's call is the same code, so the window and an agent get the same result |
| **Capabilities** | | `get_capabilities`: the tools, limits, profiles, ops and what is not available | one number per limit, used by the tool that enforces it and reported from the same constant |
| **Batch** | | `batch`: a list of tool calls, all or nothing, one undo step, `dry_run` | a failing call leaves the session byte for byte as it was |
| **Snapshots** | named snapshots of a project, a recent list | `save_snapshot`, `list_snapshots`, `restore_snapshot`, `delete_snapshot` | a saved project after a restore is byte for byte the one saved before |

**Not from Ardour at all:** the MCP server, which stands in for its scripting layer; the journal, resources and prompts; and everything Olympus had before adopting these foundations (tracks, clips, layers and crossfades, takes and comping, automation modes, punch, monitoring, groups and VCA faders, buses and sends, plugin hosting, the audio analysis).

## Licence

AGPL-3.0-or-later, source only — see [root Licence](../../README.md#licence) and [NOTICE](../../NOTICE.md). [Trademarks](../../NOTICE.md#trademarks) belong to their owners.
