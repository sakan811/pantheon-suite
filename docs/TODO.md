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
- [ ] **f0d4** hand: Import songs that another DAW wrote with warped audio, automation of the fader and tempo changes: the places, the curves and the sound of the stretches. The checks use files built in the format's shape only. `scripts/proofs/olympus-dawproject.py <songs> <mixes>` does the first part: what each song brings and leaves out, and its mix to listen to.
- [x] **f489** work: A check of an automation pass with the window's own timer and a playing transport, also over a loop's wrap: `OlympusUiCheck` 61 calls `automation.tick` with positions it makes up. Proof: `olympus ui=61` Done: `olympus ui=61` passes at 1447d68 with uncommitted changes (linux): OlympusUiCheck PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusUiCheck.log)
- [x] **9d14** work: A proof in `scripts/proofs/` that takes a folder of someone's `.dawproject` files, compares the dry run with the import, lists what was left out and renders: it does most of `f0d4` as soon as there are files. Proof: `olympus-dawproject-made` Done: `olympus-dawproject-made` passes at 1447d68 with uncommitted changes (linux): olympus-dawproject passes a made song with a warp, a fader curve and a tempo change, names what it leaves out, and finds a silent song, a file that is none and 13 wrong answers of the server
- [ ] **1f86** work: A proof on macOS that a MIDI keyboard connected after the start is heard and recorded (a virtual port), and that the real `Sounds I have` dialog fits its text and answers OK and Cancel: the checks go round both. Waits: a Mac: it needs a virtual CoreMIDI port and the system's own dialog, and this run was on Linux. May it be done in a session on the Mac?

## orpheus

- [ ] **a40c** hand: Listen to TRANSITION and to large shifts on a real singer: both are checked by measurement only.

## suite

- [ ] **14c9** hand: Listen to the clicks `check_stems` suspects in real stems (11 of 95, 5 of them drums): whether a drum hit is taken for a click too often cannot be measured.
- [ ] **652b** hand: Decide whether Olympus' `analyze_audio` and Themis should also average a song alike. Both compare with the same target curves, but Themis measures the mid signal and counts each moment equally, while Olympus includes the sides and lets loud sections dominate. Measured on made-up signals: 2.3 dB apart at the top with wide highs, 2.0 dB when a quiet half is duller, 4.3 dB after a quiet noisy intro. Neither is wrong; one definition would give one verdict.
