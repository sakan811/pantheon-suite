# Roadmap: what to run on a Mac

The fixes of the CRUD audit (every finding is closed) were built and tested on Linux only. This file owns the checks that need a Mac or a person at the window. Delete an item when it is done, and the file when none is left.

Done on a Mac at `03ae0c2`: every module's tests, `ThemisSmoke`, and the builds of both apps; the `macos` job passed on #106.

## 1. By hand, in the window

The headless tests open no native dialog or menu, and use no audio device.

- [ ] Olympus and Orpheus open as built by `scripts/build.sh <name> app`.

Olympus:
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
