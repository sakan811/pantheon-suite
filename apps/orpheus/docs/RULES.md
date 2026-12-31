# Orpheus: rules that keep it correct (full text)

Moved out of `CLAUDE.md`, which keeps one line per rule. Read the full rule before editing the code it names.

**One direction of data.** `Contour` (found once) + `notes` (edited) -> `Plan::build` -> `Psola::render` -> `Session::output`. Nothing downstream reads the notes
directly and nothing upstream knows about the plan. A new control is a field on `Note`, a use of it in `Plan::build`, a knob in `MainComponent`, and a line in
`toXml` / `applyXml` and `Note::identicalTo` (undo compares notes with it: a field missing there is an edit that undo cannot see).

**The fields of Note, and where each one lives.** `target`, `drift`, `vibrato`, `formant`, `gainDb`, `transition` (the window around a note's start in Plan.h, 40 ms each way; before the start only where the voice goes on, and less inside a short note).
Each is read by `Plan::build` (the only use), set by a knob in `MainComponent`, written and read by `Session::toXml` / `applyXml` (an older project without
the attribute opens at the default), compared by `Note::identicalTo` (undo and "unsaved"), reset by `Note::reset()` and carried by COPY / PASTE (`NoteSettings`).
A field added later is in all of these, or undo, saved state or paste will miss it. The default of every field must plan exactly as before the field existed.

**A missed note is a span, not a pitch.** `Session::addMissedNote` keeps only which frames were found (`EditState::found`, `<Found>` in the project). `setFound` is the
one place that changes the contour after the analysis: it starts from `detected` / `detectedMarks` and lays each span over them with `missed::overlay`; `missed::measure` reads its pitch
once, from the span's own frames only, so undo, redo and a reopened project give the same samples. Frames that had a pitch keep it, and the marks of other notes stay where they were.
The limits of `missed::laxer` and `kMinConfidence` were set by measurement (test [11]: found with the breath 3 dB over the voice, nothing found in noise); do not loosen one without the other half of the test.
`removeAddedNotes` drops a span only with the last note that overlaps it, and `addMissedNote` never replaces a span a note still uses: that note would lose its pitch.

**A slide has a pitch.** The tracker's 32 ms window holds several pitches at once in a fast slide and finds none, and a frame without a pitch is never moved: the slide stayed where it
was sung between two moved notes (a man's ornaments, 10 slides in 3 s). So `followSlide` looks at every gap of up to 150 ms between two voiced stretches again with a window of about one
period. It fills the whole gap or none of it: the mean likeness from one period to the next (each window without its own mean, or a DC offset
would be alike everywhere) has to be 0.6, which hiss does not reach (test [1]). And the gap
may not be more than 13 dB quieter than the notes around it: a voice goes on through a slide, mains hum is what is left without one.

**Untouched is bit-exact.** A frame is `active` (resynthesised) only if its planned shift is above `Plan::activeCents` or its formant moved; everything else is copied
from the source. Do not "simplify" this to running the PSOLA everywhere with a ratio of 1: it would change every sample of the take and the tests [3] and the UiCheck
would (rightly) fail. Gain is a separate multiplication (`applyGain`), not a reason to resynthesise.

**The pitch out is the pitch planned, by construction.** `Psola::stretch` spaces the output marks by the *plan's* pitch (`plan.outMidi`), not by a ratio to the detected
pitch, so an error in the detector cancels (the plan is `detected + shift`, and the shift was computed from the same detected value). Keep it that way: a ratio-based
spacing would make every tracker error an error in the output. The input marks only choose which grain to take.

**Moved down, the gap between the grains stays a gap.** The sum of the grains is divided by the sum of their windows, which is taken as at least 1 where the plan lies below
the sung pitch, and a grain is two sung periods long there, never more. Moved up, both are as they were. Divided by the bare sum, or with longer grains, a note one or two octaves down is the average of grains
that lie a whole number of periods apart: the recording again, at its old pitch. Tests [4] goes down by every semitone to 24.

**A stretch is rebuilt whole.** `Psola::render` grows the dirty range to whole stretches of active frames and returns the range it actually rebuilt; the caller
(`Session::renderRange`) copies exactly that range. A stretch that is rebuilt from different starting points gives different grains, so partial and full renders agree
only because both start a stretch at the same mark (test [6], UiCheck [1]). The start mark must belong to the **same voiced run** as the stretch (within one and a half
periods of its start), never the last mark of an earlier run across a gap: that bug left every note after a gap unshifted, and only a test with many onset phases caught it.

**Loudness is matched, then Gain is applied.** `matchLoudness` brings the energy of a rebuilt stretch back to the input's over 24 ms; without it, re-spaced grains lose up to 9 dB
at +5 semitones. It runs inside `stretch`, before `applyGain`.

**Marks need room.** `markRun` starts a run at least one period into the file (its template window must fit). A run at the very start of a file used to get one mark and no render.

**Segmentation settings have reasons** (`SegmenterSettings`): the pitch is averaged twice over 125 ms before the fit because once leaves 38 % of a 5.5 Hz vibrato; a piece
under 24 frames at the edge of a run is merged because the averaging runs out there and follows the vibrato; the loudness is measured over 16 ms (`Wlevel` in the
analyser) because 32 ms hides a re-articulation. Change one with the tests [2] open.

**Threads.** The `Session` is used from the message thread. The audio thread reads `source` and `output` only through `Playback`, under `Session::outputLock`; anything that
replaces or writes them (`adoptAudio`, `renderRange`) takes the same lock for the swap or the copy-in only (`adoptAudio` builds its copy before the lock), and the player reads the length *inside* it. Only the message thread writes `output`, so `exportWav` and `outputPeak` read it without the lock. `Session::analyse` is a pure function of copies, run on a
`juce::Thread` (`MainComponent::Job`); its result is adopted on the message thread, and a result is accepted only if its serial number is the current job's (a pointer compare
once let a stale result through when a new job was allocated at the old one's address).

**Undo is whole-state.** `pushUndo()` copies notes, key and glide; call it once before a change (at the first move of a drag on the roll), then change, then
`session.changed (firstFrame, lastFrame)`, which rebuilds the plan and the stretches in range. `undo` re-renders only the frames where the two note lists differ. A knob calls `holdUndo()` before every change and `endHold()` at the end of its gesture instead, so a click or a move back to where it was adds no step; `pushUndo`, undo and redo end a held move first.

**A project file is notes plus where the audio is.** The audio is named by an absolute path, a path relative to the project (`Session::sourceOf` tries it first) and a fingerprint
(`Session::fingerprintOf`). `loadFile` reads the audio and checks the fingerprint *before* it touches the open session (a refused or unreadable file changes nothing, a running analysis
included); `applyXml` also refuses another fingerprint or frame count (an older project has no fingerprint), recomputes each note's centre from the contour so a target that was an exact pitch
stays one, sorts the notes, drops overlaps and holds every value to what the editor can make. A key written into the file keeps its old meaning (add attributes, never change one). Analysis is
deterministic: do not make it depend on anything that can differ between runs. Audio that is not where the project says is asked for (`locateAudio`) and passes the same checks; the project then counts as unsaved. The voice range (`Session::voiceRange`, saved as `range`) is part of what the notes are.

**"Unsaved" is a comparison, not a flag.** `Session::dirty()` compares notes, key and glide with the state at the last `markSaved()` (called by load, analysis, applyXml and every save), so undoing
back to the saved state is clean. Everything that would lose edits (Open, drop, Re-analyse, Quit) goes through `MainComponent::askToDiscard`, and the questions and errors go through the
replaceable `ask` and `reportError`, so the checks open no dialog.

**A note is held to two octaves of its sung pitch.** `Note::clampTarget()` (`kMaxShiftSemitones`, MIDI 0..127) is applied by every path that sets a target: a drag, the arrow keys, `applyToSelection`,
split and merge, and `applyXml`; `Psola::stretch` refuses a period ratio over `kMaxPeriodRatio` on its own. `Segmenter::segment` takes a cancel callback (the fit is quadratic in a voiced stretch);
`Session::analyse` passes the job's progress as it.

**Tuning is not believed without evidence.** `detectTuning` returns a strength; below `kTuningStrengthNeeded` the key detection ignores it and the DETECT A4 button refuses and says
so. Notes that are each off in their own way give a "reference" that is only rounding noise.

**The MCP server refuses before it changes.** `McpServer::call` checks a call against the tool's own schema (a name it does not know is refused: a misspelt argument that is ignored looks like an edit that did
nothing), each tool checks its values, and only then is the session touched, as one undo step. A file is opened in a `Session` of its own that takes the place of the open one when it is complete.
`measureOutput` tracks `output` again and never reads the plan as if it were the result. Only protocol goes to stdout. The protocol, the evidence numbers and the stem check are [shared/mcp](../../../shared/mcp/CLAUDE.md)'s; Olympus has a protocol of its own, because it also serves resources and prompts.
