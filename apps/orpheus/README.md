# Orpheus Pitch Editor

An offline pitch editor for solo vocals with Viterbi pitch tracking, piano-roll note editing, and transparent PSOLA resynthesis.

**Format:** Standalone app (macOS · Linux CI; offline 24-bit WAV export) + `OrpheusMcp` stdio server

![Orpheus Showcase](docs/showcase.gif)

*Headless render of the pitch roll, sung/corrected pitch traces, scale panel, and per-note PSOLA controls.*

## Theme

**Name origin:** *Orpheus* is the mythic singer whose voice moved stones and rivers; *Pitch Editor* is the offline, note-by-note vocal workspace where each sung note is inspected and moved onto pitch. (CMake targets and namespaces use the short name `Orpheus`. It is an app, not a plugin: it lives in `apps/`, not `plugins/`.)

### Core philosophy

- **Precision you can read.** Every pitch is a number you can see and type: the name of the note and its distance in cents ("A3 +12ct") on every blob, under the pointer, and while you drag. The notes that are out of tune say so by their colour, so you see what is wrong before you hear it. The pitch that comes out is, by construction, the pitch that was planned (see [Signal flow](#signal-flow)), and the tests measure it.
- **Easy by default.** The first thing it does with a recording is find the notes and guess the key. One button (**Correct all**) is a complete first pass; **Amount** says how far. Everything after that is a drag, a double-click or a number.
- **Your voice stays your voice.** Grains of the original are re-spaced, not resampled, so the vowel colour stays where it was, and consonants and breaths are never touched. A note you did not edit is **bit-for-bit the original**, so editing one word cannot harm the rest of the take.
- **Non-destructive.** The audio is never changed; an edit is a list of numbers per note. Undo keeps the last 200 steps, a project file keeps the edit, and **ORIGINAL** plays the untouched recording at the same position at any moment.
- **One voice at a time.** It is built for a clean solo vocal (or any monophonic line: a bass, a horn) and says so. Chords and backing-vocal stacks are not what it is for.

## See it

| View | Preview | What to look at |
|---|---|---|
| **Detected Notes** | ![Orpheus Pitch Editor](docs/screenshot.png) | Nine C-major notes colour-coded by cent offset, `5 ms` pink pitch line, vibrato, and note knobs. |
| **After Correct All** | ![After Correct all](docs/corrected.png) | Mauve snapped notes, dashed original ghosts, `50%` / `−23 ct` selected note, unsaved foot strip. |

### UI colour legend

See [root UI colour legend](../../README.md#ui-colour-legend-hardwareh) for shared `Hardware.h` hex codes.

| Swatch | Hex | UI Element | Meaning |
|---|---|---|---|
| 🟣 | `#7D4A86` | Corrected note blobs & pitch trace | Snapped/edited notes and resulting target pitch curve (`colours::accent`) |
| 🩷 | `#B0366E` | Sung pitch trace (`5 ms`), numeric LCDs, lit switches | Detected input pitch contour, readouts, and active controls (`colours::highlight`) |
| 🟢 | `#3B7546` | In-tune note blobs | Within `8 cents` of the chosen scale (`colours::good`) |
| 🟠 | `#A3540C` | Slightly off-pitch blobs & foot warning strip | `8–25 cents` from scale; orange notes for `ORIGINAL`, unsaved edits, or `> 5 st` shifts (`colours::warn`) |
| 🔴 | `#BB2A25` | Out-of-tune blobs & `OUT PEAK` overload | `> 25 cents` from scale; `OUT PEAK` red when output exceeds `0 dB` (`colours::bad`) |

## Try it

See [Quick launch](../../README.md#quick-launch) to build and run Orpheus (optionally passing a `.orpheus` project or `.wav` audio file).

| Workflow | Action / Setting | What you see / hear / measure |
|---|---|---|
| **First pass** | Open audio (`~1 s/min` analysis), click **Detect key** (+ **Detect A4**), click **Correct all** | Pulls every note toward scale by **Amount** (live until hand edit/key change); `Tab` flips `ORIGINAL` seamlessly. |
| **Fine-tune notes** | Drag blob (`Shift` `< 1 ct/px`, `Alt` toggles `SNAP`), or type `-23` / `+2st` in `Shift`; tweak `Drift`, `Vibrato` (`0–200%`), `Transition` (`40 ms`) | Rebuilds only touched stretches (`4 ms` crossfade, loudness matched); unedited notes stay bit-for-bit original. |
| **Fix cuts / octave jumps** | Pick **Voice** (`wide 65–1100`, `low 65–400`, `mid 100–700`, `high 200–1100 Hz`) + **Re-analyse**, or `S` (Split) / `M` (Merge) | Narrow range blocks octave jumps; notes `< 100 ms` show an info hint in the foot strip. |
| **Add a note the detector missed** | Double-click the gap (or right-click → *Add the note missed here*, or `N` at the playhead) | The tracker looks again there with laxer limits; the note it finds is edited, saved and undone like any other, and taken away again with `Shift+Backspace` (or right-click → *Remove the note added by hand*). |
| **Copy, save & export** | `Cmd+C` / `Cmd+V` (relative shift + knobs), check `OUT PEAK`, `Cmd+S` (`.orpheus`), `Cmd+E` (**Export**) | `.orpheus` saves relative audio path + `4096`-sample fingerprint; Export writes atomic 24-bit WAV at source rate, never over the recording itself. |

> [!TIP]
> **Fast shortcuts:** `Tab` toggles `ORIGINAL` live; hold `Shift` for tenth-speed drag (`< 1 cent/px`) or `Alt` to invert `SNAP`; click any knob readout to type `-23`, `+2st`, or `150`.

> [!NOTE]
> **Bit-for-bit untouched audio:** PSOLA re-spaces grains rather than resampling so vowel formants stay intact (unless **Formant** is turned), and unedited notes/breaths/sibilants copy verbatim.

> [!IMPORTANT]
> **Solo monophonic sources only:** Built strictly for one voice (or monophonic bass/horn), never chords or backing stacks; `.orpheus` projects refuse audio with a mismatched fingerprint.

> [!WARNING]
> **Large shifts & unverified listening:** Shifts past `5–7` semitones colour timbre (clamped at `24 st`; resynthesis refuses `> 4` octaves); `TRANSITION` (`40 ms`) is a design recipe. Heard by one person on real voices: women moved `5` up, `7` and `12` down are fine, and so is a man moved `7` up or `5` down.

> [!CAUTION]
> **Watch `OUT PEAK` before exporting:** Positive `Gain` (up to `+12 dB`) or re-spaced PSOLA grains can exceed `0 dB` (red `OUT PEAK` + foot strip warning), clipping a 24-bit WAV export.

## For an agent (MCP)

`OrpheusMcp` is the same editor without a window, for an AI agent that cannot hear. It speaks MCP (JSON-RPC on stdin and stdout) and has `22` tools:

| Job | Tools | What the agent gets |
|---|---|---|
| **Read the take** | `describe_vocal` · `list_notes` · `get_pitch_curve` · `view_pitch` | The take in words and numbers; per note the pitch, cents off the scale, vibrato rate and depth, drift, scoop, fall, level; the pitch line in rows; the piano roll as a picture |
| **Tune it** | `set_key` · `correct_notes` · `set_notes` · `reset_notes` · `split_note` · `merge_notes` · `add_missed_note` · `remove_added_notes` · `undo` · `redo` | The notes it changed, as they are now (`set_key`: the take read again; `remove_added_notes`, `undo` and `redo`: what was done) |
| **Check it** | `measure_output` | The corrected audio tracked again as if it were a new recording: how far each note is from its plan and from the scale, level change, peak |
| **Hold it to the facts** | `check_stems` · `check_claims` · `list_evidence` | Faults of a take or of the corrected audio (clipping, clicks, dropouts, hum); and whether what the agent is about to tell you is what was measured |
| **Files** | `open_audio` · `open_project` · `save_project` · `export_wav` | Projects the window opens too; the recording is never written over |

With `bpm`, `list_notes` also gives beats and MIDI numbers as `add_notes` of [Olympus' server](../olympus/docs/MCP.md) takes them, so a sung line can become a part.

```bash
scripts/build.sh orpheus OrpheusMcp
claude mcp add orpheus -- "$PWD/apps/orpheus/build/OrpheusMcp_artefacts/Release/OrpheusMcp"
```

It measures and does not judge: whether a tuned voice still sounds like the singer is for your ears.

## Reference

### Controls & shortcuts

| Panel / Mode | Controls | Purpose / Range |
|---|---|---|
| **Scale & Global** | `Key` (12) · `Scale` (major/minor/harmonic/melodic/modes/pentatonics/blues/Chromatic) · `Detect key` · `Tuning A4` / `Detect A4` · `Amount` · `Correct all` · `Glide` · `Voice` / `Re-analyse` | Scale grid (`Scales.h`), weighted key detection, A4 reference check (`kTuningStrengthNeeded`), global correction, note-to-note slide, tracker pitch band. |
| **Selected Note** | `Correct` (`0–100%`) · `Shift` (`±12 st` knob, `±24 st` drag/keys) · `Drift` · `Vibrato` (`0–200%`) · `Formant` · `Gain` (`≤ +12 dB`) · `Transition` (`0–100%`, `40 ms` blend each side of the onset) | Per-note edits (`NoteModel.h`); `mixed` displays when multi-selected notes differ; `Copy / Paste`, `Select` (`> 5/10/15/25/50 ct`), `Sel (Z)`. |
| **Transport & File** | `Play` (`Space`) · `Loop` (`L`) · `ORIGINAL` (`Tab`) · `Navigator` (`-`, `+`, `FIT`) · `Piano keys` · `Open` (last `8` in `recent.txt`) · `Save` / `Save as` · `Export` · `OUT PEAK` · `GUIDE` | Gapless playback, audition tones, `200`-step undo, star dirty title (`Session::dirty()`), atomic 24-bit WAV export. A project whose audio has moved asks where it is now (the same recording only) and is then unsaved until **Save** stores the new place. |

- **Keys & mouse:** `Left`/`Right` step notes; `Up`/`Down` move `1 st` (`Shift` `10 ct`, `Alt` `1 ct`); `Enter` snap; `Backspace` reset note; `Shift+Backspace` remove a note you added; `S`/`M` split/merge; `N` add a missed note at the playhead; `F`/`Z` fit/zoom selection; `Cmd+A/Z/Shift+Z/O/S/Shift+S/E/C/V`; Wheel scrolls time (`Shift` pitch, `Cmd/Ctrl` zoom time, `Alt` zoom pitch).

### Signal flow

```
Audio (16 kHz YIN + full-file Viterbi + full-rate refine, PitchAnalysis.h)
  └─► [Double 125 ms smooth + exact DP piecewise-constant cut, Segmenter.h]
        └─► [Plan per 5 ms frame: centre + drift + vibrato + Glide + 40 ms Transition, Plan.h]
              └─► [PSOLA only on active stretches + matchLoudness + applyGain; untouched = bit-exact copy, Psola.h]
```

### Measured

Measured by `Tests/Tests.cpp` and `OrpheusUiCheck` (`Tests/UiCheck.cpp`, `Tests/Window/`) on a synthetic two-formant harmonic singer:

| Test case | Measured result |
|---|---|
| Steady tones (`41–81 MIDI`, `44.1 / 48 / 96 kHz`) | `100%` voiced; worst error **`0.01 cent`** |
| Vibrato (`±60 ct` @ `5.8 Hz`) · Breath noise (`−12 dB`) · White noise/silence | **`1.2 ct` rms** (0 octave errors) · `100%` voiced (`≤ 8 ct`) · `0%` voiced |
| Slides of `100` semitones a second · `100 ms` of hiss between two notes, `20` times · the same gap over mains hum (`50` and `60 Hz`, `15` and `21 dB` under the voice), `48` times | `100%` have a pitch (`≤ 21 ct` off) and move with their notes · `0%` voiced · `0%` voiced |
| Phrase (vibrato, drift, glide, short note) · `±100 ct` vibrato | All found; centres `≤ 0.7 ct`; legato `≤ 15 ms`; `±100 ct` stays 1 note |
| Shifts `−7` to `+7 st` · 5 notes (`12–41 ct`) snapped to C major | **`1.1 ct` rms** (`3.7 ct` worst) · snapped within **`0.12 cent`** |
| Level (`≤ 5 st`) · Vowel centroid (`+4 st`) · Formant (`+4 st`) | **`≤ 0.05 dB`** · **`0.1%`** shift (vs `26%` resampling) · centroid `+15%`, pitch **`0.00 ct`** |
| Vibrato `0% / 200%` · Drift `100%` · Bit-exactness · Undo · 24-bit WAV | Range `88 → 19 / 156 ct`; wander `19 → 4 ct`; unedited/partial = bit-exact; WAV `≤ 1e-6` |
| `TRANSITION` `0%` (`841` frames) · `60 ms` slide (`100%` vs `0%`) · Centres | `0%` bit-identical (test `10a`); `100%` start **`0.0000 ct`** (`0.0002 ct` worst) vs `52.4 ct`; centres **`0.0000 ct`** |
| Missed note added by hand (`54 dB` down · breath `3 dB` over the voice) | Found within `4` frames (`20 ms`) at both ends, pitch within `6 ct`; moved `+2 st` it is `< 1 ct` · `< 20 ct` off; `0` notes invented in `20` noise takes; the other notes keep their marks |
| MCP server (`OrpheusUiCheck` section `5`) | The `9`-note phrase read through the server: still notes `< 1 ct`, starts `< 40 ms`; vibrato of `5.6 Hz` / `42 ct` read as `5.6 Hz` / `41 ct` (`OrpheusTests` `[12]`); audio that does not follow the plan is reported |
| Speed (`20 s` audio) · Hand-tried macOS synth voices (`+3 / −4 st`) | Track `0.26 s`, marks `0.10 s`, full render `0.04 s` · Singing/cello `1–3 ct` median; speech `~3 ct` median |

### Limits

- **Monophonic only:** One note at a time; no chords, stacked backing vocals, or choruses.
- **Pitch and loudness, not time:** Notes cannot move or stretch in time; no per-note envelope beyond `Gain`.
- **Standalone app:** No DAW plugin or host integration — export a 24-bit WAV and import back.
- **Adding a missed note needs a pitch:** where the second look finds none (silence, plain breath, a voice `6 dB` or more under its own breath) nothing is added and the note panel says so; the note starts and ends where the pitch does, not where you point. A build from before this feature opens such a project without the added notes' sound, and loses them on **Save**.
- **Unvoiced audio & shift cap:** Sibilants/breaths copy untouched; shifts clamp to `±24 st` (`Shift` knob `±12 st`; resynthesis refuses `> 4` octaves); beyond `5–7 st` timbre changes.
- **Fast slides in older projects:** a project saved before slides had a pitch keeps its notes as they were cut, so its slides still stay unmoved until **Re-analyse**.
- **Loud hum:** mains hum less than about `15 dB` under the voice can be taken for the note itself; filter it out first. A slide whose mean level is more than `13 dB` under the quieter of the two notes beside it is left where it was sung.
- **TRANSITION (`40 ms`) is a design recipe:** Smoothstep acts on the first `40 ms` of a note (reaching target at `35 ms`) and, where the voice does not stop, on the `40 ms` before it. When it acted only after the start, the correction jumped by up to `40 ct` in `5 ms` between joined notes of three real voices, every note pulled to its key, and `1` sounded worse than `0` on two of them; now it is at most `13 ct` there (larger corrections step more). Heard again by one person, `1` is now fine on all three. A note under `100 ms` may fall short of its target, by `3 ct` at `80 ms` and more below.
- **Segmentation & macOS listening:** Notes `< 100 ms` or phrase fall-offs can merge into neighbours (`S` splits); CI runs on Linux ([orpheus.yml](../../.github/workflows/orpheus.yml)) and real-singer audio has not been blind-tested.

## Build & develop

See [root Build & develop](../../README.md#build--develop) for shared prerequisites and image-generation rules, [Quick launch](../../README.md#quick-launch) to run the app, and [CLAUDE.md](CLAUDE.md) for invariants.

```bash
scripts/build.sh orpheus                  # OrpheusTests and OrpheusUiCheck
scripts/build.sh orpheus snap             # docs/screenshot.png and docs/corrected.png
scripts/showcase.sh orpheus               # regenerate docs/showcase.gif
scripts/build.sh orpheus app              # Orpheus.app
scripts/build.sh orpheus OrpheusMcp       # the MCP server
```

Plain CMake (from `apps/orpheus`):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target Orpheus -j 10 && open build/Orpheus_artefacts/Release/Orpheus.app
cmake --build build --target OrpheusTests -j 10 && ./build/OrpheusTests_artefacts/Release/OrpheusTests
cmake --build build --target OrpheusUiCheck -j 10 && ./build/OrpheusUiCheck_artefacts/Release/OrpheusUiCheck
cmake --build build --target OrpheusSnapshot -j 10
./build/OrpheusSnapshot_artefacts/Release/OrpheusSnapshot docs/screenshot.png select=3
./build/OrpheusSnapshot_artefacts/Release/OrpheusSnapshot docs/corrected.png corrected select=6
```

## Licence

AGPL-3.0-or-later, source only — see [root Licence](../../README.md#licence) and [NOTICE](../../NOTICE.md).
