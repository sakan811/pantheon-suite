# Olympus Studio

A multitrack studio for the Pantheon plugins with audio and MIDI tracks, VST3/AU hosting, live recording, stem rendering, and a 68-tool MCP server.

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
| **Arrangement** | ![Olympus Studio](docs/screenshot.png) | Four tracks at `96 bpm`, each in its own colour (the bar at the left of its header); Bass and Drums in the group `Rhythm`; the vocal's three takes in sub-lanes, take 3 lit, and a comp at `13–14 s` on the main lane, where take 2's sub-lane is lit (the comp plays) and take 3's is dark; the punch range `12–16 s` as the red bar above the ruler; the drums' volume lane in Touch; the chords' gain line dipping to `−6 dB` mid-clip. Look at the `TAKES` sub-lanes, the punch bar and the gain line. |
| **Recording a Take** | ![Olympus recording a take](docs/screenshot-record.png) | Vocal (`IN 1`) and Drums (`IN 3+4`) armed, so their `R` lamps are lit; Bass is armed too, through the group `Rhythm`. The take runs in red from `8 s` on the armed lanes; the Vocal's `MON` lamp is lit (MON Auto); the master meter and the `REC` clock in the top bar. The punch is off for this take, so its bar is dim. Look at the red `R` lamps, the `MON` lamp and the take strip. |
| **Mixer & VCA** | ![Olympus mixer with a VCA](docs/screenshot-mixer.png) | The same session with the mixer open: a strip per track in its colour, the VCA strip `Rhythm` at `−2.0 dB` (one fader over Bass and Drums), each track's fader and gain in dB, and the `Ø` (polarity) button at the foot of each strip, all off. Look at the `Rhythm` strip and the `Ø` buttons. The arrangement above is shorter here, so its lower tracks are cut off by the mixer panel. |

### UI colour legend

Uses the shared [root UI colour legend](../../README.md#ui-colour-legend-hardwareh) (`good` also marks the `CORRECTION ON` lamp; `bad` also flags the active take strip and missing plugins).

## Try it

See [Quick launch](../../README.md#quick-launch) to build and run Olympus (optionally passing a `.olympus` project file).

| Workflow | Action / Setting | What you see / hear / measure |
|---|---|---|
| **Build track chains & mix** | Drop stems (WAV/AIFF/FLAC/MP3/M4A/Ogg/CAF) or `.mid/.midi`, `+ MIDI` for `BasicSynth`, click `FX` → `Add plugin...`, `AUTO` for curves | Stereo tracks auto-resample to device rate; double-click MIDI clip for **Piano Roll** & **Velocity Lane**. |
| **Headphone correction (`MONITOR`)** | Click `+` in `MONITOR` strip, add correction last, shift-click or `CORRECTION / BYPASS` to toggle | Runs on playback only (`monitor.xml`); never baked into stems or `mix.wav`; warns if latency `> 30 ms`. |
| **Record from interface** | Pick `IN` (`In 1`, `In 1+2`), arm `R` (meter shows live input), set `MON` (`AUTO` or `IN`) to hear the input on headphones, optionally set `COUNT` (0, 1 or 2 bars of clicks) and `PUNCH` (`I` and `O` set its ends; needs layered clips), press `REC` (or `R`), stop (`Space` / `REC`). With the loop on and layered clips, `REC` records each pass of the loop as a take, one on top of the last: `TAKES` on the track header opens a lane per take, a drag across a take's lane comps that range, and a click on its `Take N` label puts that take on top. **MIDI keyboards:** turn on the keyboard's MIDI input in `AUDIO` (every MIDI input the device lists is on by default), arm a MIDI track, play it: it sounds live even while stopped; `REC` keeps its notes and puts them on the track as a MIDI clip at the stop | Audio writes 32-bit float WAVs to `<project> Recordings/` (or `~/Music/Olympus Recordings/`); lands minus round-trip + monitor + max track latency, trimmed to the punch range. A MIDI clip is placed earlier by the output and chain latencies only (the keyboard's own delay is not in it). A MIDI track alone is a valid REC: no file is written. |
| **Render stems / export** | **Render stems** (`32-bit float` default, `24`/`16-bit`, or `Mix only`) or **Export** (`mix.wav`) | Writes `01-Vocal.wav` etc. + `mix.wav` aligned (chain latency trimmed, up to `1 min` tail); all tracks run block-by-block so Hestia listens across stems. |
| **Agent mixing (`OlympusMcp`)** | *"Add stems in `~/song/`, put Hestia and Hermes on each, Aegis on vocal, save `song.olympus`, render stems"* | `68` MCP tools edit via `Editor` undo; saving `.olympus` externally auto-reloads a clean window (or prompts if dirty). |

> [!TIP]
> **Shortcuts:** Double-click faders/knobs to reset to `0 dB`/default, shift-click a `MONITOR` plugin to bypass, and use `,` / `.` for markers (`Home` / `End` for audio bounds).

> [!NOTE]
> **Tempo, stretch & local monitor:** Changing tempo (`20–300 bpm`) moves the grid, never the audio; a beat-locked clip, MIDI clip or marker moves to its beat and keeps its length (stretching is a separate, explicit step: `stretch_clip`, `conform_to_tempo`); `monitor.xml` stays per-machine beside `settings.xml` and independent of `.olympus` projects.

> [!IMPORTANT]
> **Latency & sample-rate adopt:** Opening a project at a different device sample rate resamples buffers once, scales clips/markers/loop, and clears undo; takes subtract round-trip + monitor + longest track chain latency.

> [!WARNING]
> **Unverified hardware & crash guards:** Playback/recording on a real interface has not been checked by ear (`MONITOR` tested with stand-in `Test Gain`); `.pedal` files guard scans/startup (**PLUGINS > Forget blacklisted plugins**).

> [!CAUTION]
> **Watch `CLIP` and disk drop-outs:** `CLIP` latches red at `0 dBFS` before the device safety rail (pull faders down before `16/24-bit` WAV export); disk stalls during recording drop frames without padding.

## Reference

### Controls & capabilities

| Area | Details |
|---|---|
| **Tracks & Clips** | Unlimited stereo audio/MIDI tracks (`BasicSynth` 16-voice or MIDI plugins); a MIDI track armed for `REC` records the notes of a hardware keyboard into a MIDI clip (notes only: the sustain pedal lengthens the notes it holds, and pitch bend is not kept); a plugin's optional stereo sidechain input can be fed from another track (`sidechainTrack`); non-stereo plugins refused; files `> 2 hr` refused; clip move, split, trim, duplicate, rename, gain, fades, mute, `Cmd+C/X/V` clipboard; layers (a new clip goes on top; raise to top and lower to bottom from the clip menu) with equal-power crossfades at an upper clip's edges (the crossfade length is set from the lane menu, default 10 ms; layered off for a version 3 file, which keeps its sum); a clip gain line (`G` or the lane menu shows it: click to add a point, drag to move, Alt-click to delete; -60 to +12 dB, kept on the audio through a trim or a split); missing files keep place as silence; `.mid/.midi` import as new MIDI tracks (file tempo optional over MCP), export of a clip, a track or all MIDI tracks as a type 1 file at 960 PPQ. |
| **Stretch & pitch** | A clip can be stretched (`0.25` to `4` times its file) and pitch-shifted (`±24` semitones) without changing the file: the project keeps the ratio, pitch and warp points and renders them again on load. `conform_to_tempo` warps each clip of a track so its transients sit on the grid; `strip_silence` cuts a clip into the parts that sound. Each call is one undo step. These are MCP tools: the window has no control for them. |
| **Automation & Tempo** | `AUTO` lane per track (`VOL`, `PAN`, any plugin parameter) with linear/smooth/step curves; each lane's mode `READ` / `TOUCH` / `LATCH` / `WRITE` records the fader, pan or plugin control while the transport plays (one undo step per pass); tempo map (`20–300 bpm`), time signature, grid (`bar`, `1/2–1/32`), snap, named markers, loop, metronome (not in stems). |
| **Loop recording & takes** | With the loop on and layered clips, `REC` records each pass of the loop as a take (the loop's points are fixed at `REC`; the playhead moves to the loop's start first if it is outside it). The passes of one stop share a take group, numbered in order, and the last pass plays. `TAKES` on a track header (shown when a take group has two or more takes) opens one 22 px lane per take under the track, labelled `Take N`, dimmed where another take or a comp covers it and lit where it plays: a drag across a take's lane makes a comp of that range (one undo step, snapped to the grid when snap is on, with the layers' crossfade at its edges), and a click on the label puts the take on top. Without the loop a take is one clip in a group of its own. |
| **Punch & count-in** | `PUNCH` (red lamp on the transport): a take is recorded from two bars before the punch-in and trimmed to `[punch-in, punch-out]` when you stop, as one undo step; it needs layered clips, and a take that ends before the punch-in or starts after the punch-out is not placed and is named. `I` and `O` set the punch-in and punch-out at the playhead; the lane under the loop shows the range (red, dim while off) and is dragged like the loop. `COUNT` (`0`, `1` or `2` bars) plays clicks at the tempo of the record point before a take, with the transport held; the take starts when they end. The count-in is a setting of the machine, saved with its settings. |
| **Input monitoring (`MON`)** | Each audio track's `MON` (on its header, beside `IN`) cycles `OFF` → `AUTO` → `IN`: `AUTO` hears the track's device input while the transport is stopped or a take records, and its clips while it plays; `IN` always hears the input. The input runs through the track's plugins, fader and pan, so it is heard late by the chain's latency (the GUIDE warns past `20 ms`). It is never in a render, a freeze or `mix.wav`; the mode is saved per track (`monitor`) and undone. Use headphones: speakers feed back. |
| **Master, Undo & Project** | Track fader/pan (`-inf` to `+12 dB`), master fader (`-100` to `+12 dB`, applies to playback & `mix.wav` only), `2 s` peak readout & latched `CLIP`; `.olympus` XML v4, or v5 with a ramp, a second meter or a beat lock, or v6 with a stretched clip, v7 with playlists, v8 with clip effects, v9 with a mixer scene, v10 with a solo-isolated or solo-safe track, v11 with a post-fader plugin (v1 to v3 load, layered off), `120 s` autosave (`.olympus.autosave` / `autosave-untitled.olympus`), external save reload, full structural & parameter undo/redo. |
| **Solo** | `S` on a track silences the tracks that are not soloed; a soloed bus keeps its feeders audible, and a soloed track its buses. `set_track` also takes `solo_isolate` (another track's solo does not silence this one; its own mute still does; its buses become audible, but isolating a bus does not open the tracks that feed it) and `solo_safe` (this track's solo cannot be changed: a direct call or click is refused with the reason, a group link passes over it, and `recall_scene` leaves it and lists it in `skipped`). Each call is one undo step, `describe` shows both. They are MCP only: the window shows neither flag and has no control for them (a solo-safe track's `S` button just does not change), and mixer scenes do not store either flag. Tests `[100]`. |
| **Insert points** | A plugin of a track or bus runs before the fader (`pre`, the default) or after the fader and pan (`post`): `set_plugin_point` (`track`, `slot`, `point`), or `point` on `add_plugin`; one undo step, and `describe` shows each slot's `point`. The chain keeps its order and slot numbers: the pre slots run in order, then polarity, fader and pan, then the post slots in order (polarity stays at the source). Pre-fader sends tap after the pre slots; post-fader sends, the output, the meter and sidechains take the signal after the post slots. Latency compensation counts both, and a pre-fader send waits out the post slots' latency so it stays aligned. `copy_chain` keeps each point; `set_chain` and a new plugin are `pre`. Refused: a master plugin (the master chain runs on the sum of the tracks, before the master fader), a track instrument, a frozen track, and freezing a track that has a `post` slot (freeze bakes the chain before the fader). Mixer scenes do not store the point, and the window has no control for it. Tests `[101]`. |
| **Colour, Ø & Groups** | Track colour (`Auto` by index, or one of twelve swatches: a strip on the track header, a tint on its clips, a cap on its mixer strip), `Ø` polarity (both channels inverted at the source, before the chain), and groups: a group links its members' faders (one dB step, kept within `-100` to `+12`), mute, solo and arm while it is active, `Alt` (Option) acts on one track alone, and its VCA fader (`-100` to `+12 dB`, double-click for `0`) is added to every member's fader and volume lane. The track menu is a right-click on the track's name; all of it is saved in `.olympus` and undone. |
| **Plugin Hosting & Safety** | Scans system VST3, macOS Audio Units, **PLUGINS > Look in a folder...**, `OLYMPUS_PLUGIN_PATH`, `--plugins`; caches in `plugins.xml` (`scanSuiteOnly` narrows to `suiteNames()`); `plugin-scan.pedal`, `monitor-load.pedal`, `project-load.pedal` skip crashing plugins; `Name (Maker)` disambiguates, VST3 wins over AU. |
| **Playlists** | A track keeps several named playlists of its clips (audio and MIDI); one of them plays. `new_playlist` makes one from the playing clips (`from` `current`) or an empty one, `switch_playlist` plays another (the clips stay with their playlist, and a switch back renders the same `mix.wav` bytes), `rename_playlist`, and `delete_playlist` (not the one that plays); `list_playlists` says what each holds. Each is one undo step. These are MCP tools: the window has no control for them. A project with a playlist is written as version 7; one without is written as before. Tests `[96]`. |
| **Ripple edits** | `move_clip` and `delete_clip` take `ripple` (true) with `ripple_tracks` (the tracks they shift; left out, the clip's own track) and `dry_run` (lists the moves, changes nothing). A ripple delete moves the audio and MIDI clips of those tracks that start at or after the removed clip's end earlier by its length; a ripple move shifts the clips that start at or after the moved clip's old end by the same amount, and stays on the clip's track. Clips that start before that point stay. A bus or frozen track among the tracks, a duplicate or unknown one, is refused. Markers, the loop, the punch and automation do not move. One undo step per call. Tests `[97]`. |
| **Region effects** | `set_clip_effects` (`track`, `clip`, `plugins`: names, or `{plugin, state}` with the base64 `get_plugin_state` gives; `dry_run`) renders a plugin chain onto one clip. The clip's ORIGINAL file goes through the plugins in order, each a fresh instance, with the chain's latency taken off, so the output lines up with it and is exactly as long as the original (the tails are cut). The clip then plays a 32-bit float WAV written beside the project (`<project> Effects/`, or `~/Music/Olympus Effects/` for an unsaved project), a new file each time, never overwritten. Applying again renders from the original, so a chain does not stack; `plugins: []` restores the original. The position, length, fades and gain line stay, and a stretched clip keeps its stretch. One undo step. A MIDI, bus or frozen track, a missing file, an unknown plugin or one that cannot run stereo, and a render or a take in progress are refused with the reason. The project is version 8 only when a clip has effects; loading never runs a plugin, it plays the WAV, and a missing WAV is a warning that keeps the chain. The window has no control for it. Tests `[98]`. |
| **Mixer scenes** | `save_scene` (`name`, `overwrite`) keeps the mix as a named snapshot in the project: the master gain and the master plugins' bypasses; each track's fader, pan, mute, solo, sends (bus, level, pre-fader, mute), each chain slot's plugin name and bypass, a MIDI track's instrument's plugin name and bypass; each group's VCA offset. Plugin settings, clips and automation are not in it. `recall_scene` (`scene`, `dry_run`) puts it back and lists what differs; it restores a slot or an instrument's bypass only when that place still holds the same plugin, and lists what it left and why (another or no plugin, a frozen track's chain or instrument, a missing bus or group, a send that would now close a loop). A recorded track's sends become the scene's: a send that is skipped (a feedback cycle, a bus that is gone) is not on the track afterwards. It also says which automation lanes play over or beside recalled values. Tracks added after the save are not touched; a removed track leaves the scenes and their send targets are renumbered. `diff_scenes` (`a`, `b`, or the current mix) lists only what differs; `list_scenes`, `delete_scene`. Save, recall and delete are one undo step each and are refused during a render or a take. Up to 100 scenes, names unique in any case. The window has no control for them. Tests `[99]`. |
| **MCP Server (`OlympusMcp`)** | JSON-RPC 2.0 over stdio (`68` tools; `get_engine_stats` measures the engine offline and reads the window's `engine.json`): project/track/clip/tempo/marker/loop/master CRUD, `get_tempo_map`/`set_tempo_map` (points with ramps, meters, `dry_run`) and `convert_time` (bar, beats, ticks, samples, seconds), `stretch_clip` (a ratio, a length or from one bpm to another, plus pitch; `dry_run`), `detect_transients`, `strip_silence` (lists the regions it keeps; `dry_run`), `conform_to_tempo` (puts a track's transients on the grid; `dry_run`), `set_punch`, `comp_take` and `promote_take` (the take lanes' comp and promote), `list_playlists`/`new_playlist`/`switch_playlist`/`rename_playlist`/`delete_playlist`, `undo`/`redo`, `set_track` colour, polarity, group and `monitor`, `add_group`/`set_group`/`remove_group`, `add/remove/move/bypass/set_plugin_wet/set_plugin_point/set_chain/copy_chain` (`≤ 64` plugins/chain, `≤ 128` target tracks), `list/set_parameter` (text readback verified), `list/load_preset`, `get/set_plugin_state` (base64), `plugin_notes`, `import_midi`/`export_midi`, `set_clip` gain line (`gain_envelope`), layer and beat/sample `lock`, `add_marker` `lock`, `set_layering`, `set_automation_mode`, `set_clip_effects` (a plugin chain rendered onto a clip), `list_scenes`/`save_scene`/`recall_scene`/`diff_scenes`/`delete_scene`, `render_stems`, `analyze_audio`. |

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

- **`OlympusTests` (101 test groups + `TempoTests.h`):** Session, `renderStems` alignment & mix-only byte parity, latency compensation across tracks (Hestia block-by-block), XML v1–v11 & relative paths, playlists [96], ripple edits [97], region effects [98], mixer scenes [99], solo-isolate and solo-safe [100], insert points [101], `68` MCP tools (`get_engine_stats` and `analyze_audio` among them), engine stats [85]-[90], layered clips, crossfades and the clip gain line [71], track colour, polarity, groups and VCA, layered clips and the clip gain line, automation modes (Write, Touch, Latch), punch, input monitoring, MIDI input recording, loop takes and comping, time stretch and pitch [92] (a `1 kHz` sine stays within `5 cents` at ratios `0.5` to `2.0` and clicks within `1 ms` of their new place), stretched clips [93] and the four stretch tools [94], `Editor` undo/redo (timeline, MIDI `BasicSynth`, automation curves, structural track/plugin chains), `Recorder` start latch / `64`-input cap / chunk atomicity, clipboard, MIDI files (round trip, type 1, file tempo), `Catalog` deduplication, `0 dBFS` rail / NaN recovery.
- **`OlympusUiCheck` (54 UI/lifecycle groups):** `MONITOR` strip/bypass/`monitor.xml`, recording inputs & latencies, safe-start `.pedal` guards, save/autosave/recovery, external reload, render cancel cleanup without UI lock wait, `Export` mix-only, Piano Roll & Velocity Lane, automation lane UI, track colours, groups and the VCA strip, layered clips, the automation mode button, the punch lane and count-in, `MON`, take lanes, and `16:10` window layout.
- **CI:** Runs `OlympusTests` + `OlympusUiCheck` on Linux ([.github/workflows/olympus.yml](../../.github/workflows/olympus.yml)) using stand-in `test::GainPlugin`; pass `OLYMPUS_PLUGIN_DIR=$PWD/plugins/hermes/build` to test a real VST3.

### Limits

- **Measured load is this process, offline, not the device.** `get_engine_stats` plays the session through `processBlock` in this process with no audio device; its load says nothing about the device's buffer, driver or other applications. The window's own figures (`engine.json`) cover its last run: from the first tick that sees a play or record to the stop, counted from the run's start (its counts are baselined, and a new project or an open resets the engine's stats).
- **What comes next** (the plan, its order, its rules and the agent contract each new tool must meet) is in [docs/ROADMAP.md](docs/ROADMAP.md), which also says which shipped designs were adopted and re-implemented and which are Olympus' own.

- **Tempo map:** a point can ramp linearly (in beats) to the next point's bpm, and the map can hold several meters; both are saved (project version 5 or later) and set by `set_tempo_map`, which is pinned by tests `[78]` to `[80]`. A clip, a MIDI clip or a marker is sample-locked by default; `set_clip` (`lock`; on a MIDI track the same `lock` sets its MIDI clip) and `add_marker` (`lock`) lock it to its beat, and a tempo change moves a locked item to that beat in the same undo step (`set_tempo_map` lists the `moves`, dry run too). The audio does not follow a tempo change.
- **Parallel tracks are off by default, and never run on a real device.** `parallelTracks` in settings.xml turns on helper threads that render the independent tracks (the output is the same bytes, tested in [91]); the window has no control for it. `get_engine_stats` takes `parallel` for one measure. The renders stay serial. No speed-up is claimed or measured on a device.
- **Stretching is offline and has not been listened to.** The result is rendered whole on the message thread, so the window and the server wait: on the development Mac `60 s` of stereo took about `1.2 s` to stretch and `3 s` to pitch-shift. It runs again when a project opens or the rate changes. Quality is checked by numbers (pitch, level, where clicks land) on test signals only, never by ear or on real music. Sustained sound can change character, more at large ratios. `conform_to_tempo` follows the detected transients, so soft attacks can be missed: use `dry_run` first.
- Fader/pan live in track headers; plugin UIs open in separate windows (no inline panel).
- **Loop recording:** needs layered clips (refused at `REC` otherwise); each pass is cut at the stop, and a pass under `100 ms` is dropped; a note held across the loop's wrap ends at the loop's end; a take with a punch is not a loop take (the punch wins).
- **Recording & hardware unverified by ear:** Never tested on a real audio interface, the macOS microphone prompt, a real disk stall (`~6 s` writer buffer; on a slow disk stopping a take shows `Writing the take` until its files are closed, then reads them back on the UI thread) or a real third-party correction plugin. Punch-in, loop recording, comping, take lanes, input monitoring and MIDI keyboard input have not been played on real hardware either.
- **Scanning & UI details:** Plugin scanning runs on the message thread (hangs caught on next launch via `.pedal`); no macOS CI job yet.

## Build & develop

See [root Build & develop](../../README.md#build--develop) for shared prerequisites and image-generation rules, [Quick launch](../../README.md#quick-launch) to run the app, and [CLAUDE.md](CLAUDE.md) for invariants.

```bash
scripts/build.sh olympus            # OlympusTests and OlympusUiCheck
scripts/build.sh olympus snap       # docs/screenshot.png, screenshot-record.png and screenshot-mixer.png
scripts/showcase.sh olympus         # regenerate docs/showcase.gif
scripts/build.sh olympus app        # standalone app
scripts/build.sh olympus OlympusMcp # 68-tool MCP stdio server
OLYMPUS_PLUGIN_DIR=$PWD/plugins/hermes/build scripts/build.sh olympus tests
scripts/build.sh olympus OlympusPlaybackProbe   # then run it: the listening test's stand-in, below
```

**When playback stutters or is silent.** `OlympusPlaybackProbe <project.olympus> <plugin folder> [seconds] [buffer] [rate] [start] [solo track]` opens a real project with its real plugins (the folder holds only the plugins it uses, so the scan stays short) and plays it through the window's own device path in real time, with the window's timer and paints running. It prints the callback's mean and worst time against the block's length, the blocks that ran over, the blocks the session's lock missed, the silent blocks, and the peak per second; `solo track` times one plugin alone. The app itself writes `~/Library/Logs/Olympus/diagnostics.log` (a line each second when a block ran over, a playing transport's block was silent, or the device gave no output) and, when its window stops answering for three seconds, a `freeze-<time>.txt` stack sample beside it.

Plain CMake & MCP registration (from `apps/olympus`):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target Olympus OlympusMcp -j 10
./build/OlympusMcp_artefacts/Release/OlympusMcp [--plugins <folder>] [--project <file.olympus>]
claude mcp add olympus -- /path/to/pantheon-suite/apps/olympus/build/OlympusMcp_artefacts/Release/OlympusMcp
```

## Licence

AGPL-3.0-or-later, source only — see [root Licence](../../README.md#licence) and [NOTICE](../../NOTICE.md).
