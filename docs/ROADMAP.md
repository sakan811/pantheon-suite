# Roadmap: what to run on a Mac

The fixes of the CRUD audit ([crud-audit.md](crud-audit.md)) were built and tested on Linux only. This file owns the checks that need a Mac or a person at the window. Delete an item when it is done, and the file when none is left.

## 1. Builds and tests

Run from the last branch of the stack (it contains the ones before it). None of these commands installs a plugin.

```bash
for m in olympus orpheus themis hermes apollo iris hephaestus nemesis aegis atlas castor dionysus harmonia hera hestia selene; do
    scripts/build.sh "$m" check || { echo "FAILED: $m"; break; }
done
scripts/build.sh themis ThemisSmoke
scripts/build.sh olympus app && scripts/build.sh orpheus app
```

- [ ] Every module's `check` passes.
- [ ] `ThemisSmoke` passes.
- [ ] Olympus and Orpheus build as apps and open.

## 2. Themis' plugin formats: the `macos` job of `build.yml`

GitHub had no Mac free for this job on pull requests #99 and #101. On a Mac this **replaces the Themis in `~/Library/Audio/Plug-Ins`** (`THEMIS_INSTALL_AFTER_BUILD` is on there); the skill `install-and-validate` has the details.

```bash
scripts/build.sh themis vst3 au
killall -9 AudioComponentRegistrar; auval -v aufx Thms Thmi
```

- [ ] VST3 and AU build, and `auval` says `AU VALIDATION SUCCEEDED`.
- [ ] The job itself is green on GitHub. `macos` is a required check, so a run on your own Mac does not unblock #99: use "Re-run failed jobs" on its Checks tab. #101 is not checked on macOS until its job has run too.

## 3. By hand, in the window

The headless tests open no native dialog or menu, and use no audio device.

Olympus:
- [ ] Parallel tracks on, with a real audio device: switch it on and off, and change the device, while playing. No dropout after the switch, no freeze (the worker threads join the device's workgroup on macOS only).
- [ ] Save over another project's file, and over a file the server changed: each asks first.
- [ ] Render stems into a folder that holds audio the project uses: refused, and nothing is written.
- [ ] A plugin's Wet / Dry menu, and "New group..." in a track's menu: one UNDO takes each back.
- [ ] Restore a snapshot made at another sample rate while playing: playback stops, and the audio has the right pitch and length.

Orpheus:
- [ ] Turn a note knob by drag, mouse wheel, double-click and typing: one UNDO for each, and a plain click adds none.
- [ ] UNDO with the keyboard in the middle of a drag of a note.

Plugins, in a DAW (AU and VST3):
- [ ] Save, close and open a session with a reference in Apollo, Iris and Hermes, with the editor open and closed.
- [ ] Hermes and Themis: change the session's sample rate with a reference loaded, and again with its file moved away.
- [ ] Hephaestus: delete a saved preset's file, open the session: the box says "(file gone)", and a 40-character name still shows it.
- [ ] Undo of a preset, an A/B switch and a pasted reference (Apollo, Iris), one step each.
