# Status: what is not yet in line

The only place that says what is left for the suite (Olympus' own gaps: [NOT_DONE.md](../apps/olympus/docs/NOT_DONE.md)). Delete an item when it is done.

- **CI is Linux only, by choice.** It runs every module's checks and builds each plugin's VST3, both apps and their MCP server programs ([checks](../.github/actions/checks/action.yml); Themis has [build.yml](../.github/workflows/build.yml)). A fault that only macOS or the AU shows is found by hand: `scripts/build.sh <name> au app`, then `auval`. Last done for Atlas, Hestia, Aegis, Apollo, Hera, Castor, Nemesis, Dionysus and Hermes on 2026-11-13 (`auval -v` passes). Echo and Aether have never been built as an AU or listened to.
- **Iris and Themis have their own spectrum history.** Atlas alone uses `ui::Spectrogram` and `pdsp::IssueFinder`; Iris keeps its `ResonanceFinder`, Themis its spectrogram on its `BandGrid`. Move them when either needs a change there.
- **Shared DSP is extracted when a second plugin needs the same code**, not before: Themis' band grid, target curves and `TonalAnalyzer`, Harmonia's real-time pitch tracking and Orpheus' offline one have one user each.

## By hand, on a Mac

The checks open no native dialog, menu or audio device. Both apps and every module's tests last built on a Mac at `03ae0c2`.

- [ ] Olympus and Orpheus open as built by `scripts/build.sh <name> app`.

Olympus:
- [ ] Listen: play clips, the loop's wrap, the metronome, a stretched clip and an export, and read the loudness meter beside them.
- [ ] Record from a real interface and from a MIDI keyboard (the first use shows the microphone prompt): the take lands in place.
- [ ] A third-party plugin on a track and a correction plugin in the monitor chain: open, edit, save, reopen.
- [ ] Parallel tracks on, with a real audio device: switch it on and off, and change the device, while playing. No dropout after the switch, no freeze (the worker threads join the device's workgroup on macOS only).
- [ ] Save over another project's file, and over a file the server changed: each asks first.
- [ ] Render stems into a folder that holds audio the project uses: refused, and nothing is written.
- [ ] A plugin's Wet / Dry menu, and "New group..." in a track's menu: one UNDO takes each back.
- [ ] Duplicate track while playing, on a track with a third-party plugin: no dropout, and the copy's plugin has the same settings.
- [ ] A preset saved in an AU of the suite is loaded by the server's `load_preset` (the VST3 was run on Linux).
- [ ] Restore a snapshot made at another sample rate while playing: playback stops, and the audio has the right pitch and length.

Orpheus:
- [ ] Turn a note knob by drag, mouse wheel, double-click and typing: one UNDO for each, and a plain click adds none.
- [ ] UNDO with the keyboard in the middle of a drag of a note.

Plugins, in a DAW (AU and VST3):
- [ ] Harmonia and Themis: save, rename and delete a preset of your own in the new PRESET box.
- [ ] Save, close and open a session with a reference in Apollo, Iris and Hermes, with the editor open and closed.
- [ ] Hermes and Themis: change the session's sample rate with a reference loaded, and again with its file moved away.
- [ ] Hephaestus: delete a saved preset's file, open the session: the box says "(file gone)", and a 40-character name still shows it.
- [ ] Undo of a preset, an A/B switch and a pasted reference (Apollo, Iris), one step each.
