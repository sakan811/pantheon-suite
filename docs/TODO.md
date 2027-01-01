# To do

The one list of what is left, for people and agents: a gap, a fault or a check that nobody has made is written here and nowhere else. `scripts/todo.py` adds, ticks and lists the items (its header says how, and what each kind means), and `scripts/facts.sh repo` refuses a to-do in any other file and a branch that changes code but no item. What a module does not do by choice is no to-do: it stands under Limits in its README, and Olympus' in [LIMITS.md](../apps/olympus/docs/LIMITS.md).

The checks open no native dialog, menu or audio device, so what needs one is a `hand` item. An item is ticked by whoever saw it proved, or by `scripts/todo.py prove` when the proof it names passes.

## harmonia

- [x] **aa5e** fix: A man's fast ornaments at speed 0 and natural 0 do not sound right, while the default settings do (the user, 31 December 2026, by ear). Hard steps are what these settings ask for: find what is a fault beside them (warble at note changes, clicks). Known done: that is measured on this voice and gone, and the user finds the rest what the settings promise. Proof: `harmonia check` Done: `harmonia check` passes at 8995d59 (linux): PROCESSOR TESTS PASSED (log: plugins/harmonia/build-fast/logs/HarmoniaDevTool.log)

## selene

- [x] **d5f0** work: Solo Cello, Solo Violin and String Section sound clearly like a synth (the user, 31 December 2026, by ear). Known done: what a bowed string has and they lack is named by measurement against recordings (the body's resonances, the bow's noise, vibrato and level that move together, the attack), the presets have it, and the user hears a string. Proof: `selene check` Done: `selene check` passes at 7724db9 (linux): SeleneUiCheck PASSED (0 failures) (log: plugins/selene/build-fast/logs/SeleneUiCheck.log)
- [x] **41d1** work: The nylon and steel guitar presets sound fine but with a synth's edge (the user, 31 December 2026, by ear). Known done: the edge is found by measurement against a recorded guitar and gone, and the user no longer hears it. Proof: `selene check` Done: `selene check` passes at efab706 with uncommitted changes (linux): SeleneUiCheck PASSED (0 failures) (log: plugins/selene/build-fast/logs/SeleneUiCheck.log)
- [x] **2784** work: Bowed strings, a second refinement: they pass by ear but are still a bit synthetic (the user, 31 December 2026). Known done: what still differs from recorded notes (attack, change from note to note, the violin's 4 to 8 kHz, section spread) is measured and closed, and the user hears the difference Proof: `selene check` Done: `selene check` passes at bd46e85 with uncommitted changes (linux): SeleneUiCheck PASSED (0 failures) (log: plugins/selene/build-fast/logs/SeleneUiCheck.log)
- [x] **ae6e** work: Keyswitches for the strings, asked for by the user, 31 December 2026: low keys that choose how the string is played (long, short, tremolo, plucked, muted). Known done: a contract in numbered lines, each with its check; the keys shown in the editor and README; off by default so old projects play the same Proof: `selene check` Done: `selene check` passes at bd46e85 with uncommitted changes (linux): SeleneUiCheck PASSED (0 failures) (log: plugins/selene/build-fast/logs/SeleneUiCheck.log)
- [x] **57c0** work: Bowed strings, a third refinement: fine by ear, still a bit like a synth (the user, after 2784). Known done: what still differs from recorded phrases, not single notes, is measured and closed, and the user hears it Proof: `selene check` Done: `selene check` passes at efab706 with uncommitted changes (linux): SeleneUiCheck PASSED (0 failures) (log: plugins/selene/build-fast/logs/SeleneUiCheck.log)
- [x] **1af3** work: A more wooden tone for the bowed strings, the nylon and the acoustic steel guitar (the user, 31 December 2026, by ear). Known done: what recordings have of the body and ours lacks is measured and closed, and the user hears wood Proof: `selene check` Done: `selene check` passes at cd11279 with uncommitted changes (linux): SeleneUiCheck PASSED (0 failures) (log: plugins/selene/build-fast/logs/SeleneUiCheck.log)
- [x] **7cb1** work: Guitars: bend, vibrato, picked and fingered, asked for by the user, 31 December 2026. Known done: a contract in numbered lines, each with its check; chosen by the PLAY knob and by low keys; the ways there are now sound the same Proof: `selene check` Done: `selene check` passes at cd11279 with uncommitted changes (linux): SeleneUiCheck PASSED (0 failures) (log: plugins/selene/build-fast/logs/SeleneUiCheck.log)

## themis

- [ ] **287d** hand: Try it on real-world masters: its README says the verdicts are not verified on them.
- [x] **6f0a** check: What the plan and the readouts say of a sound whose mid is more than 35 dB down: it has no tonal curve, so the plan's stereo items, MONO FOLD, LOW-END MONO, WORST BAND and DEVICE LOSS go empty beside the phase warning. Find whether the fold should be weighed by the stereo level there. Proof: `themis check` Done: `themis check` passes at 0068f75 with uncommitted changes (linux): 292 checks, 0 failures (log: plugins/themis/build-fast/logs/ThemisSmoke.log)
- [ ] **850b** check: Two items of the MASTER PLAN come up on nearly every real recording: 'Even out the low end between sections' and 'Tame the low-end peaks' on 6 of 7 (country, jazz, ragtime, string orchestra, techno, chamber music, ambient), by as little as 0.1 dB over the 10 dB crest limit, and the 4 - 10 kHz jumps on 5 of 7. Measure on finished masters whether the limits (MasterAdvisor.h) tell a faulty one from a sound one; the new limits are the user's to agree.

## olympus

- [ ] **df39** hand: Listen: play clips, the metronome, dithered exports and a stretched clip of real music, and the monitor chain, and read the loudness meter beside them.
- [ ] **8c0f** hand: Record from a real interface and from a MIDI keyboard (the first use shows the microphone prompt): the take lands in place, minus the latency. Punch, loop recording, comping and input monitoring too.
- [ ] **459a** hand: **PLUGINS > Sounds I have**, with a real instrument that is only partly owned: the dialog fits its text, and the server refuses a preset of a missing sound (what names the plugin gives its presets decides that).
- [ ] **97aa** hand: Save over another project's file, chosen in the system's own dialog: it asks first. (A name typed without its extension, and a file the server changed, are checked by `OlympusUiCheck` 68 and 37.)
- [ ] **3a4a** hand: Use the window: drags, menus, other sizes, native dialogs, the autosave timer, and automation passes with a playing transport.
- [x] **56e5** check: Whether import_session reads automation that stands in clips on a track's lane (Clips, Clip, Points): one program is seen to write it so in its exporter's source, and no test has such a file. Proof: `olympus check` Done: `olympus check` passes at 0068f75 with uncommitted changes (linux): OlympusUiCheck PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusUiCheck.log)
- [ ] **b8bb** check: A .dawproject with a tempo change that another program exported itself: the ones tried hold none, and the tempo change listened to was written into the file by hand.
- [ ] **c581** check: A real .dawproject whose only recording comes in far too short: its inner clip gives a duration of 0.435 beats beside a playStop of 260.7 s, inside a clip of 764 beats. Find whether the reader or the file is at fault, and what a user should get.
- [x] **4c53** fix: The fast stretch breaks up a 41 Hz tone where a stretched part ends: periods over 1000 cents off, before 7ace too (review of 7ace, 31 December 2026). Its 1024 window holds less than one period. Known done: a test at 41 Hz passes in the fast setting, or the README says how low that setting goes. Proof: `olympus check` Done: `olympus check` passes at cca7b5a with uncommitted changes (linux): OlympusUiCheck PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusUiCheck.log)

## orpheus

- [x] **6a58** fix: TRANSITION 1 sounds worse than TRANSITION 0 on two real women's voices with every note corrected (the user, 31 December 2026, by ear). Find what it does to the start of a note. Known done: the user finds it as good as 0, or its range ends where it still sounds right. Proof: `orpheus check` Done: `orpheus check` passes at 783ae78 with uncommitted changes (linux): OrpheusUiCheck PASSED (0 failures) (log: apps/orpheus/build-fast/logs/OrpheusUiCheck.log)
- [x] **63c1** fix: 50 Hz hum in a short gap between two notes gets a pitch in 11 of 54 synthetic cases (followSlide in PitchAnalysis.h; review of d309, 31 December 2026). Known done: a test with hum under the whole recording has no pitch in the gaps, and test [1]'s slides still have theirs. Proof: `orpheus check` Done: `orpheus check` passes at 82e2e04 with uncommitted changes (linux): OrpheusUiCheck PASSED (0 failures) (log: apps/orpheus/build-fast/logs/OrpheusUiCheck.log)

## suite

- [ ] **14c9** hand: Listen to the clicks `check_stems` suspects in real stems (11 of 95, 5 of them drums): whether a drum hit is taken for a click too often cannot be measured.
