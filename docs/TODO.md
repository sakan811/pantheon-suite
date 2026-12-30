# To do

The one list of what is left, for people and agents: a gap, a fault or a check that nobody has made is written here and nowhere else. `scripts/todo.py` adds, ticks and lists the items (its header says how, and what each kind means), and `scripts/facts.sh repo` refuses a to-do in any other file and a branch that changes code but no item. What a module does not do by choice is no to-do: it stands under Limits in its README, and Olympus' in [LIMITS.md](../apps/olympus/docs/LIMITS.md).

The checks open no native dialog, menu or audio device, so what needs one is a `hand` item. An item is ticked by whoever saw it proved, or by `scripts/todo.py prove` when the proof it names passes.

## aether

- [ ] **bd92** hand: Listen to it on real music: no listening test has been done.

## echo

- [ ] **f0b5** hand: Listen to it on real music: no listening test has been done.

## harmonia

- [ ] **4cc1** hand: Listen to it on a real voice: the tests use a synthetic one (`tune_wav` and `pitch_track` are the tools for it).

## selene

- [ ] **1ef6** hand: Listen to the strings: they are checked by measurement only.

## themis

- [ ] **287d** hand: Try it on real-world masters: its README says the verdicts are not verified on them.

## olympus

- [ ] **df39** hand: Listen: play clips, the metronome, dithered exports and a stretched clip of real music, and the monitor chain, and read the loudness meter beside them.
- [ ] **8c0f** hand: Record from a real interface and from a MIDI keyboard (the first use shows the microphone prompt): the take lands in place, minus the latency. Punch, loop recording, comping and input monitoring too.
- [ ] **459a** hand: **PLUGINS > Sounds I have**, with a real instrument that is only partly owned: the dialog fits its text, and the server refuses a preset of a missing sound (what names the plugin gives its presets decides that).
- [ ] **97aa** hand: Save over another project's file, chosen in the system's own dialog: it asks first. (A name typed without its extension, and a file the server changed, are checked by `OlympusUiCheck` 68 and 37.)
- [ ] **3a4a** hand: Use the window: drags, menus, other sizes, native dialogs, the autosave timer, and automation passes with a playing transport.
- [x] **20d5** fix: `OlympusUiCheck` 67, "a quick close dispatches no message", failed once in a whole run and passed in 5 reruns alone and one whole one: it needs a take's files to close within 100 ms, so a slow moment of the disk may fail it. Make the check wait on what it tests, not on the clock. Proof: `olympus ui=67` Done: `olympus ui=67` passes at 2260b6d with uncommitted changes (darwin): OlympusUiCheck PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusUiCheck.log)
- [x] **d7f5** fix: A hostile DAWproject can still hold the message thread for up to a minute or so, by estimate: `kMostBends` caps the tempo bends of one clip, but nothing caps the `Warp` markers of a clip or the sum over 2000 clips (`stretchOf` in `ImportClips.cpp` walks the tempo map for each). Cap both, and name what is left out. Proof: `olympus tests=importSessionClip` Done: `olympus tests=importSessionClip` passes at 2260b6d with uncommitted changes (darwin): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)
- [ ] **f0d4** hand: Import songs that another DAW wrote with warped audio, automation of the fader and tempo changes: the places, the curves and the sound of the stretches. The checks use files built in the format's shape only.
- [x] **6a8e** fix: A DAWproject of the largest size (64 MB) with all its automation in seconds under 1000 tempo points can hold the message thread for some 7 s by estimate (8 us a point, measured on 20000): beatsOf in Dawproject.cpp, and makeAutomation and makeNoteClip in SessionImport.cpp, walk the tempo map for each point. TempoLookup (Tempo.h) does it without; a check with 300000 points shows it. Proof: `olympus tests=importSession` Done: `olympus tests=importSession` passes at 7ddb1c0 with uncommitted changes (darwin): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)
- [x] **da53** fix: A DAWproject can still hold the window with huge texts, by reading: a track or clip name of 30 MB is copied into the label of each of 2000 clips (labelOf in SessionImport.cpp, no length cap in Dawproject.cpp), and 2000 long paths with one beginning are compared pair by pair (entries.addIfNotAlreadyThere, and planClips' walk of the sources). Cap a name's length where it is read, look paths up; a check with such a file shows both. Proof: `olympus tests=importSession` Done: `olympus tests=importSession` passes at 7ddb1c0 with uncommitted changes (darwin): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)
- [x] **9a0d** fix: A DAWproject can still hold the window in three older ways, by estimate a minute or more each: 200000 notes in one clip (makeNoteClip in SessionImport.cpp makes one edit a note, and each copies the clip; 20000 take 1.4 s, measured), 20000 markers (each add_marker answers with the whole session), and 2000 audio files in a zip of 65535 entries (dawproject::extract opens the zip for each, and tries names one by one). One edit a clip, markers in one step or capped and named, the zip opened once; a check of each. Proof: `olympus tests=importSession` Done: `olympus tests=importSession` passes at 8210227 with uncommitted changes (darwin): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)
- [x] **5b87** fix: TempoLookup is said to convert like TempoMap to the last bit, and on the Linux of CI (its compiler, x86-64) it does not: find by how much, then say what holds and check it there (at most 4e-9 samples; why that compiler rounds apart was not found). Proof: `olympus tests=tempoChecks` Done: `olympus tests=tempoChecks` passes at 01226bb with uncommitted changes (darwin): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)

## orpheus

- [ ] **a40c** hand: Listen to TRANSITION and to large shifts on a real singer: both are checked by measurement only.

## suite

- [x] **6009** work: Move the loudness filter (BS.1770 K-weighting) to `shared/dsp`: `StemCheck.h`, Olympus' `Analyze/Helpers.h`, Hermes' `DSP/Loudness.h` and Themis' `core/include/themis/Loudness.h`. Proof: `suite check` Done: `suite check` passes at 53d319a with uncommitted changes (darwin): == themis: ok in 35s
- [x] **8309** later: When Iris' or Themis' spectrum history changes, move it to `ui::Spectrogram` and `pdsp::IssueFinder`, which Atlas alone uses: Iris keeps its `ResonanceFinder`, Themis its spectrogram on its `BandGrid`. Done: decided against by the user on 2026-12-31, after both finders were run on the same 40 spectra and both displays were read: the reasons are in shared/dsp/CLAUDE.md and shared/ui/CLAUDE.md
- [x] **19df** work: Move the band grid (61 bands, 6 to an octave from 20 Hz) that Themis, Iris and Olympus each have to `shared/dsp`. Proof: `suite check` Done: `suite check` passes at c0c8e43 with uncommitted changes (darwin): == themis: ok in 37s
- [ ] **14c9** hand: Listen to the clicks `check_stems` suspects in real stems (11 of 95, 5 of them drums): whether a drum hit is taken for a click too often cannot be measured.
- [x] **e4ed** fix: `pluginval` at strictness 10 (5 passes everywhere) finds that Apollo, Atlas, Aegis, Hera, Hermes and Hephaestus keep the 0.8 a host wrote to a switch when a session that saved it as 1 is loaded. It means the same, so nothing sounds different. Proof: `suite check` Done: `suite check` passes at b5a35ac with uncommitted changes (darwin): == themis: ok in 38s
- [ ] **2b3a** later: When a second module needs one of these, move it to `shared/dsp`: Themis' `TonalAnalyzer`, Harmonia's real-time pitch tracking, Orpheus' offline one.
- [x] **7f6b** work: Olympus judges a tonal balance by Themis' target curves (decided by the user on 2026-12-31): the seven curves move to `shared/dsp` with their values unchanged and both read them there, so `rock`, `acoustic`, `electronic` and `flat` are compared with the curve and tolerance Themis shows. Proof: `suite check` Done: `suite check` passes at 9849d75 with uncommitted changes (darwin): == themis: ok in 59s

## repo

- [x] **e2a3** hand: Decide whether the VST3 and Audio Unit SDK code that JUCE uses for hosting can be used this way under this repository's licence, then say so in [NOTICE.md](../NOTICE.md). Done: the maintainer chose on 2026-12-30: the hosting code may be used (VST3 SDK: MIT; Audio Unit hosting: macOS frameworks only), recorded in NOTICE.md
- [x] **96ba** work: The to-do list drives the work, so that a session of any length goes on by itself: (1) `start` marks the one item a branch works on, and names its proof; code is not edited without one; (2) `note` keeps where it stands, and a new, resumed or compacted session is told it; (3) only a proof that ran ticks a `fix` or `work`, and two failures set it aside for the user; (4) `run` keeps the agent going from item to item until none is left that it can do, waits for its background agents, and ends when nothing moves. Each is checked in `scripts/test_todo.py` or `scripts/hooks/test.sh`. Proof: `repo check` Done: `repo check` passes at 47ff36c with uncommitted changes (darwin): no FAIL in scripts/facts.sh repo, scripts/facts.sh suite, scripts/hooks/test.sh, scripts/test_todo.py, scripts/test_claims.py
- [x] **a2e7** check: Decide whether the documents that mention VST must show the VST Compatible Logo: the trademark owner's usage guidelines ask for it on each page that refers to VST, and the repository has only the text notice in [NOTICE.md](../NOTICE.md). Proof: `repo check` Done: `repo check` passes at 8665f36 with uncommitted changes (darwin): no FAIL in scripts/facts.sh repo, scripts/facts.sh suite, scripts/hooks/test.sh, scripts/test_todo.py, scripts/test_claims.py
- [x] **e4f9** fix: The showcase animations lose the warning colours: in Hermes' the red true-peak alarm its caption names comes out mauve, as scripts/showcase.sh makes the palette from what changes between frames only (stats_mode=diff). Done when the last frame of docs/showcase.gif shows the alarm as red as docs/screenshot.png. Proof: `showcase-colours` Done: `showcase-colours` passes at b5a35ac with uncommitted changes (darwin): red pixels: 270 in the last frame of showcase.gif, 279 in screenshot.png
