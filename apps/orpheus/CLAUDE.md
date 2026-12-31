# CLAUDE.md

Orpheus Pitch Editor: a JUCE standalone app (macOS) that edits the pitch of a solo vocal offline, note by note. It reads a recording, finds the
notes, lets the user move them, and rebuilds the audio with pitch-synchronous overlap-add. See [README.md](README.md) for what it does and what has been measured, and [../../CLAUDE.md](../../CLAUDE.md) (`## Layout and dependency direction`) for the app dependency rule; it uses `shared/ui`, `shared/mcp` for its server, and none of `shared/dsp` in its own signal processing.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- `Source/Dsp/` is plain C++ (no JUCE and no `shared/dsp`), so `Tests/Tests.cpp` supports standalone compilation via `g++ -std=c++20 -O2 -ISource -ITests Tests/Tests.cpp` for fast iteration.
- There is no listening test in the suite. Anything that depends on how it *sounds* (a different grain window, a different crossfade) has to be heard by a person; say so in the commit.

## Layout

```
Source/Dsp/          no JUCE; everything here is covered by Tests/Tests.cpp
  Pitch.h             MIDI <-> Hz, Contour (the detected pitch per 5 ms frame)
  PitchAnalysis.h     PitchAnalyzer: decimate, YIN candidates, Viterbi over the whole file, full-rate refinement
  Segmenter.h         the cut into notes: exact piecewise-constant fit on the vibrato-free pitch, boundary refinement, loudness dips
  NoteModel.h         Note (what is edited: target, drift, vibrato, formant, gain, transition), steadyCentre
  Scales.h            scales, Key (snap, grid offset), detectKey, detectTuning, detectKeyAuto
  Edits.h             snap / split / merge on a list of notes
  Plan.h              notes -> numbers per frame (planned pitch, formant, gain, "needs resynthesis"): the only thing the renderer reads of the notes
  Missed.h            the second, laxer look for a note the detector missed, and laying what it finds over the contour
  NoteShape.h         how a note was sung as numbers: vibrato, drift, scoop, fall, wobble, level (read only)
  Psola.h             findMarks (once per file), render (the stretches an edit touches), matchLoudness, applyGain
Source/Session.h     the recording and everything done to it: audio, contour, marks, notes, key, plan, output, undo, "unsaved" (dirty), project XML, fingerprint, WAV export, output peak, the voice ranges
Source/Listen.h      the session in words and numbers for an agent: describe, noteVar, curve, measureOutput (tracks the output again), picture
Source/Mcp.h, Mcp/   the MCP server over one Session: Server.cpp (puts them behind `shared/mcp`'s protocol and harness), ToolList.cpp (what the agent is told), Tools.cpp (what the tools do); McpMain.cpp is `OrpheusMcp`
Source/Playback.h    the audio-thread reader of the session (corrected / original, loop, reference tone)
Source/UI/           OrpheusUi.h (words, note text, verdict colours), PitchRoll.h (the display and its mouse), MainComponent.{h,cpp} (window, panels, keys, files, analysis thread), Recent.h (the list of recent files), Navigator.h (the navigator bar under the display)
../../shared/ui/     ValueKnob.h (the knob for a value that is not a plugin parameter, added for this app)
Tests/               TestSignals.h (the synthetic singer), UiCheck.cpp (main and the table of sections, `OrpheusUiCheck 3` runs one), Window/ (the sections, one file per topic)
```

## Rules that keep it correct (index; full text in [docs/RULES.md](docs/RULES.md): search it for the title before editing the code it names)

- One direction of data
- The fields of Note, and where each one lives
- A missed note is a span, not a pitch
- A slide has a pitch
- Untouched is bit-exact
- The pitch out is the pitch planned, by construction
- Moved down, the gap between the grains stays a gap
- A stretch is rebuilt whole
- Loudness is matched, then Gain is applied
- Marks need room
- Segmentation settings have reasons
- Threads
- Undo is whole-state
- A project file is notes plus where the audio is
- "Unsaved" is a comparison, not a flag
- A note is held to two octaves of its sung pitch
- Tuning is not believed without evidence
- The MCP server refuses before it changes

## DRY: where each thing lives (change it there only)

- scale list and masks, key snapping, the grid offset of a reference tuning -> `Scales.h` (the combo boxes, the display's rows and the engine all read it)
- the planned pitch of a frame, TRANSITION's window included -> `Plan::build` (the display draws `plan.outMidi`, the renderer spaces marks by it, the tests measure against it)
- the window's size -> `MainComponent::kDesignWidth/Height` (the strip is part of it: tests and the snapshot use it too)
- the A4 range (the Tuning knob, a loaded project) -> `kMinA4Hz` / `kMaxA4Hz` in `Scales.h`; the voice ranges -> `analysisSettingsFor` in `Session.h`
- how a note is written ("A3 +12ct"), the time, the verdict colours -> `UI/OrpheusUi.h`
- `PitchRoll` display -> draws with `shared/ui` colours and glass (like Iris' `EqView`)
- the synthetic singer, and the phrase the screenshots show -> `Tests/TestSignals.h`

## Gotchas already paid for

- `juce::String (x, 0)` is "as many decimals as it takes", not none: use `numberText()` (it printed "-33.9989ct").
- `juce::Font::getStringWidth` is gone in the JUCE that `cmake/Juce.cmake` pins: `textWidth()` in `OrpheusUi.h`.
- `HardwareLookAndFeel` finds the lit colour of a button on the look and feel, not on the button, so `button.setColour (buttonOnColourId, ...)` does nothing: every lit switch is pink.
- `Button::setToggleState (x, sendNotification)` runs `onClick`; the key handlers rely on it. A `ComboBox` is different: `sendNotification` is *asynchronous* there, so a check that needs `onChange` now uses `sendNotificationSync`.
- `AlertWindow::showOkCancelBox` with a callback gives 1 for the first button and 0 for the second; the window's `ask` hides it. Anything that would open a dialog in a check goes through `ask` / `reportError`.
- Shift means "add to the selection" and "drag finely". Which one is known only at mouse-up, so a Shift-press on a selected note starts a drag and removes the note on release if nothing moved
  (`Drag::toggleOff`). Doing it on press made a fine drag of a selected note impossible.
- Mouse positions are whole pixels: a drag of half a row cannot be exactly half a semitone. Tests allow for it.
- A slider with a step rounds what it is given: the SHIFT knob shows whole cents, so `shiftKnob.getValue()` is within half a cent of the note's shift.
- `AudioTransportSource` stops itself at the end of the source and resamples to the device; `Playback` keeps its own position (`Playback::position()`), which is what the display and the clock read.
- Screenshots need no display (`createComponentSnapshot`); a running app cannot be captured in the sandbox this was written in.
