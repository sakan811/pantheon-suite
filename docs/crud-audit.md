# CRUD audit: can every thing a user makes be created, seen, changed and deleted safely?

For all 16 plugins, both apps and `shared/ui`: first done at `fda11f5` (findings 1 to 44), done again at `03ae0c2` (45 to 65) and at `1ba7146` (66 onwards). It is a backlog: delete a line when it is fixed (the numbers
stay), and this file when it is empty.

**P** = reproduced by a throwaway check; **V** = the cited code was opened and shows the fault, nothing was run; **R** = reported only. Line numbers are those of `1ba7146`.

The third pass read Echo and Aether, `shared/ui`'s preset, undo and A/B code, Olympus' piano roll, its take placement (`Record.h`) and its snapshots, and the parts of the editors of Aegis, Castor, Dionysus, Hera,
Nemesis, Hestia, Atlas, Harmonia and Selene that write settings. It did not read in full: Olympus' mixer, arrangement and six listening tools, and Orpheus' note display. No older finding has been fixed since the second pass.

## 1. Loses the user's work

1 to 10, 45 and 46 are fixed.

| # | Where | What happens | |
|---|---|---|---|
| 63 | `apps/orpheus/Source/UI/MainComponent.cpp` (`saveAs`, `chooseAndExport`) | A recording opened from outside while the Save As or Export file dialog is up is what gets written under the name chosen for the one before. The questions that come after the dialog are guarded (`forThisRecording`), the dialog itself is not. | V |
| 66 | `apps/olympus/Source/UI/PianoRoll.cpp:302` (`snapshotPtr`, `refresh`) | The open piano roll knows its clip by its number only. Deleting an earlier clip of the track (or an UNDO that adds or takes one away) moves the numbers, and the roll then shows, and edits, the next clip, with the old note selection still on. Reproduced: the roll open on clip Two, clip One deleted, Backspace in the roll removes the notes of clip Three. UNDO brings them back, if the change is noticed. | P |

## 2. Wrong sound or wrong data

12 to 31, 47 and 48 are fixed; 11 was wrong (see the last section).

| # | Where | What happens | |
|---|---|---|---|
| 49 | `plugins/themis/plugin/Source/PluginProcessor.cpp` (`setStateInformation`) | A session loaded into an open instance keeps the reference of the one before it, and a LEARN still running puts its curve into the new session. The reference itself is not saved, and no document says so. | V |
| 50 | `plugins/nemesis`, `plugins/hephaestus`, `plugins/iris`, `plugins/atlas` | A/B also switches the listening controls (LISTEN, DELTA, GAIN MATCH), which the other plugins leave alone (`keepsParameter`). | V |
| 51 | `shared/ui/include/pantheon/ui/Presets.h` (`applyPreset`), and Iris' and Atlas' own | A factory preset sets every parameter to its default first and to its value after, so the audio thread and recorded automation can catch the state between. Hephaestus' writes each once. | P |
| 52 | ten processors' `getStateInformation` (`programs.saveTo (apvts.state)`: Aegis, Aether, Apollo, Castor, Dionysus, Echo, Hera, Hermes, Hestia, Nemesis) | Saving writes into the live state tree, from whichever thread the host saves on; the other plugins write into a copy. | V |
| 61 | `apps/olympus/Source/Session.h` (`runChain`, `releasedNotes`) | An edit that ends a clip's note also ends a key held live at the same pitch on that track, and puts a live pedal or bend back to what the clips say. | V |
| 62 | `apps/olympus/Source/Session.h` (`releaseStoppedLocked`) | A clip dragged off a sounding note and back within one audio block, or an edit undone within it, strikes the note again. | V |
| 64 | `apps/olympus/Source/Edit.h` (`captureIfNeeded`, `record`) | Every edit, a fader step too, scans the MIDI clips twice under the session lock: 0.8 ms a scan with 30 tracks and 120,000 bend events (measured), next to 0.5 ms for the snapshot copy. With such a project and a very small block, a drag could make the callback miss blocks. | R |
| 67 | `apps/olympus/Source/Snapshots.h:120` (`deleteFileOf`), `Mcp.h:2397`, `UI/MainComponent.cpp:1560` | Deleting a snapshot that is on disk does not check that its file went: when the file cannot be deleted the answer is still "deleted", and the next call that reads the folder brings the snapshot back. | V |
| 68 | `plugins/aegis`, `plugins/hera`, `plugins/nemesis` (AUTO GAIN, AUTO SETUP, SET THRESH, FIND) | A preset, UNDO or the other A/B slot chosen while the plugin still listens does not end the listening, so its answer is written over the settings just loaded. Atlas ends its LEARN then (`undoButtons.onUse`, `BandView::stopMeasuring`). Nemesis refuses the answer only if the detection changed. The answer is an UNDO step of its own. | V |

## 3. Undo, and what is shown

32 to 44 and 53 are fixed.

| # | Where | What happens | |
|---|---|---|---|
| 54 | `apps/olympus/Source/UI/Arrange.cpp:3632`, `:3841` | Adding (`M`) or dragging a marker and most of the older clip and lane actions wait for the session lock during a render, so the window stands still until it ends; the newer ones refuse with a message (`refusedByRender`). | V |
| 65 | `shared/ui/include/pantheon/ui/UserPresets.h` (`forgetRename`) | An UNDO step holds a preset's name as text: after a rename (or a delete) and a new preset under the old name, UNDO of an older step can show the new one. The A/B slots follow the rename. | V |
| 69 | `plugins/selene/Source/PluginEditor.cpp:240`, `:520` | With one of the user's own presets loaded, the oscilloscope names the factory preset that was on before it, and the `<` and `>` buttons step from that one and never reach the user's presets. | V |
| 70 | `apps/olympus/Source/Snapshots.h:132` (`syncFromDisk`) | A project folder with more than 20 snapshots shows 20, and neither the list nor `list_snapshots` says that there are more. | V |

## 4. Missing operations

- **55. Orpheus:** a note added by hand (`Session.h:367`) can be taken away by UNDO only; Backspace and RESET just reset it, so after save and reopen it is there for good. (V)
- **56. Olympus, window:** a MIDI clip cannot be split, copied, cut or duplicated from its menu. "Split at playhead" says that no clip is there, and Duplicate leaves the MIDI clips of a mixed
  selection out without a word. `duplicate_clip` on the server takes both kinds. (V)
- **57. Olympus:** a track cannot be duplicated, in the window or on the server. (V)
- **58. Olympus, server:** `list_presets` and `load_preset` know the factory presets only, not those the user saved in a plugin of the suite; snap, metronome, track arm and input, and the monitor chain have no tool. (V)
- **59. User presets:** Harmonia and Themis have none, because they have no factory presets and no preset box. (V)
- **60. Duplicate band** is in Hephaestus, but not in Apollo or Iris. (V)
- **71. Olympus, piano roll:** notes can be copied, pasted, duplicated and deleted, but not cut (Cmd+X does nothing there), and the points of the controller lane can be neither selected nor copied: one at a time only. (V)

What the Olympus window lacks of its server's tools is in [its roadmap](../apps/olympus/docs/ROADMAP.md) (`### Window controls missing for shipped tools`).

## 5. Missing tests

`tonal_analyzer_cost_per_frame` in Themis' `make test` compares wall-clock time with a limit, so a busy machine can fail it (one run of nine had one failure, whose message was not kept: this check is the likely one, not a proven one).

## Checked and found in order

Saving, renaming and deleting a user preset, with its questions, its file gone and its folder not writable; undo of a reference in Apollo and Iris; Hermes' reference across sessions; the state
round trip of every plugin. Olympus: every saved clip field is read back, removing a track renumbers sends, sidechains and scenes, and undo covers the session. A loaded session does clear the
undo history (JUCE's `replaceState` does it). A session that lacks a parameter opens with its default, also in an instance already in use: 11 said otherwise.
