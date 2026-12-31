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
- [x] **7684** fix: A stolen voice stops in one sample: every UNISON preset clicks at each chord change played legato (jumps to 0.22 of full scale, its steady sound has 0.02), as does POLY past 16 voices. Found while rendering for 1ef6. Known done: a stolen voice fades out, and no chord change is sharper than the sound around it. Proof: `selene check` Done: `selene check` passes at 0ea9c30 with uncommitted changes (linux): SeleneUiCheck PASSED (0 failures) (log: plugins/selene/build-fast/logs/SeleneUiCheck.log)
- [x] **515a** check: The first MONO note after POLY, while a chord still sounds: Engine::noteOn sets the phases and filters of voice 0 to zero under it (lastMonoNote < 0), which may click. Find out with a test like SeleneTests [21]. Proof: `selene check` Done: `selene check` passes at f457c4c with uncommitted changes (linux): SeleneUiCheck PASSED (0 failures) (log: plugins/selene/build-fast/logs/SeleneUiCheck.log)

## themis

- [ ] **287d** hand: Try it on real-world masters: its README says the verdicts are not verified on them.
- [ ] **6f0a** check: What the plan and the readouts say of a sound whose mid is more than 35 dB down: it has no tonal curve, so the plan's stereo items, MONO FOLD, LOW-END MONO, WORST BAND and DEVICE LOSS go empty beside the phase warning. Find whether the fold should be weighed by the stereo level there.
- [ ] **850b** check: Two items of the MASTER PLAN come up on nearly every real recording: 'Even out the low end between sections' and 'Tame the low-end peaks' on 6 of 7 (country, jazz, ragtime, string orchestra, techno, chamber music, ambient), by as little as 0.1 dB over the 10 dB crest limit, and the 4 - 10 kHz jumps on 5 of 7. Measure on finished masters whether the limits (MasterAdvisor.h) tell a faulty one from a sound one; the new limits are the user's to agree.

## olympus

- [ ] **df39** hand: Listen: play clips, the metronome, dithered exports and a stretched clip of real music, and the monitor chain, and read the loudness meter beside them.
- [ ] **8c0f** hand: Record from a real interface and from a MIDI keyboard (the first use shows the microphone prompt): the take lands in place, minus the latency. Punch, loop recording, comping and input monitoring too.
- [ ] **459a** hand: **PLUGINS > Sounds I have**, with a real instrument that is only partly owned: the dialog fits its text, and the server refuses a preset of a missing sound (what names the plugin gives its presets decides that).
- [ ] **97aa** hand: Save over another project's file, chosen in the system's own dialog: it asks first. (A name typed without its extension, and a file the server changed, are checked by `OlympusUiCheck` 68 and 37.)
- [ ] **3a4a** hand: Use the window: drags, menus, other sizes, native dialogs, the autosave timer, and automation passes with a playing transport.
- [x] **f0d4** hand: Import songs that another DAW wrote with warped audio, automation of the fader and tempo changes: the places, the curves and the sound of the stretches. The checks use files built in the format's shape only. `scripts/proofs/olympus-dawproject.py <songs> <mixes>` does the first part: what each song brings and leaves out, and its mix to listen to. Done: The user listened on 31 December 2026 to a real exported song with a warped guitar, a fader curve and a tempo change (the last two written into the file by hand): places, curves and the whole song are fine; of the stretched guitar they like another tool's better, which is an item of its own
- [x] **f489** work: A check of an automation pass with the window's own timer and a playing transport, also over a loop's wrap: `OlympusUiCheck` 61 calls `automation.tick` with positions it makes up. Proof: `olympus ui=61` Done: `olympus ui=61` passes at 1447d68 with uncommitted changes (linux): OlympusUiCheck PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusUiCheck.log)
- [x] **9d14** work: A proof in `scripts/proofs/` that takes a folder of someone's `.dawproject` files, compares the dry run with the import, lists what was left out and renders: it does most of `f0d4` as soon as there are files. Proof: `olympus-dawproject-made` Done: `olympus-dawproject-made` passes at 1447d68 with uncommitted changes (linux): olympus-dawproject passes a made song with a warp, a fader curve and a tempo change, names what it leaves out, and finds a silent song, a file that is none and 13 wrong answers of the server
- [x] **1f86** work: A proof on macOS that a MIDI keyboard connected after the start is heard and recorded (a virtual port), and that the real `Sounds I have` dialog fits its text and answers OK and Cancel: the checks go round both. Proof: `olympus-window` Done: `olympus-window` passes at 5ce6298 with uncommitted changes (darwin): a keyboard connected after the start is heard and recorded, and the Sounds I have dialog fits its text and answers OK and Cancel
- [x] **2397** work: analyze_audio averages a song as Themis does: the mid signal, every moment that is not silent counting equally, whatever its level; a file without a mid still gets a curve. A song then gets one verdict from both (decided from 652b). Proof: `olympus tests=mcpAnalyzeAudio` Done: `olympus tests=mcpAnalyzeAudio` passes at 5ce6298 with uncommitted changes (darwin): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)
- [x] **fc2e** fix: A .dawproject whose clips give playStop as a length, not as an end (a real export does: 183 clips, 164 of them with playStop before playStart), comes in with 19 clips, and nothing says the others were dropped. Known done: such a file comes in whole, and a clip that gives no way to a length is named. Proof: `olympus tests=importSessionClip` Done: `olympus tests=importSessionClip` passes at 5ce6298 with uncommitted changes (darwin): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)
- [x] **282c** fix: REC with only a MIDI track armed is refused when the device has no audio input, which is how Olympus starts, and the advice asks for one. Known done: with no input a MIDI-only take records, an armed audio track is still refused, and the advice speaks of audio tracks only. Proof: `olympus check` Done: `olympus check` passes at 5ce6298 with uncommitted changes (darwin): OlympusUiCheck PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusUiCheck.log)
- [x] **832b** fix: A fader or pan line of a .dawproject under a gliding tempo runs evenly in time, not in beats as the file has it: up to 0.9 dB low in a line of 15 dB while 150 bpm falls to 100 (its points are right). Known done: such a line is within 0.2 dB of the one in beats between its points. Proof: `olympus tests=importSession` Done: `olympus tests=importSession` passes at 8d8013a with uncommitted changes (linux): OlympusTests PASSED (0 failures) (log: apps/olympus/build-fast/logs/OlympusTests.log)
- [x] **9bb4** fix: scripts/proofs/olympus-dawproject.py calls a song wrong for a silent mix when its only clip is a note clip without notes: there is nothing to hear in it. Known done: such a song is not rendered and says why, and olympus-dawproject-made has one. Proof: `olympus-dawproject-made` Done: `olympus-dawproject-made` passes at 0ea9c30 with uncommitted changes (linux): olympus-dawproject passes a made song with a warp, a fader curve and a tempo change, names what it leaves out, and finds a silent song, a file that is none and 13 wrong answers of the server
- [ ] **56e5** check: Whether import_session reads automation that stands in clips on a track's lane (Clips, Clip, Points): one program is seen to write it so in its exporter's source, and no test has such a file.
- [ ] **b8bb** check: A .dawproject with a tempo change that another program exported itself: the ones tried hold none, and the tempo change listened to was written into the file by hand.
- [ ] **c581** check: A real .dawproject whose only recording comes in far too short: its inner clip gives a duration of 0.435 beats beside a playStop of 260.7 s, inside a clip of 764 beats. Find whether the reader or the file is at fault, and what a user should get.

## orpheus

- [ ] **a40c** hand: Listen to TRANSITION and to large shifts on a real singer: both are checked by measurement only.

## suite

- [ ] **14c9** hand: Listen to the clicks `check_stems` suspects in real stems (11 of 95, 5 of them drums): whether a drum hit is taken for a click too often cannot be measured.
- [x] **652b** hand: Decide whether Olympus' `analyze_audio` and Themis should also average a song alike. Both compare with the same target curves, but Themis measures the mid signal and counts each moment equally, while Olympus includes the sides and lets loud sections dominate. Measured on made-up signals: 2.3 dB apart at the top with wide highs, 2.0 dB when a quiet half is duller, 4.3 dB after a quiet noisy intro. Neither is wrong; one definition would give one verdict. Done: The user, 31 December 2026: yes, they should be the same, by one shared code
- [x] **afe9** work: One averaging of a tonal balance in shared/dsp, used by Themis and by Olympus' analyze_audio: the gate, the frame's shape, the weight of a frame and what counts as no mid are written once (the user: the same, for DRY). Known done: neither module holds a copy, Themis' curve is bit for bit what it was for sound with a mid, and a very quiet intro reads the same in both. Proof: `themis check` Done: `themis check` passes at 5c6f3b7 with uncommitted changes (darwin): 290 checks, 0 failures (log: plugins/themis/build-fast/logs/ThemisSmoke.log)
- [ ] **7ace** work: The time stretch (shared/dsp Stretch.h) sounds worse than another tool's on a plucked guitar slowed by 1.25: the user, 31 December 2026, by ear at matched level. The other works in the time domain, this one is a phase vocoder. Known done: the attacks of such a guitar are measured as sharp as in the other's, OlympusTests [92] passes, and the user likes it as well.
