# Olympus: what the tests measure

One claim per line; `[n]` is the group (`OlympusTests`) or section (`OlympusUiCheck`) that proves it. `OlympusTests <part of a group's name>` and `OlympusUiCheck <section number>` run one.

## OlympusTests (the numbered groups + `TempoTests.h`)

### Tracks, clips and mixing

- [71] Layered clips, crossfades and the clip gain line.
- [96] Playlists.
- [97] Ripple edits.
- [98] Region effects.
- [99] Mixer scenes.
- [100] Solo-isolate and solo-safe.
- [101] Insert points.
- [102] Mute points.
- [104] Sidechain routing: the refusals by name (direct, `add_plugin`, `set_plugin_wet`, `route_sidechain`) with nothing changed.
- [104] Sidechain routing: the ducking by 0.25 / (1 + 10 x 0.125), `none`, one undo, the self, cycle, master and slot refusals.
- [139] Sidechain timing: the ducking begins on the key's own sample with either side later, after the fader and on a bus, and live playback equals the render. A frozen track keeps that ducking, with the key through a bus or a send too.
- [141] Wet and dry in time: a step through a plugin `64` samples late stays that step at any wet, before and after the fader, on a bus, the master and the monitor chain.
- [126] Moving a track: all 42 moves of seven tracks keep the routing by name, the bytes of `mix.wav` and the stems, and the playback.
- [126] Moving a track: one undo step, frozen tracks, scenes older than a track, save and open, `move_track`.
- [130] A duplicated track holds all that the project saves of it and its stem is the same bytes, with the other tracks' routing, scenes and sums as before.
- Track colour, polarity, groups and VCA, layered clips and the clip gain line.
- Automation modes (Write, Touch, Latch).

### Stretch and pitch

- [92] Time stretch and pitch: a `1 kHz` sine stays within `5 cents` at ratios `0.5` to `2.0` and clicks within `1 ms` of their new place. A made guitar of `16` plucks at `0.8` and `1.25` keeps each attack's rise within `1 dB` and its place within `10 ms`, and `25 ms` pieces of it are like the source to `0.975` in the middle, in both settings. At most a quarter of the onsets a sensitive detector finds in a held chord are protected as attacks. Two seconds after a stretched part, one at its own speed is the source again, `60 dB` down, and until then, as in the stretched part, no period of a `41.2 Hz` or `55 Hz` note is more than `25` cents off (`40` in the fast setting), at `48` and `96 kHz`. Both windows last at least `30 ms` at every sample rate from `44.1` to `384 kHz`. The fast setting makes half as many frames, and noise pulses with them by up to `1.5 dB` (`0.5 dB` in the high one).
- [93] Stretched clips.
- [94] The four stretch tools.

### Recording and playback

- [118] The master's live loudness against the offline measure, on bursts too, and with the blocks that missed the lock.
- [140] Plugins, tracks, a project and audio that are taken out are destroyed with `Session::lock` free, by a batch too.
- Punch, input monitoring, MIDI input recording, loop takes and comping.
- `Recorder` start latch, `64`-input cap and chunk atomicity.
- `0 dBFS` rail and NaN recovery.
- Latency compensation across tracks (Hestia block-by-block).
- [30c] A plugin `64` or `2000` samples late, switched off and on while it plays: the other track's output and send, a sidechain key's wait and a click of the metronome go on without a gap or a step, and afterwards equal a session that was never switched.
- [30d] A track `64` or `2000` samples late, unfrozen while it plays: the other track's output and send stay without a gap. Nothing the unfrozen track's plugins held from before is heard (`64` and `200` samples).
- [85]-[90] Engine stats.
- [142] The engine figures read without `Session::lock` equal the locked ones, and a reset asked for without it reads as zero at once.

### MIDI

- [106] MIDI tools: the table, names and paging of `describe_midi`, quantize by strength, a selection, velocity, legato, humanize repeatability.
- [106] MIDI tools: one undo step, a dry run that changes nothing, refusals that change nothing.
- [129] A MIDI clip split at any sample keeps where its notes, bends and pedal start and end; a note over the cut is struck again there.
- [133] Channel pressure, key pressure and program changes in a clip.
- [127] A muted MIDI clip is silent live, in a missed block, a render, a freeze and an export.
- [127] A note that an edit, UNDO or REDO takes away while it sounds ends, while a key, pedal or wheel held live goes on.
- MIDI files: round trip, type 1, file tempo.

### Render and export

- `renderStems` alignment and mix-only byte parity.
- [105] `export_mix` with no level change is the render's own bytes at 16 and 24 bits.
- [105] `-14 LUFS` measures within `0.1` on the written file, and a hot target stops at its ceiling.
- [105] Ranges are sample-exact, dither is off by default and repeatable, refusals change nothing, a cancel leaves no file.
- [132] An export at another rate, with the stems and by a saved profile.

### Session, undo and settings

- Session, XML v1–v15 and relative paths.
- `Editor` undo/redo (timeline, MIDI `BasicSynth`, automation curves, structural track/plugin chains), and the clipboard.
- `Catalog` deduplication.
- [123] Edits that keep sound and data: automation by slot and by instrument, a snapshot at another rate, controllers at a trimmed edge, copied sidechains, shared settings.
- [124] Edits that would be lost are refused, a paste after a tempo change, a renamed group in the scenes.
- [125] Two programs changing the settings file at once, a snapshot too long to convert.

### The MCP server

- `120` MCP tools (`get_engine_stats` and `analyze_audio` among them).
- [107] Capabilities: the tools, profiles and MIDI ops are the server's own and each reported limit is the number its tool refuses past (`measure_over_time_rows`: the number it widens its steps to keep).
- [127] What the server makes it can change and delete: MIDI clips, notes, controllers, automation lanes, markers, scenes, instruments, copies and missing files.
- [69] `import_midi`: a score's grace note, whose note-off is at its own tick, comes in as one tick, and the next note of its pitch keeps its length.
- [117] A DAWproject's tempo and meter changes come in and are not named; a note clip's loop and inner start are named when they are left out.
- [143] A DAWproject's warped clips: a 170 bpm loop in a 90 bpm project at its beat and length within `2` samples, clicks of the file at the warp's beats within `5 ms` for one slope and for three, clips in clips cut to their window, one render for six clips with the session's lock free, and what is left out named: an audio clip on a note track, a clip only a loop's later passes play, a crossfade, a stretch past the memory limit, a clip with no length. A file whose `playStop`s are lengths comes in at its places within `2` samples, and a recording whose `duration` is 600 times too short beside its `playStop` at its whole length, while slices keep theirs. A dry run counts the same audio files; `300000` disabled clips are answered in under `5 s` with `500` names and how many more. Under `1000` gliding tempo points, `2000` clips of `300` warp markers, and `2000` clips inside `15` looped ones, are each judged in under `3 s`; a clip of `20001` markers, and the clips past the limit of the import, are named.
- [144] A DAWproject's automation by the fader's id: track, beat, value and curve, in gain and decibels; the master makes no track; `5000` points in under `2 s`; automation that stands in clips, cut to each clip.
- [145] A DAWproject's tempo and meter: holds, ramps, jumps and meters on bar lines, with clips, notes and markers at their beats; what cannot be held is named and the import accepted; a project with tracks keeps its tempo. The transport's meter runs before the first meter change, and its tempo is named when the curve starts later with another; a clip under `999` long glides is named within `2 s`. A fader line of 15 dB while 150 bpm falls to 100 is within `0.2 dB` of the one in beats, a pan line within `0.005` of its way, and so is a line over a sudden change; a line in seconds stays even in time. `200000` steep lines under `999` glides come in within `3 s`, those past the limit named.
- [146] Large DAWproject files under `1000` tempo points: `300000` automation points in seconds come in at their places in under `3 s` and `200000` notes of one clip in under `10 s`, and the project writes the points in their order in under `3 s`; a track name of 5 MB over `2000` clips, and `2000` paths of `1000` and of `8000` characters, are judged in under `3 s`, the longer ones named. Of `20000` markers the first `1000` come in and the others are named, and `400` files of one name in a zip of `60400` entries are written with a number each, both in under `10 s`.
- [136] Anomalies and claims: single faults put into clean stems and notes, each found alone and at its place; claims confirmed, contradicted, stale and unsupported, a second number that nobody checked, and a suspected finding that stays suspected.
- [128] The listening tools against sounds whose answer the test made: where parts enter, chords from notes and from sound, a vibrato, a 4:1 compressor, echoes and a 1.5 s decay.
- [128] The listening tools: a louder copy that is found equal, and no change to the session.
- [134] `describe_mix`, `measure_over_time` and `describe_rhythm` against parts whose level, pan, covering, peaks and timing the test made.
- [135] `describe_chain` against plugins whose work the test made: a gain, a dip in one bar, a cut of the highs alone, a 4:1 compressor, ducking under a side-chain.
- [131] The server's grid, arm and input, monitor chain and user presets.
- [137] The user's sounds: `have`, `missing` or `unknown`, kept across sessions, shown with each plugin, and a missing one refused with nothing changed.
- [138] Detected sounds: a plugin that refuses what the user has no licence for is seen through, one that takes a made-up name is not believed, registered libraries are read, and nothing is kept.

## OlympusUiCheck (75 UI/lifecycle groups)

### Menus and editing

- [73] The clip menus' mute, rename and beat lock.
- [76] The refusals of the tempo, time signature and marker menu during a render.
- [77] The refusals of the arrangement's keys, menus, drags and track controls during a render.
- [79] Splitting, duplicating, copying and cutting MIDI clips from the menu and the keys, alone and with audio clips.
- [80] The piano roll's `Cmd+X` and the selection of controller points.
- [81] `Duplicate track`, with what follows it and when it is refused.
- [82] One undo step each and refused during a render, the menus for:
  - solo isolate and safe, the mute point, width, the insert point, copied plugins, scenes and parallel tracks
  - playlists, conform, stretch, silence, ripple, clip effects, beat-locked markers, automation lanes and strumming
- Moving a track by its header or its menu; tempos and time signatures from the ruler's menu.
- Piano Roll (`Steps...`, `CTRL` and Velocity Lane), automation lane UI and the automation mode button. [61] A Touch pass with the window's own timer, the device in real time and a loop's wrap: each side of the wrap has the fader's value, the rest the fader's level from before the pass (its lane was empty), and it is one undo step.
- Track colours, groups and the VCA strip, and layered clips.

### Recording and monitoring

- [42] The loop's join and the end of the audio step no more than the material does, with up to 192 samples of latency; a loop whose sides meet is not changed.
- [18] In a closed loop (the output fed back to the input), the metronome, the count-in, the music and a take of them are on the beat within a sample, with latency in a track's chain, the master chain, the monitor chain and all three.
- Recording inputs and latencies, the punch lane and count-in, `MON`, take lanes.
- `MONITOR` strip, bypass and `monitor.xml`.

### Projects, export and lifecycle

- [74] OPEN's autosave offer.
- [75] Clearing the recent projects.
- [78] A snapshot whose file cannot be deleted and more of them than the `LIB` menu lists.
- [84] **PLUGINS > Sounds I have**: the dialog and the server keep one list.
- Safe-start `.pedal` guards, save, autosave and recovery, external reload.
- Render cancel cleanup without UI lock wait.
- `Export` mix-only, ranges and cancel; `LUFS` loudness check and live `M/S/I` read-out.
- `LIB` menu and DAWproject import, `engine.json` reporting.
- `16:10` window layout.
