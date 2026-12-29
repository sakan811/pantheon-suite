# To do

The one list of what is left, for people and agents: a gap, a fault or a check that nobody has made is written here and nowhere else. `scripts/todo.py` adds, ticks and lists the items (its header says how, and what each kind means), and `scripts/facts.sh repo` refuses a to-do in any other file and a branch that changes code but no item. What a module does not do by choice is no to-do: it stands under Limits in its README, and Olympus' in [LIMITS.md](../apps/olympus/docs/LIMITS.md).

The checks open no native dialog, menu or audio device, so what needs one is a `hand` item. An item is ticked by whoever saw it proved, or by `scripts/todo.py prove` when the proof it names passes.

## aether

- [x] **b45e** check: Build and install the AU and run it through `auval` (skill `install-and-validate`), then correct the module's README. Done: auval -v aufx Aeha Aeth on a Mac (arm64), the AU built at 7732ea1 and installed: AU VALIDATION SUCCEEDED; the README says so
- [ ] **bd92** hand: Listen to it on real music: no listening test has been done.

## echo

- [x] **d018** check: Build and install the AU and run it through `auval` (skill `install-and-validate`), then correct the module's README. Done: auval -v aufx Ecrp Echo on a Mac (arm64), the AU built at 7732ea1 and installed: AU VALIDATION SUCCEEDED; the README says so
- [ ] **f0b5** hand: Listen to it on real music: no listening test has been done.

## harmonia

- [ ] **4cc1** hand: Listen to it on a real voice: the tests use a synthetic one (`tune_wav` and `pitch_track` are the tools for it).

## hephaestus

- [ ] **b992** hand: In a DAW: delete a saved preset's file and open the session: the box says "(file gone)", and a 40-character name still shows it.

## selene

- [ ] **1ef6** hand: Listen to the strings: they are checked by measurement only.

## themis

- [ ] **09a5** check: Run the built VST3 and AU through `pluginval`, then correct the Limits in its README.
- [ ] **287d** hand: Try it on real-world masters: its README says the verdicts are not verified on them.

## olympus

- [x] **9777** hand: Open the app as built by `scripts/build.sh olympus app`: it was last built on a Mac at `03ae0c2`. Done: the user opened the app built at 9aea7da on a Mac, and it opens normally
- [ ] **df39** hand: Listen: play clips, the metronome, dithered exports and a stretched clip of real music, and the monitor chain, and read the loudness meter beside them.
- [x] **6079** hand: Listen to the loop's wrap: a loop cut through a sustained sound has no click, and a tightly trimmed drum loop keeps its attack. Done: the user looped sections 2a (through a chord) and 2b (tight drums) of the mock project on a Mac by ear: fine
- [x] **0b8a** check: Listen to a compressor keyed from another track, with a late plugin on either one, live, rendered and frozen. Proof: `olympus-ducking` Done: `olympus-ducking` passes at 582b29e with uncommitted changes (darwin): the chord late: 22 dB down at the kick, frozen equal to 222 dB; the key late: 22 dB down at the kick, frozen equal to 222 dB; begins 1 to 1 ms after the kick, and alike with either one late to 222 dB; in real time 202.7 ms late and equal to the render to 234 dB. The user listened to it live and frozen (sections 3a and 3b of the mock project): fine
- [x] **1db0** hand: Listen to a late plugin (a linear-phase equaliser, say) at half wet, on a track and on the master: no comb filter and no echo. Done: the user compared sections 4a and 4b of the mock project and switched the late plugin on the master, on a Mac by ear: fine
- [ ] **8c0f** hand: Record from a real interface and from a MIDI keyboard (the first use shows the microphone prompt): the take lands in place, minus the latency. Punch, loop recording, comping and input monitoring too.
- [ ] **9636** hand: While recording, change or stop the device, and stall the disk: about six seconds are buffered, then the lost samples are counted and shown.
- [x] **a7b0** hand: Put a third-party plugin on a track and a correction plugin in the monitor chain: open, edit, save, reopen. Done: the user followed section 7 of the mock project on a Mac (third-party EQ on a track, correction plugin in the monitor chain, save, reopen): fine
- [ ] **2d6e** hand: With a real audio device, switch parallel tracks on and off, and change the device, while playing: no dropout after the switch, no freeze (the worker threads join the device's workgroup on macOS only). Measure whether it is faster.
- [ ] **459a** hand: **PLUGINS > Sounds I have**, with a real instrument that is only partly owned: the dialog fits its text, and the server refuses a preset of a missing sound (what names the plugin gives its presets decides that).
- [ ] **97aa** hand: Save over another project's file, chosen in the system's own dialog: it asks first. (A name typed without its extension, and a file the server changed, are checked by `OlympusUiCheck` 68 and 37.)
- [x] **6cd1** check: Render stems into a folder that holds audio the project uses: refused, and nothing is written. Proof: `olympus tests=exportChecks` Done: `olympus tests=exportChecks` passes at 582b29e with uncommitted changes (darwin): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)
- [x] **dc2d** check: Use a plugin's Wet / Dry menu, and "New group..." in a track's menu: one UNDO takes each back. Proof: `olympus ui=42 ui=59` Done: `olympus ui=42 ui=59` passes at 582b29e with uncommitted changes (darwin): OlympusUiCheck PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusUiCheck.log)
- [x] **f348** hand: Duplicate a track while playing, with a third-party plugin on it: no dropout, and the copy's plugin has the same settings. Done: the user followed section 7 of the mock project on a Mac (duplicate a track with a third-party EQ while playing): fine
- [ ] **94e8** hand: Load a preset saved in an AU of the suite with the server's `load_preset` (the VST3 was run on Linux).
- [x] **3276** check: Restore a snapshot made at another sample rate while playing: playback stops, and the audio has the right pitch and length. Proof: `olympus ui=68` Done: `olympus ui=68` passes at 582b29e with uncommitted changes (darwin): OlympusUiCheck PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusUiCheck.log)
- [ ] **3a4a** hand: Use the window: drags, menus, other sizes, native dialogs, the autosave timer, and automation passes with a playing transport.
- [ ] **fbb1** check: Import a DAWproject file that another program wrote: the reader has been checked only against files the tests build.
- [x] **a4af** fix: Saving while the song plays overwrites what the server wrote to the project file and asks nothing: the check for a changed file waits while playing, and `MainComponent::saveTo` does not look. Proved by a check in section 37 of `OlympusUiCheck` that saves in that state, and saw the file overwritten. Proof: `olympus ui=37` Done: `olympus ui=37` passes at 582b29e with uncommitted changes (darwin): OlympusUiCheck PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusUiCheck.log). The same for a change during a slow open or recovery, found in the review
- [x] **e471** fix: A server save while the window asks whether to open an autosave is taken as read, so the next save overwrites it unasked: `offerRecovery` compares the two files before the question and `recoverFrom` reads the project's time after it. Read once before the question; proved by a check in section 37 of `OlympusUiCheck`. Proof: `olympus ui=37` Done: `olympus ui=37` passes at 85edbba with uncommitted changes (darwin): OlympusUiCheck PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusUiCheck.log)
- [x] **e533** fix: `OlympusTests` [77] wants a 10 ms timer to fire at least 10 times in 300 ms and got 3 to 6 on a Mac in Low Power Mode, with a build of `main` too: let the check hold whatever the system does to its timers, and pass there. Proof: `olympus tests=pumpedCreateChecks` Done: `olympus tests=pumpedCreateChecks` passes at 85edbba with uncommitted changes (darwin): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)

## orpheus

- [x] **dc49** hand: Open the app as built by `scripts/build.sh orpheus app`: it was last built on a Mac at `03ae0c2`. Done: the user opened the app built at 28fe13f on a Mac, and it opens normally
- [x] **96e5** check: Turn a note knob by drag, mouse wheel, double-click and typing: one UNDO for each, and a plain click adds none. Proof: `orpheus ui=3` Done: `orpheus ui=3` passes at 582b29e with uncommitted changes (darwin): OrpheusUiCheck PASSED (0 failures) (log: apps/orpheus/build-fast/logs/OrpheusUiCheck.log)
- [x] **4af2** check: Press UNDO on the keyboard in the middle of a drag of a note. Proof: `orpheus ui=3` Done: `orpheus ui=3` passes at 582b29e with uncommitted changes (darwin): OrpheusUiCheck PASSED (0 failures) (log: apps/orpheus/build-fast/logs/OrpheusUiCheck.log)
- [ ] **a40c** hand: Listen to TRANSITION and to large shifts on a real singer: both are checked by measurement only.

## suite

- [ ] **c8ba** check: Run `check_stems` and `check_midi` ([shared/mcp](../shared/mcp/CLAUDE.md)) on real songs: they were tuned on made sounds only, so how often they are wrong is not known. Move the limits in `StemCheck.h` and `MidiCheck.h` with a test for each case.
- [ ] **6009** later: When one of its four copies changes, move the loudness filter (BS.1770 K-weighting) to `shared/dsp`: `StemCheck.h`, Olympus' `Analyze/Helpers.h`, Hermes' `DSP/Loudness.h` and Themis' `core/include/themis/Loudness.h`.
- [ ] **8309** later: When Iris' or Themis' spectrum history changes, move it to `ui::Spectrogram` and `pdsp::IssueFinder`, which Atlas alone uses: Iris keeps its `ResonanceFinder`, Themis its spectrogram on its `BandGrid`.
- [ ] **19df** later: When a second plugin needs one of these, move it to `shared/dsp`: Themis' band grid, target curves and `TonalAnalyzer`, Harmonia's real-time pitch tracking, Orpheus' offline one.
- [ ] **538f** hand: In a DAW, AU and VST3: undo a preset, an A/B switch and a pasted reference (Apollo, Iris), one step each.
- [ ] **b85a** hand: In a DAW, AU and VST3: save, close and open a session with a reference in Apollo, Iris and Hermes, with the editor open and closed.
- [ ] **1197** hand: In a DAW, AU and VST3: change the session's sample rate with a reference loaded in Hermes and Themis, and again with its file moved away.
- [ ] **aaa7** hand: In a DAW, AU and VST3: save, rename and delete a preset of your own in the PRESET box of Harmonia and Themis.
- [x] **932a** check: Run `scripts/build.sh` for every module on a Mac: all their tests last ran there at `03ae0c2` (Olympus' since). Proof: `suite check` Done: `suite check` passes at 582b29e with uncommitted changes (darwin): == themis: ok in 45s

## repo

- [ ] **e2a3** hand: Decide whether the VST3 and Audio Unit SDK code that JUCE uses for hosting can be used this way under this repository's licence, then say so in [NOTICE.md](../NOTICE.md).
- [x] **c2e5** fix: `scripts/hooks/guard.py` takes a branch switch in a command as done even when it fails, so `git switch -c <a branch that exists>; git commit` is let through on main. Proved by a case in `scripts/hooks/test.sh`. Done: scripts/hooks/test.sh: 9 cases of a switch that may fail were let through before and are refused now, and the usual safe forms still pass
- [x] **69df** work: An item can name its proof, and `scripts/todo.py prove` runs it and ticks the item only when it passes: seen in `scripts/test_todo.py`, and by proving the open items a program can. Done: scripts/test_todo.py passes, and `prove` ticked 0b8a, 3276, dc2d, 6cd1, 96e5, 4af2, 932a and a4af
