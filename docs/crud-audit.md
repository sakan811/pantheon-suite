# CRUD audit: can every thing a user makes be created, seen, changed and deleted safely?

Done on `main` at `fda11f5` for all 14 plugins, both apps and `shared/ui`. It is a backlog: delete a line when it is fixed, and this file when it is empty.

By reading the code only: **nothing was built or run to reproduce these**, except two Themis items (marked). **V** = the cited code was opened a second time and shows the
fault; **R** = reported by one reader, not checked again. Line numbers are those of `fda11f5`.

## 1. Loses the user's work

| # | Where | What happens | |
|---|---|---|---|
| 1 | `apps/olympus/Source/Session.h:7849`, `:4010` | Rendering starts by deleting the target. A clip whose source is `mix.wav` (or `01-Name.wav`) in the chosen folder has its recording replaced by the render. Cancelling a second export also deletes the previous one. | V |
| 2 | `apps/orpheus/Source/UI/MainComponent.cpp:440`, `:405` | A project that is refused after analysis stays the save target: the next Save overwrites it with fresh, unedited notes, without asking. | V |
| 3 | `apps/olympus/Source/Session.h:5490` | Relinking the missing file of a time-stretched clip drops the stretch and cuts the clip to the raw file. It happens by itself when a project opens (`UI/MainComponent.cpp:2440`), with no undo; the next save makes it permanent. | V |
| 4 | `apps/olympus/Source/Mcp.h:1085` | `save_project` overwrites any existing project, or one the window changed since, without a word. "Song v1.2" is written as "Song v1.olympus". | V |
| 5 | `apps/olympus/Source/UI/MainComponent.cpp:1470` | Saving a snapshot under a used name (the dialog offers the same name each time) replaces it without asking. | V |
| 6 | `apps/olympus/Source/Snapshots.h:78` | Two snapshot names that differ only in characters a file name cannot hold ("mix 1/2", "mix 12") share one file. | V |
| 7 | `apps/olympus/Source/Mcp.h:2256`, `:2240` | After a Save As, `delete_snapshot` deletes from the new project's folder: the wrong file, or none. | V |
| 8 | `plugins/hephaestus/Source/UserPresets.h:84`, `:40` | "My bass" and "My_bass", or two names with the same first 40 characters, share one file: saving the second destroys the first. | V |
| 9 | `shared/ui/include/pantheon/ui/AbCompare.h:45` | UNDO of an A/B switch restores the values but not the active slot, so the next switch overwrites the other slot. Nine plugins. | V |
| 10 | `plugins/hermes/Source/PluginProcessor.cpp:88` | A session whose reference file exists but cannot be read keeps the previous reference, says nothing, and the next save drops the session's own path. | V |

## 2. Wrong sound or wrong data

| # | Where | What happens | |
|---|---|---|---|
| 11 | every plugin's `setStateInformation` with a parameter of ID version 2 or later: all but Hephaestus and Selene | JUCE leaves a parameter alone when the loaded session has no value for it. A session older than the parameter, loaded into an instance already in use, keeps the current value, not the default. Themis does this right for one parameter (`plugin/Source/PluginProcessor.cpp:273`), not for `truePeakCeiling`. | V |
| 12 | `apps/olympus/Source/Session.h:2259` | `add_plugin` at a position before an automated plugin leaves the automation on the old number: it drives the wrong plugin. Remove and move do remap. | V |
| 13 | `apps/olympus/Source/Session.h:2564`, `:2580` | Changing or removing a track's instrument leaves its automation, which then drives the next instrument. | V |
| 14 | `apps/olympus/Source/Session.h:4726` | A snapshot restored at another sample rate puts everything at the wrong time (positions are in samples and are not converted). | V |
| 15 | `apps/olympus/Source/Edit.h:1961` | Trimming a MIDI clip's left edge moves the notes but not the pedal and controllers. | V |
| 16 | `apps/olympus/Source/Session.h:2039` | Slowing the tempo silences the end of a MIDI clip: its length stays in samples, its notes are in beats. **Needs a decision**: keep the length in beats, or warn. | V |
| 17 | `apps/olympus/Source/Session.h:2426` | `copy_chain` drops each plugin's sidechain source, though it promises the same settings. | V |
| 18 | `apps/olympus/Source/Mcp.h:3346` | `trim_clip` with a start after the clip's present end puts the start in the wrong place and reports success. | V |
| 19 | `apps/olympus/Source/Edit.h:1702` | Dragging a clip gain point across another can delete the other. | V |
| 20 | `apps/olympus/Source/Edit.h:642` | A comp made from a muted take is silent. | V |
| 21 | `apps/olympus/Source/UI/Arrange.cpp:2927` | Dragging a beat-locked marker past another can start moving the other one. | V |
| 22 | `apps/olympus/Source/Mcp.h:532` | The window and the server overwrite each other's recent projects and template folder. | V (server side) |
| 23 | `apps/olympus/Source/Edit.h:4129` | `set_automation_mode` accepts a plugin slot that does not exist and saves a lane for it. | V |
| 24 | `apps/orpheus/Source/UI/PitchRoll.h:613` | Undo, split or a finished re-analysis during a drag leaves stale note numbers: the wrong note moves, or memory is written out of range. | V |
| 25 | `apps/orpheus/Source/UI/MainComponent.cpp:771` | Undoing an AMOUNT move restores the notes but not the knob. | V |
| 26 | `plugins/apollo/Source/UI/CurveView.h:25`, `plugins/iris/Source/UI/EqView.h:43` | The reference curve is read only when the display is made: a session loaded with the editor open leaves the old one (in Iris, MATCH EQ then uses it). | V |
| 27 | `plugins/apollo/Source/UI/CurveView.h:257` | Double-clicking a band off leaves LISTEN on it. | V |
| 28 | `plugins/themis/plugin/Source/PluginProcessor.cpp:36` | A restart by the host resets the meters but not the event log: TEXT reports old events. Partly reproduced on the core header. | V |
| 29 | `plugins/themis/core/include/themis/TargetCurve.h:174` | In a host with a comma-decimal C++ locale the custom curve is saved unreadable, and lost on reload. Reproduced on the core header. | V |
| 30 | `plugins/themis/plugin/Source/PluginProcessor.cpp:166` | A reference that cannot be read again after a sample-rate change fails silently; REF does nothing. | V |
| 31 | `plugins/atlas/Source/PluginProcessor.cpp:90`, `:115` | A program number out of range is stored and saved (the kit's `ui::Programs` checks it). | V |

## 3. Undo, and what is shown

| # | Where | What happens | |
|---|---|---|---|
| 32 | `shared/ui/include/pantheon/ui/Presets.h:65`, `:88` | UNDO after a preset keeps the preset's name in the box and in the session. Choosing the preset already shown does nothing, so it cannot be loaded again. | V |
| 33 | `shared/ui/include/pantheon/ui/Controls.h:151`, `:159` | A typed knob value has no undo step or host gesture of its own: UNDO takes it back together with the change before it. | V |
| 34 | `shared/ui/include/pantheon/ui/Scaled.h:57` | A window resized after a session loads into an open editor is not saved. Twelve plugins. | V |
| 35 | `shared/ui/include/pantheon/ui/ValueKnob.h:170` | A knob showing "mixed" ignores a typed value equal to the lowest one selected; so does its double-click reset (Orpheus). | V |
| 36 | `shared/ui/include/pantheon/ui/Undo.h:24` | A change made less than about half a second before UNDO or a preset can land in the wrong step. | R |
| 37 | `apps/orpheus/Source/UI/MainComponent.cpp:260` | A click on a knob that changes nothing adds an undo step and erases redo. | V |
| 38 | `apps/olympus/Source/UI/MainComponent.cpp:3495` | The window's Wet / Dry menu bypasses `Editor`: no undo step. | V |
| 39 | `apps/olympus/Source/UI/Arrange.cpp:4045` | "New group..." is two undo steps. | R |
| 40 | `apps/olympus/Source/UI/Arrange.cpp:1422` | Take lanes stay open, with no button to close them, when one take is left. | R |
| 41 | `apps/orpheus/Source/UI/PitchRoll.h:63` | Fit drops the selection but the note knobs stay lit. | V |
| 42 | `plugins/nemesis/Source/PluginEditor.cpp:234` | FIND sets FREQ without its own undo step (SET THRESH has one). | V |
| 43 | `plugins/iris/Source/UI/EqView.h:171`, `:1195`; `plugins/apollo/Source/UI/CurveView.h:79` | Setting, pasting or clearing a reference is not undoable. | V |
| 44 | `plugins/hephaestus/Source/PluginEditor.cpp:366` | When a user preset's file has gone, the box shows an unrelated factory preset. | V |

## 4. Missing operations

- **Olympus, server (`Mcp.h`):** MIDI clips cannot be created, moved, resized, renamed, muted or deleted; notes cannot be deleted; controllers cannot be emptied, or read past 500;
  automation points and lanes cannot be read or changed; markers cannot be moved or renamed; no instrument can be set; clips cannot be duplicated, nor a missing file relinked; scenes cannot be renamed. (R)
- **Olympus, window:** a second tempo or time-signature change cannot be added, edited or deleted (V: `UI/MainComponent.cpp:1602`); a MIDI clip cannot be renamed or muted; a clip's
  beat lock cannot be set; a newer autosave is offered only at start; recent projects cannot be cleared. (R)
- **Olympus, both:** tracks cannot be reordered; a renamed group loses its saved scene offsets; pasting or duplicating onto a frozen track makes a clip that is never heard. (R)
- **Orpheus:** a project whose audio has moved cannot be relinked; a note the detector missed cannot be added. (R)
- **Themis:** a loaded reference cannot be unloaded (up to about 140 MB); LEARN and Load replace the only custom curve without asking; SNAP is lost when the editor closes; curve files accept absurd widths. (R)
- **Hermes:** a reference cannot be cleared from the window (V). **Atlas:** the level histogram cannot be reset (R). **Castor:** the MIN hold restarts when the editor closes (R).
- **User presets** (save, rename, delete) exist only in Hephaestus, which has no rename. **Undo** is missing in Atlas, Dionysus and Themis; **A/B** also in Castor and Nemesis. No document says whether this is deliberate.

## 5. Missing tests

Automation after inserting a plugin or changing an instrument; removing one of several groups; relinking a stretched clip; the active slot after UNDO of an A/B switch; `uiScale` through
`ScaledEditor`; an old session loaded into a used instance; Iris' reference saved and loaded; Hephaestus preset name clashes; Harmonia's key, scale and notes, and Castor's Listen and Mix, in the state round trip.

`scripts/facts.sh suite` also never lists Themis as a user of a `shared/` header (it looks only in `Source` and `Tests`), so a rebuild list taken from it misses Themis.

## Checked and found in order

Olympus: every saved clip field is read back, removing a track renumbers sends, sidechains and scenes, and undo covers the session. Hera, Aegis, Selene, Hestia, Dionysus and Harmonia have
no fault of their own beyond the shared ones above. A loaded session does clear the undo history (JUCE's `replaceState` does it), which several readers doubted.
