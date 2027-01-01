# To do

The one list of what is left, for people and agents: a gap, a fault or a check that nobody has made is written here and nowhere else. `scripts/todo.py` adds, ticks and lists the items (its header says how, and what each kind means), and `scripts/facts.sh repo` refuses a to-do in any other file and a branch that changes code but no item. What a module does not do by choice is no to-do: it stands under Limits in its README, and Olympus' in [LIMITS.md](../apps/olympus/docs/LIMITS.md).

The checks open no native dialog, menu or audio device, so what needs one is a `hand` item. An item is ticked by whoever saw it proved, or by `scripts/todo.py prove` when the proof it names passes.

## themis

- [ ] **287d** hand: Try it on real-world masters: its README says the verdicts are not verified on them. Waits: the masters of the user. Ten finished recordings measured, 1 January 2027: the plan and the LEVEL graph warn on none (850b, 57f5)

## olympus

- [ ] **8c0f** hand: Record from a real interface and from a MIDI keyboard (the first use shows the microphone prompt): the take lands in place, minus the latency. Punch, loop recording, comping and input monitoring too. Waits: a real interface and keyboard, punch, loop, comping and monitoring. Seen on Linux through a virtual cable, 1 January 2027: a take is moved by exactly the latency the device reports, all 14 clicks by the same
- [ ] **459a** hand: **PLUGINS > Sounds I have**, with a real instrument that is only partly owned: the dialog fits its text, and the server refuses a preset of a missing sound (what names the plugin gives its presets decides that).
- [ ] **97aa** hand: Save over another project's file, chosen in the system's own dialog: it asks first. (A name typed without its extension, and a file the server changed, are checked by `OlympusUiCheck` 68 and 37.) Waits: the same once on a Mac. Seen on Linux, 1 January 2027: the system dialog asks, Cancel leaves the file, Replace writes it
- [ ] **b8bb** check: A .dawproject with a tempo change that another program exported itself: the ones tried hold none, and the tempo change listened to was written into the file by hand. Waits: a file with a tempo change. A song another DAW exported, its recording warped at its own speed, came in right (1 January 2027), without one
- [x] **0afc** hand: Listen to the monitor chain with a plugin in it: it is heard in the headphones, CORRECTION switches it off and on without a click, and an export does not hold it (split from df39) Done: the user, by ear on the listening page, 1 January 2027: fine (bypass, correction on, switched while playing, captured from the running app; an export made with it on is the plain music)
- [x] **2c7b** fix: Bypassing one plugin (a shift-click in the MONITOR strip, and a track's insert) cuts within one sample, as CORRECTION did before fcdf. Known done: it crosses over, seen to fail first Proof: `olympus tests=bypassFadeChecks` Done: `olympus tests=bypassFadeChecks` passes at f41c37b with uncommitted changes (linux): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)
- [x] **0931** fix: Bypassing a plugin with latency while it plays restarts the other routes' compensation lines empty (DelayLine::setDelay starts silent), so the other tracks drop out for that time. The plugin's own bypass crosses over since 2c7b. Known done: the other tracks go on without a gap or a step, seen to fail first Proof: `olympus tests=compensationFadeChecks` Done: `olympus tests=compensationFadeChecks` passes at 3e105f4 with uncommitted changes (darwin): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)
- [x] **07e6** fix: On an Apple processor a part at its own speed after one stretched by 0.8 does not come back to the source: -7 dB apart, the limit is -60 (1.25 passes at -146). OlympusTests, StretchTests.h check 13, fails on main; the stretch code alone (shared/dsp Stretch.h, timeStretch) does too Proof: `olympus tests=stretchChecks` Done: `olympus tests=stretchChecks` passes at f775f2b with uncommitted changes (darwin): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)
- [x] **83ee** fix: Unfreezing a track while it plays empties its delay lines (unfreezeTrack, clearDelayLines), so its output and sends drop out for their delay; found by reading, not heard Proof: `olympus tests=unfreezeFadeChecks` Done: `olympus tests=unfreezeFadeChecks` passes at 04353dd with uncommitted changes (darwin): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)

## suite

- [ ] **14c9** hand: Listen to the clicks `check_stems` suspects in real stems (11 of 95, 5 of them drums): whether a drum hit is taken for a click too often cannot be measured.
