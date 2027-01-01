# Olympus: controls and capabilities

What the window and the session do, one fact per line.

The MCP server's own tools and rules are in [MCP.md](MCP.md); what was measured is in [MEASURED.md](MEASURED.md); the limits are in the [README](../README.md#limits). `Tests [n]` is a group of `OlympusTests`, `UiCheck [n]` a section of `OlympusUiCheck`.

## Tracks and clips

### Tracks

- Unlimited stereo audio and MIDI tracks; a MIDI track plays `BasicSynth` (16-voice) or a MIDI plugin.
- A MIDI track armed for `REC` records the notes and controllers of a hardware keyboard into a MIDI clip.
- A plugin's optional stereo sidechain input can be fed from another track (`sidechainTrack`; [Sidechain routing](#sidechain-routing)).
- Non-stereo plugins are refused, and so are files `> 2 hr`.

### Track order

- Drag a track's header up or down by its name or its empty area: a line shows where it lands; held past the edge, the lanes scroll.
- Or take `Move up` / `Move down` from the menu of its name (right-click).
- Outputs, sends, sidechains and mixer scenes keep naming the same tracks, and the sound does not change by a sample. One undo step.
- A frozen track moves too; a move is refused during a recording or a render.
- An `Auto` track colour follows the place in the list, and so do the numbers in the stems' file names.
- An open automation pass ends at the move, and the clipboard is cleared.
- `Duplicate track` in that menu puts a copy right under it: clips, playlists, plugins with their settings, automation, fader, sends and output, as one undo step.
- The copy is not armed, and older mixer scenes do not know it.
- Tests `[126]`, `[130]`.

### Clips

- Clip move, split, trim, duplicate, rename, gain, fades, mute, lock to beats, and the `Cmd+C/X/V` clipboard.
- Missing files keep their place as silence.

### MIDI clips on the timeline

- A MIDI clip is split with `S`: the selected clip, else every audio and MIDI clip under the playhead.
- It is duplicated (`Cmd+D`, also together with audio clips), copied and cut as an audio clip is, from its menu too.
- A note over the cut ends there and is struck again in the right half, which starts with the pedal and bend in force.
- A frozen track's MIDI clip is not split (Tests `[129]`, UiCheck `[79]`).
- Its menu also renames, mutes and locks it.
- A muted one is silent live, in renders and in a freeze, and left out of a track or project export; exporting that clip itself still writes it.

### Layers and crossfades

- A new clip goes on top; raise to top and lower to bottom are in the clip menu.
- An upper clip's edges have equal-power crossfades; their length is set from the lane menu, default 10 ms.
- Layered is off for a version 3 file, which keeps its sum.

### Clip gain line

- `G` or the lane menu shows it: click to add a point, drag to move, Alt-click to delete.
- It goes from -60 to +12 dB and is kept on the audio through a trim or a split.

### Stretch and pitch

- A clip can be stretched (`0.25` to `4` times its file) and pitch-shifted (`±24` semitones) without changing the file.
- The project keeps the ratio, pitch and warp points and renders them again on load.
- `conform_to_tempo` warps each clip of a track so its transients sit on the grid.
- `strip_silence` cuts a clip into the parts that sound.
- Each is one undo step.
- In the window: the clip's menu (`Stretch and pitch`, `Strip silence...`) and the menu of a track's name (`Conform the audio to the tempo`).

### Playlists

- A track keeps several named playlists of its clips (audio and MIDI); one of them plays.
- `new_playlist` makes one from the playing clips (`from` `current`) or an empty one.
- `switch_playlist` plays another: the clips stay with their playlist, and a switch back renders the same `mix.wav` bytes.
- `rename_playlist` renames one, and `delete_playlist` deletes one (not the one that plays).
- `list_playlists` says what each holds.
- Each is one undo step.
- In the window they are under `Playlist` in the menu of the track's name; the lanes show the one that plays.
- A project with a playlist is written as version 7; one without is written as before.
- Tests `[96]`.

### Ripple edits

- `move_clip` and `delete_clip` take `ripple` (true) with `ripple_tracks` (the tracks they shift; left out, the clip's own track) and `dry_run` (lists the moves, changes nothing).
- A ripple delete moves the audio and MIDI clips of those tracks that start at or after the removed clip's end earlier by its length.
- A ripple move shifts the clips that start at or after the moved clip's old end by the same amount, and stays on the clip's track.
- Clips that start before that point stay. Markers, the loop, the punch and automation do not move.
- A bus or frozen track among the tracks, a duplicate or unknown one, is refused.
- One undo step per call. Tests `[97]`.
- In the window the clip's `Ripple` menu deletes it or moves it to the playhead, with what follows on its track or on all tracks.

### Region effects

- `set_clip_effects` (`track`, `clip`, `plugins`: names, or `{plugin, state}` with the base64 `get_plugin_state` gives; `dry_run`) renders a plugin chain onto one clip.
- The clip's ORIGINAL file goes through the plugins in order, each a fresh instance, with the chain's latency taken off.
- So the output lines up with the original and is exactly as long (the tails are cut).
- The clip then plays a 32-bit float WAV written beside the project (`<project> Effects/`, or `~/Music/Olympus Effects/` for an unsaved project), a new file each time, never overwritten.
- Applying again renders from the original, so a chain does not stack; `plugins: []` restores the original.
- The position, length, fades and gain line stay, and a stretched clip keeps its stretch. One undo step.
- Refused with the reason: a MIDI, bus or frozen track, a missing file, an unknown plugin or one that cannot run stereo, and a render or a take in progress.
- The project is version 8 only when a clip has effects.
- Loading never runs a plugin, it plays the WAV; a missing WAV is a warning that keeps the chain.
- In the window the clip's `Effects` menu adds a plugin with its default settings, removes one, or restores the original.
- That menu also takes the track's plugins with the settings they have (one that is bypassed is left out, one mixed under 100% is refused).
- A clip's plugin has no window of its own, so set it up on the track first.
- Tests `[98]`.

## Tempo and automation

### Automation

- An `AUTO` lane per track (`VOL`, `PAN`, any plugin parameter) with linear, smooth and step curves.
- Each lane's mode `READ` / `TOUCH` / `LATCH` / `WRITE` records the fader, pan or plugin control while the transport plays (one undo step per pass).
- Around the first pass on an empty lane the control's value from before it was touched stays (Tests `[72]`).
- A plugin's lanes follow it when the chain changes.
- An instrument's lanes go with it when it is changed or removed (the window and `remove_plugin` say how many).

### Tempo map and grid

- Tempo map (`20–300 bpm`) and time signatures.
- Right-click the ruler to add a tempo at the nearest beat or a time signature at the nearest bar line.
- Right-click one that is there to change it, remove it or let the tempo glide to the next (the first ones stay).
- Pink flags are tempos, `>` one that glides; mauve flags are time signatures. A tempo added inside a glide ends the glide there.
- Grid (`bar`, `1/2–1/32`), snap, named markers, loop, and a metronome (not in stems). Its click and the count-in are heard as late as the music, whichever chain has the latency. Tests `[18]` of `OlympusUiCheck`.

## Mixing

### Faders and master

- Track fader and pan (`-inf` to `+12 dB`).
- Master fader (`-100` to `+12 dB`), which applies to playback and `mix.wav` only.
- `2 s` peak read-out and a latched `CLIP`.

### Colour, polarity and groups

- Track colour: `Auto` by index, or one of twelve swatches; a strip on the track header, a tint on its clips, a cap on its mixer strip.
- `Ø` polarity: both channels inverted at the source, before the chain.
- A group links its members' faders (one dB step, kept within `-100` to `+12`), mute, solo and arm while it is active; `Alt` (Option) acts on one track alone.
- A group's VCA fader (`-100` to `+12 dB`, double-click for `0`) is added to every member's fader and volume lane.
- The track menu is a right-click on the track's name; all of it is saved in `.olympus` and undone.

### Solo

- `S` on a track silences the tracks that are not soloed; a soloed bus keeps its feeders audible, and a soloed track its buses.
- `solo_isolate` on `set_track`: another track's solo does not silence this one; its own mute still does.
- An isolated track's buses become audible, but isolating a bus does not open the tracks that feed it.
- `solo_safe` on `set_track`: this track's solo cannot be changed. A direct call or click is refused with the reason, and a group link passes over it.
- `recall_scene` leaves a solo-safe track and lists it in `skipped`.
- Each call is one undo step, and `describe` shows both.
- In the window both are switches in the menu of the track's name (a solo-safe track's `S` button just does not change).
- Mixer scenes do not store either flag. Tests `[100]`.

### Insert points

- A plugin of a track or bus runs before the fader (`pre`, the default) or after the fader and pan (`post`).
- Set it with `set_plugin_point` (`track`, `slot`, `point`), or `point` on `add_plugin`; one undo step, and `describe` shows each slot's `point`.
- The chain keeps its order and slot numbers: the pre slots run in order, then polarity, fader and pan, then the post slots in order (polarity stays at the source).
- Pre-fader sends tap after the pre slots; post-fader sends, the output, the meter and sidechains take the signal after the post slots.
- Latency compensation counts both, and a pre-fader send waits out the post slots' latency so it stays aligned.
- `copy_chain` keeps each point; `set_chain` and a new plugin are `pre`.
- Refused: a master plugin (the master chain runs on the sum of the tracks, before the master fader), a track instrument and a frozen track.
- Refused too: freezing a track that has a `post` slot (freeze bakes the chain before the fader).
- In the window it is `After the fader` in the plugin's menu.
- Mixer scenes do not store the point. Tests `[101]`.

### Mute points

- By default a muted track is silent everywhere.
- `set_track` with `mute_pre_sends: false` (audio, MIDI or bus) makes its own mute leave the pre-fader sends sounding.
- The track then still runs its clips or input and its chain before the fader, and gives nothing to its output, post-fader sends or sidechains.
- Its meter is silent and it writes no stem, but what it sends is in that bus's stem and in `mix.wav`.
- A send's own mute still applies.
- A track that is silent because others are soloed stays silent; a muted one counts as a source for its pre-fader buses when it would be heard were it not muted.
- One undo step, `describe` shows it, and mixer scenes do not store it.
- In the window it is a switch in the menu of the track's name. Tests `[102]`.

### Sidechain routing

- A plugin with a second stereo input is keyed from another track: `route_sidechain` (`track`, `slot`, `source`: a track number or name, or `none`).
- `sidechainTrack` on `add_plugin` and `set_plugin_wet` does the same.
- A plugin without that input, or not installed, is refused with its name ("'Test Gain' has no sidechain input, ...") and nothing changes.
- The window's Sidechain menu greys the sources out.
- The key arrives in time with the audio it works on, whichever of the two has more latency. Tests `[139]`.
- A freeze keeps the ducking: the key plays as in the mix (a muted source gives none, a solo does not count), and it is baked in.
- Setting a route is one undo step; `describe` shows `sidechain_input` per chain entry.

### Stereo width

- Each track has a width from -1 to 1 (`width` on `set_track`): 1 is as is, 0 is mono (both channels the mean of the two), -1 swaps the channels.
- It is applied before the fader and the balance pan, so the pre-fader sends keep the chain's own signal while the output, the post-fader sends and the stems carry it.
- In the window it is `Stereo width` in the menu of the track's name.
- One undo step, not automated; a project is version 13 only when a track or a mixer scene uses a width other than 1.
- Tests `[103]`.

### Mixer scenes

- `save_scene` (`name`, `overwrite`) keeps the mix as a named snapshot in the project. Up to 100 scenes, names unique in any case.
- It holds the master gain and the master plugins' bypasses, and each group's VCA offset.
- It holds each track's fader, pan, mute, solo and sends (bus, level, pre-fader, mute), each chain slot's plugin name and bypass, and a MIDI track's instrument's plugin name and bypass.
- Plugin settings, clips and automation are not in it.
- `recall_scene` (`scene`, `dry_run`) puts it back and lists what differs.
- It restores a slot or an instrument's bypass only when that place still holds the same plugin.
- It lists what it left and why: another or no plugin, a frozen track's chain or instrument, a missing bus or group, a send that would now close a loop.
- A recorded track's sends become the scene's: a send that is skipped (a feedback cycle, a bus that is gone) is not on the track afterwards.
- It also says which automation lanes play over or beside recalled values.
- Tracks added after the save are not touched, wherever they are moved (a project with such a track before a recorded one is version 15).
- A removed track leaves the scenes, a moved one keeps its strip, and their send targets are renumbered.
- `diff_scenes` (`a`, `b`, or the current mix) lists only what differs; the others are `list_scenes` and `delete_scene`.
- Save, recall and delete are one undo step each and are refused during a render or a take.
- In the window they are in the `LIB` menu. Tests `[99]`.

## Recording

### Loop recording and takes

- With the loop on and layered clips, `REC` records each pass of the loop as a take.
- The loop's points are fixed at `REC`; the playhead moves to the loop's start first if it is outside it.
- The passes of one stop share a take group, numbered in order, and the last pass plays.
- `TAKES` on a track header shows when a take group has two or more takes, or while the lanes are open.
- It opens one 22 px lane per take under the track, labelled `Take N`, dimmed where another take or a comp covers it and lit where it plays.
- A drag across a take's lane makes a comp of that range (one undo step, snapped to the grid when snap is on, with the layers' crossfade at its edges).
- A click on the label puts the take on top.
- Without the loop a take is one clip in a group of its own.

### Punch and count-in

- `PUNCH` (red lamp on the transport): a take is recorded from two bars before the punch-in and trimmed to `[punch-in, punch-out]` when you stop, as one undo step.
- It needs layered clips; a take that ends before the punch-in or starts after the punch-out is not placed and is named.
- `I` and `O` set the punch-in and punch-out at the playhead.
- The lane under the loop shows the range (red, dim while off) and is dragged like the loop.
- `COUNT` (`0`, `1` or `2` bars) plays clicks at the tempo of the record point before a take, with the transport held; the take starts when they end.
- The count-in is a setting of the machine, saved with its settings.

### Input monitoring

- Each audio track's `MON` (on its header, beside `IN`) cycles `OFF` → `AUTO` → `IN`.
- `AUTO` hears the track's device input while the transport is stopped or a take records, and its clips while it plays.
- `IN` always hears the input.
- The input runs through the track's plugins, fader and pan, so it is heard late by the chain's latency (the GUIDE warns past `20 ms`).
- It is never in a render, a freeze or `mix.wav`; the mode is saved per track (`monitor`) and undone.
- Use headphones: speakers feed back.

## MIDI

### Notes, step sequences and strums

- `add_notes` (`track`, `clip`, `notes`) adds up to 500 notes per call as one undo step.
- A note has `start_beats`, `duration_beats`, `pitch` (a number or a name like `C4`) and `velocity`.
- `step_sequence` writes lanes of `x`, `X` accent and `.` patterns on a `step_beats` grid, with `repeat` and `gate`.
- `strum` is an op of `transform_notes` (`spacing_beats`, `direction`).
- In the window, `STEPS...` in the piano roll writes a step pattern, and in its tools menu a strum is `1/16` of a beat from note to note.
- Tests `[114]`.

### Controllers in a MIDI clip

- `add_controllers` (`track`, `clip`, `controllers`, `clear`, which alone empties them) takes up to 500 a call; one undo step.
- A controller is `{beats, cc, value, channel?}`, `{beats, bend, channel?}`, `{beats, pressure, key?, channel?}` or `{beats, program, channel?}`.
- Kept in the clip: control changes (the sustain pedal is cc 64), pitch bends, channel pressure, the pressure of one key (`key`) and program changes.
- A note that is transposed takes its key pressure along.
- They are saved in the project (version 14, or 16 with a pressure or a program change; only when one exists) and played to the track's plugin or synth with the notes.
- `describe_midi` lists them (`controller_count`, `controllers`); `import_midi` and `export_midi` carry them.
- A recorded take keeps what the keyboard sent as controllers too, all but the channel mode messages (120 and up) (Tests `[119]`, `[133]`).
- Tests `[116]`, `[133]`.

### Controller lanes in the piano roll

- The `CTRL` area shows up to four controllers at once, each in a lane of its own (`+` and `-`).
- The box says which one the lane clicked last shows, any control change by its number included (UiCheck `[83]`).
- Click adds a point, drag moves it, Alt-click or right-click deletes it (Tests `[121]`).
- A click on a point selects it, `Shift`+click adds or takes away one, `Shift`+drag on the empty lane selects a range in time.
- `Delete`, `Cmd+C`, `Cmd+X` and `Cmd+V` act on the selected points, or on the selected notes: never both are selected.
- A paste lands at the playhead, for points only in the lane of the same controller (UiCheck `[80]`).

### The step sequencer dialog

- The piano roll's `STEPS...` dialog has eight lanes of up to 64 steps, clicked or dragged to hit, accent and rest, written as `step_sequence` does.

### MIDI files

- `.mid/.midi` files import as new MIDI tracks (file tempo optional over MCP).
- A clip, a track or all MIDI tracks export as a type 1 file at 960 PPQ.

## Export and projects

### Export

- `export_mix` renders the mix once as float, cuts it into the ranges, brings each to the target, quantises and writes it.
- `profile`: `float`, `master_24` (default), `cd_16` or `streaming`.
- `bits` (16 or 24), `format` (`wav` default, `flac`, `aiff`), `channels` (`stereo` or `mono`), and `folder`, `dither`, `ceiling_db`, `tail_seconds`, `dry_run`.
- `ranges` `[{name, start_seconds, end_seconds}]`: one file each, named by the range; none: `mix.wav`. At most `64` ranges and a `60 s` tail.
- `normalise_to` is `{lufs}` or `{true_peak_db}`. A loudness target never passes the true-peak ceiling (default `-1 dBTP`): it stops there and `limited_by_ceiling` says so.
- Every file is read back from disk and its `analysis` comes back with the `gain_db` applied.
- The analysis is integrated and short-term loudness, loudness range, true peak, sample peak and clipped samples.
- Dither is triangular, off unless the profile or the call asks, and gives the same bytes twice.
- At no change, no dither and no ranges the file is the render's own bytes at that depth.
- Nothing is written unless every file can be: a refusal says why and what would work; a cancel leaves the folder as it was.
- A file the session itself uses, its undo history and its snapshots included, is never replaced, here and in `render_stems`: choose another folder.
- `dry_run` lists the files, whether each would replace one, and renders nothing.
- `sample_rate` (`44100` to `192000`; default the session's) converts what was rendered, with nothing above the new half rate folded back (a tone the new rate cannot hold is over `100 dB` down).
- `stems: true` also writes every audible track as a file in the folder `stems`, whole, with the same format, rate and bits but no master gain and no level target.
- `set_export_profile` keeps such settings under a name in the settings file (up to `50`), for `export_mix` and the window alike (Tests `[132]`).
- Mono averages L and R and its numbers are measured as played on two speakers (Tests `[115]`).
- A mix over `2 h` is refused (at a rate over `149 kHz` sooner: `101 min` at `176.4 kHz`, `93 min` at `192 kHz`).
- An export holds the mix as float in memory: about `2.8 GB` for `2 h` at `48 kHz`, more in step with a higher rate.
- While a rate is converted it holds both rates' copies, up to twice that for one range that covers it all.
- Tests `[105]`.

### Export dialog

- It offers the profiles, your own too, the format, the sample rate, the stems and mono, and keeps its choices as a profile when you name one (UiCheck `[39]`, `[69c]`).
- It reports the measured loudness.
- It also takes a loudness target of -14, -16 or -23 LUFS and a range (the whole mix, the loop, or each marker section).

### Loudness read-out

- The master shows a live read-out, `M`, `S` and `I` in LUFS (momentary, short-term and integrated since play started; Tests `[118]`).
- `I` is gated on overlapped 400 ms blocks, as the offline measure is.
- The `LUFS` button renders the whole mix offline and says the integrated loudness and true peak (UiCheck `[39b]`); it changes nothing in the project.

### Project files and undo

- `.olympus` is XML v4; a project takes a later version only when it uses what that version added:
  - v5: a ramp, a second meter or a beat lock
  - v6: a stretched clip
  - v7: playlists
  - v8: clip effects
  - v9: a mixer scene
  - v10: a solo-isolated or solo-safe track
  - v11: a post-fader plugin
  - v12: a track whose mute keeps its pre-fader sends
  - v13: a track or scene stereo width
  - v14: MIDI controllers
- v1 to v3 load, layered off. For v15 see [Mixer scenes](#mixer-scenes), for v16 [Controllers in a MIDI clip](#controllers-in-a-midi-clip).
- `120 s` autosave (`.olympus.autosave` / `autosave-untitled.olympus`).
- The start offers a newer autosave, and so does OPEN for the project it opens, where "no" keeps it until that project is saved.
- An external save of the open project reloads it; with unsaved changes the window asks first. A save over a file that was changed meanwhile (while playing, say) asks too.
- Full structural and parameter undo/redo.

### LIB menu

- The `LIB` button after Open lists recent projects, new from a template and the template folder.
- It holds the project's snapshots: save (with a question before a name in use is replaced), restore as one undo step, delete.
- It has "Import DAWproject session...".
- "Clear the recent projects" empties the list, for the server too.
- UiCheck `[ui] library`, `[75]`.

### Recent projects and templates by name

- `list_recent`: the last 10 projects opened or saved, newest first, and whether each file is still there.
- `set_template_folder` and `list_templates`: the `.olympus` files of the folder (name, tracks, size, date).
- `new_from_template` takes `template` (a file name of that folder) as well as `path`.
- They are kept in the settings file the window uses (`Settings.h`: `recentProjects`, `templateFolder`).
- Each program reads the file again before it shows or changes them, so the window and the server share one list while both run.
- The server's own main sets that file, a test sets its own. Tests `[113]`, `[123]`.

### Templates

- `new_from_template` (`path`, optional `name`) starts a project from any saved `.olympus` file.
- Tracks, plugins and settings, clips, markers, tempo, scenes and master come over; `warnings` lists what could not load (a plugin not installed, audio missing).
- The new project has no file, so `save_project` needs a path and the template is never overwritten. The template is only read.
- It has its own name, an empty undo history and no snapshots.
- Not allowed in a `batch`. Tests `[110]`.

### Import a session

- `import_session` (`path`, `audio_folder`, `dry_run`) reads a `.dawproject` file or a REAPER `.rpp`, as ONE undo step.
- It brings the audio tracks (fader, pan, mute) with their clips, and a DAWproject's note tracks as MIDI tracks with their note clips.
- From a DAWproject it also brings the markers and the volume and pan automation, named by the fader's id or by name, in gain or decibels, with its holds and lines. A line of gain becomes a line in dB, equal at its points. Where the tempo changes under a line whose times are in beats, points are added so that it stays even in beats, within 0.1 dB, or 0.002 of the pan's way from left to right. One import adds at most 100000 such points and one line some 4000: a line that needs more stays even in time, and its lane is named.
- Volume and pan automation may also stand in clips on a lane: each clip's points come in at its place, cut to the clip, and its last value stays until the next clip.
- A clip with no `duration` ends at its `playStop`. In a file where one such `playStop` is not after its `playStart`, they are all read as lengths, as some programs write them.
- A clip alone inside another whose own `playStop` and the clip around it are both over `100` times its `duration` comes in up to that `playStop`, and `skipped` says so: one real file gave its whole recording 0.435 beats.
- Clips inside clips come in as one clip each, cut to the clip that holds them. Warp markers become a stretch: the audio follows them within `5 ms`, and a map within `1 ms` of the file's own speed is no stretch.
- A stretch is rendered once for all the clips that share it, before the import changes anything. A project that changes meanwhile is refused.
- The stretches of one import take at most `4 GB` of memory together: a clip whose stretch would go past it is left out and listed.
- Into a project with no tracks it also brings the tempo and meter, with their holds, ramps, jumps and meter changes on bar lines. A project with tracks keeps its own, and warped clips follow that.
- Before the first meter change the file's transport meter runs (the first change's own when the transport gives none Olympus holds). Before the first tempo change that change's own tempo runs, and a transport tempo that differs is listed.
- The audio is written into `NAME.import` beside the file. A REAPER file's audio stays where it is (a missing file is named).
- Listed by name in `skipped`: plugins and FX chains, other automation, sends, track groups, the master (its fader, plugins and automation; it makes no track), loops and fades of clips (the points of a looped automation clip come in once; a crossfade is a fade; a clip that only a loop's later passes play is left out), a note clip's inner start, and a clip that is not an audio file.
- Left out and listed too: a disabled clip, a clip with no length, an audio clip on a note track, an audio file outside the project file, one with a path of more than `1000` characters or one that cannot be read (a name is cut to `200` characters), a stretch outside `0.25` to `4`, a warped clip under more than `4000` steps of gliding tempo, one of more than `20000` warp markers, the clips past `500000` of these (markers and tempo steps) in one import, a tempo curve outside `20` to `300` bpm or of more than `1000` points, a meter change off the bar line, the markers after the first `1000`.
- `skipped` gives each name once, the first `500` in the order they were met, then one line "and N more".
- `dry_run` does not read the audio: a file that cannot be read, a clip longer than its audio, and the `4 GB` limit are told only by the import, and it counts the tempo steps under a warped clip up to its last marker, not to the audio's end, so near the limit of `500000` the import may leave out other clips.
- A clip longer than its audio is cut to it and said.
- The DAWproject reader's tracks and notes, and one warped clip, were tried on files of another DAW ([LIMITS.md](LIMITS.md)); its stretches, automation by id and tempo changes, and the `.rpp` reader, only on files built in the format's shape.
- The window's `LIB` menu has the same import ("Import DAWproject session..."). Tests `[117]`, `[120]`, `[143]` to `[146]`.

## Plugins

### Hosting and safety

- Scans system VST3, macOS Audio Units, **PLUGINS > Look in a folder...**, `OLYMPUS_PLUGIN_PATH` and `--plugins`.
- The scan is cached in `plugins.xml` (`scanSuiteOnly` narrows it to `suiteNames()`).
- `plugin-scan.pedal`, `monitor-load.pedal` and `project-load.pedal` skip crashing plugins.
- `Name (Maker)` disambiguates, and VST3 wins over AU.

### Sounds I have

- **PLUGINS > Sounds I have** lists every plugin that is not the suite's; a tick marks one that is described.
- Its dialog takes the models, kits or libraries you have and do not have (commas between them), whether the first list is all you have, and whether the plugin is licensed.
- It is for an agent: the MCP server reads it, says it with every plugin, and refuses a preset that needs a sound you do not have ([MCP.md](MCP.md#what-the-user-has-of-a-plugin)). It is a list you keep, not a detector.
- Test: window check [84].

### Unlicensed plugins

- A plugin that is installed but not licensed still loads, so it cannot be told from a working one.
- Mark it in **PLUGINS > Sounds I have** ("Not licensed"), or with the server's `set_library` (`licensed`). It is kept in `settings.xml` as `<Unlicensed plugin="Pro-R 2"/>` (exact catalog name, case-insensitive).
- `describe` then gives every slot of it (track chain, instrument, master, monitor) `licensed: false`, `usable: false` and a `licence_warning`; a licensed plugin has `licensed: true`.
- It is a list you keep, not a detector. Test: `Settings` round trip in `Tests.cpp`.
