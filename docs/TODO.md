# To do

The one list of what is left, for people and agents: a gap, a fault or a check that nobody has made is written here and nowhere else. `scripts/todo.py` adds, ticks and lists the items (its header says how, and what each kind means), and `scripts/facts.sh repo` refuses a to-do in any other file and a branch that changes code but no item. What a module does not do by choice is no to-do: it stands under Limits in its README, and Olympus' in [LIMITS.md](../apps/olympus/docs/LIMITS.md).

The checks open no native dialog, menu or audio device, so what needs one is a `hand` item. An item is ticked by whoever saw it proved, or by `scripts/todo.py prove` when the proof it names passes.

## aether

- [ ] **bd92** hand: Listen to it on real music: no listening test has been done.

## echo

- [ ] **f0b5** hand: Listen to it on real music: no listening test has been done.

## harmonia

- [ ] **4cc1** hand: Listen to it on a real voice: the tests use a synthetic one (`tune_wav` and `pitch_track` are the tools for it).

## hephaestus

- [x] **b992** check: In a DAW: delete a saved preset's file and open the session: the box says "(file gone)", and a 40-character name still shows it. Proof: `suite-daw` Done: `suite-daw` passes at 54a4f7c with uncommitted changes (darwin): Apollo, Iris, Hermes, Themis, Harmonia, Hephaestus, each as AU and VST3: 150 checks passed, 0 wrong

## hermes

- [x] **3a5d** fix: A reference whose file was moved away is called "not an audio file this plug-in can read" after a change of the sample rate: it says "file not found", as on opening a session. Proved by a check in `HermesUiCheck` and by `suite-daw`. Proof: `suite-daw` Done: `suite-daw` passes at 54a4f7c with uncommitted changes (darwin): Apollo, Iris, Hermes, Themis, Harmonia, Hephaestus, each as AU and VST3: 150 checks passed, 0 wrong

## selene

- [ ] **1ef6** hand: Listen to the strings: they are checked by measurement only.

## themis

- [x] **09a5** check: Run the built VST3 and AU through `pluginval`, then correct the Limits in its README. Done: pluginval 1.0.4 on a Mac: the VST3 built from this source and the installed AU (of 26 December; only its MCP server has changed in the source since) pass at strictness 5 and at 10; the README's Limits are corrected
- [ ] **287d** hand: Try it on real-world masters: its README says the verdicts are not verified on them.

## olympus

- [ ] **df39** hand: Listen: play clips, the metronome, dithered exports and a stretched clip of real music, and the monitor chain, and read the loudness meter beside them.
- [ ] **8c0f** hand: Record from a real interface and from a MIDI keyboard (the first use shows the microphone prompt): the take lands in place, minus the latency. Punch, loop recording, comping and input monitoring too.
- [x] **9636** check: While recording, change or stop the device, and stall the disk: about six seconds are buffered, then the lost samples are counted and shown. Proof: `olympus ui=12 ui=31` Done: `olympus ui=12 ui=31` passes at 54a4f7c with uncommitted changes (darwin): OlympusUiCheck PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusUiCheck.log)
- [x] **2d6e** check: With a real audio device, switch parallel tracks on and off, and change the device, while playing: no dropout after the switch, no freeze (the worker threads join the device's workgroup on macOS only). Measure whether it is faster. Proof: `olympus-device` Done: `olympus-device` passes at 54a4f7c with uncommitted changes (darwin): no break on EDIFIER M60 and EK251Q P6: a block of 512 takes 1.37 ms with parallel tracks and 4.54 ms without (3.3 times as fast)
- [ ] **459a** hand: **PLUGINS > Sounds I have**, with a real instrument that is only partly owned: the dialog fits its text, and the server refuses a preset of a missing sound (what names the plugin gives its presets decides that).
- [ ] **97aa** hand: Save over another project's file, chosen in the system's own dialog: it asks first. (A name typed without its extension, and a file the server changed, are checked by `OlympusUiCheck` 68 and 37.)
- [x] **94e8** check: Load a preset saved in an AU of the suite with the server's `load_preset` (the VST3 was run on Linux). Proof: `olympus-au-preset` Done: `olympus-au-preset` passes at 54a4f7c with uncommitted changes (darwin): a preset saved in the AU's window and loaded by the server into the AU sets what choosing it in the window sets; settings moved: Apollo Curve 56 of 60, Harmonia Pitch 7 of 24, Hephaestus Forge 56 of 69, Themis Verdict 6 of 7
- [ ] **3a4a** hand: Use the window: drags, menus, other sizes, native dialogs, the autosave timer, and automation passes with a playing transport.
- [x] **fbb1** check: Import a DAWproject file that another program wrote: the reader has been checked only against files the tests build. Done: three songs another DAW wrote, imported and compared with an own reading of their XML: 16 of 16 note tracks and 4265 of 4265 notes equal in place, length, key and velocity. What it found is 6040 (fixed) and 8e95
- [x] **f477** fix: A click now and then while a song plays: the automation writer takes the session's lock on every tick of the window, with nothing to write, and the audio callback misses the block it comes in on. It looks without the lock first. Proved by a check in `automationModeChecks`, and heard on two real devices by `olympus-device`. Proof: `olympus-device` Done: `olympus-device` passes at 54a4f7c with uncommitted changes (darwin): no break on EDIFIER M60 and EK251Q P6: a block of 512 takes 1.37 ms with parallel tracks and 4.54 ms without (3.3 times as fast)
- [x] **6040** fix: Import a DAWproject with tempo changes, meter changes or a looped or shifted note clip: they are left out and `skipped` does not say so (seen in files another DAW wrote). Proved by a check in `importSessionChecks`. Proof: `olympus tests=importSessionChecks` Done: `olympus tests=importSessionChecks` passes at 54a4f7c with uncommitted changes (darwin): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)
- [x] **8e95** work: Bring over from a DAWproject what other DAWs write in their own shape, today only named in `skipped`: audio clips inside a clip with warp markers (`Clip > Clips > Clip > Warps > Audio`), volume and pan automation that points at the fader by its id (`RealPoint`), and tempo and meter changes; and make no empty track of the master. Done: `olympus tests=importSession`: warped clips, automation by id, tempo and meter changes and no track of the master, on files built in the format's shape, each check seen to fail first; the whole check passes
- [x] **8da2** fix: The engine report (`updateEngineReport`) holds the session's lock once a second while a song plays, to copy the callback's figures and name the slowest track: rarely, the audio callback finds it taken and misses a block. Let the callback hand the figures over instead. The device proof does not see it: the probe keeps no log. Done: `olympus ui=68` and `olympus tests=engineFigures`: with the lock held by another thread the first, one-second and stop reports are written at their tick (all failed on the old code), and the figures equal the locked ones; both check programs passed whole
- [ ] **20d5** fix: `OlympusUiCheck` 67, "a quick close dispatches no message", failed once in a whole run and passed in 5 reruns alone and one whole one: it needs a take's files to close within 100 ms, so a slow moment of the disk may fail it. Make the check wait on what it tests, not on the clock.
- [ ] **d7f5** fix: A hostile DAWproject can still hold the message thread for up to a minute or so, by estimate: `kMostBends` caps the tempo bends of one clip, but nothing caps the `Warp` markers of a clip or the sum over 2000 clips (`stretchOf` in `ImportClips.cpp` walks the tempo map for each). Cap both, and name what is left out.
- [ ] **f0d4** hand: Import songs that another DAW wrote with warped audio, automation of the fader and tempo changes: the places, the curves and the sound of the stretches. The checks use files built in the format's shape only.

## orpheus

- [ ] **a40c** hand: Listen to TRANSITION and to large shifts on a real singer: both are checked by measurement only.

## suite

- [x] **c8ba** check: Run `check_stems` and `check_midi` ([shared/mcp](../shared/mcp/CLAUDE.md)) on real songs: they were tuned on made sounds only, so how often they are wrong is not known. Move the limits in `StemCheck.h` and `MidiCheck.h` with a test for each case. Done: 360 MIDI files (folk tunes, piano scores, recorded performances) and 95 stems of 19 songs in excerpts of 7 s. check_midi called grace notes hung in 110 of 120 scores and notes too long in as many: fixed (5cf3), and exact fine grids are no slips now. check_stems: no error on any stem, and a click suspected on 11, 5 of them drums; its limits stay
- [ ] **6009** later: When one of its four copies changes, move the loudness filter (BS.1770 K-weighting) to `shared/dsp`: `StemCheck.h`, Olympus' `Analyze/Helpers.h`, Hermes' `DSP/Loudness.h` and Themis' `core/include/themis/Loudness.h`.
- [ ] **8309** later: When Iris' or Themis' spectrum history changes, move it to `ui::Spectrogram` and `pdsp::IssueFinder`, which Atlas alone uses: Iris keeps its `ResonanceFinder`, Themis its spectrogram on its `BandGrid`.
- [ ] **19df** later: When a second plugin needs one of these, move it to `shared/dsp`: Themis' band grid, target curves and `TonalAnalyzer`, Harmonia's real-time pitch tracking, Orpheus' offline one.
- [x] **538f** check: In a DAW, AU and VST3: undo a preset, an A/B switch and a pasted reference (Apollo, Iris), one step each. Proof: `suite-daw` Done: `suite-daw` passes at 54a4f7c with uncommitted changes (darwin): Apollo, Iris, Hermes, Themis, Harmonia, Hephaestus, each as AU and VST3: 150 checks passed, 0 wrong
- [x] **b85a** check: In a DAW, AU and VST3: save, close and open a session with a reference in Apollo, Iris and Hermes, with the editor open and closed. Proof: `suite-daw` Done: `suite-daw` passes at 54a4f7c with uncommitted changes (darwin): Apollo, Iris, Hermes, Themis, Harmonia, Hephaestus, each as AU and VST3: 150 checks passed, 0 wrong
- [x] **1197** check: In a DAW, AU and VST3: change the session's sample rate with a reference loaded in Hermes and Themis, and again with its file moved away. Proof: `suite-daw` Done: `suite-daw` passes at 54a4f7c with uncommitted changes (darwin): Apollo, Iris, Hermes, Themis, Harmonia, Hephaestus, each as AU and VST3: 150 checks passed, 0 wrong
- [x] **aaa7** check: In a DAW, AU and VST3: save, rename and delete a preset of your own in the PRESET box of Harmonia and Themis. Proof: `suite-daw` Done: `suite-daw` passes at 54a4f7c with uncommitted changes (darwin): Apollo, Iris, Hermes, Themis, Harmonia, Hephaestus, each as AU and VST3: 150 checks passed, 0 wrong
- [x] **5cf3** fix: A MIDI file with a note of no length (a grace note, as scores have) is misread: Olympus holds the note until the next one of its pitch, and `check_midi` says it hangs. JUCE puts the note-off before the note-on of one tick. Seen in 110 of 120 real scores; proved by checks in `midiFileChecks` and `checkToolChecks`. Proof: `olympus tests=midiFileChecks tests=checkToolChecks` Done: `olympus tests=midiFileChecks tests=checkToolChecks` passes at 54a4f7c with uncommitted changes (darwin): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)
- [ ] **14c9** hand: Listen to the clicks `check_stems` suspects in real stems (11 of 95, 5 of them drums): whether a drum hit is taken for a click too often cannot be measured.
- [ ] **e4ed** later: When a host shows a switch at a number between 0 and 1: `pluginval` at strictness 10 (5 passes everywhere) finds that Apollo, Atlas, Aegis, Hera, Hermes and Hephaestus keep the 0.8 a host wrote to a switch when a session that saved it as 1 is loaded. It means the same, so nothing sounds different.

## repo

- [ ] **e2a3** hand: Decide whether the VST3 and Audio Unit SDK code that JUCE uses for hosting can be used this way under this repository's licence, then say so in [NOTICE.md](../NOTICE.md).
- [x] **4189** work: A build is for the machine it runs on: `scripts/build.sh` and a plain `cmake` in a new folder compile for its own processor only; the script takes its number of compilers from the cores and memory, and turns an older two-processor build folder into such a one; `--universal` still makes both. Proved by the architectures of the built files. Done: Echo's VST3 from nothing: 67 s where the two-processor build took 144 s, both without a cache; an older build folder was turned over to arm64 by itself, and --universal still gives both (lipo)
- [x] **4eb6** work: The open `hand` and `check` items that a program can settle get a script in `scripts/proofs/` (real AU and VST3 in a host, the real audio device), run by `scripts/todo.py prove`; what is left needs ears, hardware or a decision. Done: 8 items that waited for a person or an agent are ticked by scripts/proofs (suite-daw, olympus-device, olympus-au-preset) or a named check, and 3 more by a run the item describes; the faults they found are items of their own
