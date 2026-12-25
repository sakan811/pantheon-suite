// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The automation lane, and a MIDI clip made, edited and resized in the arrangement and the piano roll ([48] and [49] of section 42).

#include "../WindowSupport.h"

// [48] Automation lane UI: toggle AUTO, add/drag/delete point via ArrangeView & Editor, target switch, undo/redo, paint
void checkAutomationLane()
{
    const auto dir48 = tempFolder().getChildFile ("automation-ui");
    dir48.deleteRecursively();
    dir48.createDirectory();
    auto w = makeWindow (true, dir48.getChildFile ("settings.xml"));
    w->addTracks ({ makeWav ("auto-ui.wav", 48000).getFullPathName() });
    w->refreshNow();

    auto* autoBtn = w->arrange.automationButton (0);
    auto* targetBtn = w->arrange.autoTargetButton (0);
    test::check (autoBtn != nullptr && targetBtn != nullptr, "track header exposes AUTO and target buttons");
    test::check (! w->session.tracks[0]->showAutomation && w->arrange.autoLaneBounds (0).isEmpty(),
                 "automation lane is hidden by default");

    press (*autoBtn);
    w->refreshNow();
    const auto autoRect = w->arrange.autoLaneBounds (0);
    test::check (w->session.tracks[0]->showAutomation
                 && autoRect.getHeight() == ArrangeView::kAutoLaneHeight
                 && targetBtn->isVisible(),
                 "toggling AUTO expands the track header/lane and shows target selector");

    // Click in the automation lane to add a point, drag it, and release (1 gesture step)
    w->editor.setSnap (false);
    const auto clickPos = autoRect.getCentre();
    w->arrange.mouseDown (mouseAt (w->arrange, clickPos));
    w->arrange.mouseDrag (mouseAt (w->arrange, clickPos + juce::Point<int> (40, -10)));
    w->arrange.mouseUp (mouseAt (w->arrange, clickPos + juce::Point<int> (40, -10)));
    test::check (w->session.tracks[0]->automation.size() == 1
                 && w->session.tracks[0]->automation[0].points.size() == 1,
                 "clicking and dragging in the automation lane adds and moves one point");
    const auto addedPt = w->session.tracks[0]->automation[0].points[0];
    test::check (addedPt.sample > 0 && addedPt.value > 0.5f,
                 "dragged automation point reflects new x/y position");

    // Undo removes the added+dragged point in one step; redo brings it back
    test::check (w->editor.undo()
                 && (w->session.tracks[0]->automation.empty()
                     || w->session.tracks[0]->automation[0].points.empty()),
                 "undo removes the automation point in one step");
    test::check (w->editor.redo()
                 && !w->session.tracks[0]->automation.empty()
                 && w->session.tracks[0]->automation[0].points.size() == 1,
                 "redo restores the automation point");

    juce::String error;
    test::check (w->editor.setTrackActiveAutoTarget (0, "pan", error), "switch active automation target to pan");
    w->refreshNow();
    test::check (targetBtn->getButtonText() == "PAN", "target button label updates to PAN");

    test::check (w->editor.deleteAutomationPoint (0, "volume", 0, error)
                 && w->session.tracks[0]->automation[0].points.empty(),
                 "deleteAutomationPoint removes point");
    test::check (w->editor.undo() && w->session.tracks[0]->automation[0].points.size() == 1,
                 "undo restores deleted point");

    const auto img = w->arrange.createComponentSnapshot (w->arrange.getLocalBounds());
    test::check (img.isValid() && img.getWidth() == w->arrange.getWidth(),
                 "painting ArrangeView with expanded automation lane succeeds");
}

// [49] MIDI track, MIDI clip in ArrangeView, PianoRollView & Velocity Lane UI, quantize, undo/redo, and split layout
void checkMidiClipAndPianoRoll()
{
    const auto dir49 = tempFolder().getChildFile ("piano-roll-ui");
    dir49.deleteRecursively();
    dir49.createDirectory();
    auto w = makeWindow (true, dir49.getChildFile ("settings.xml"));
    layoutCheck (*w, "with + MIDI button");

    press (w->addMidiButton);
    test::check (w->session.tracks.size() == 1
                 && w->session.tracks[0]->isMidi
                 && w->session.tracks[0]->synth != nullptr
                 && w->session.sampleRate == 44100.0,
                 "+ MIDI adds a MIDI track with BasicSynth and sets sampleRate when unset");

    // Create MIDI clip via ArrangeView lane menu action ("Create MIDI clip" = 2)
    w->arrange.openLaneActionForTest (0, 0, 2);
    w->refreshNow();
    test::check (w->session.tracks[0]->midiClips.size() == 1
                 && w->arrange.selectedMidi.valid()
                 && w->arrange.selectedMidi.track == 0
                 && w->arrange.selectedMidi.clip == 0,
                 "Create MIDI clip adds a MIDI clip on the track and selects it");

    const auto mcBounds = w->arrange.midiClipBounds ({ 0, 0 });
    test::check (! mcBounds.isEmpty() && mcBounds.getWidth() > 20, "MIDI clip has valid ArrangeView bounds");

    // Double-click MIDI clip to open PianoRollView
    const int fullArrangeH = w->arrange.getHeight();
    test::check (! w->pianoRoll.isVisible(), "PianoRollView is hidden before opening a MIDI clip");
    w->arrange.mouseDoubleClick (mouseAt (w->arrange, mcBounds.getCentre()));
    test::check (w->pianoRoll.isVisible()
                 && w->pianoRoll.target().track == 0
                 && w->pianoRoll.target().clip == 0,
                 "double-clicking MIDI clip opens PianoRollView targeting that clip");
    test::check (w->arrange.getHeight() < fullArrangeH
                 && w->pianoRoll.getHeight() > 100
                 && w->pianoRoll.getY() > w->arrange.getBottom()
                 && inside (w->arrange, *w) && inside (w->pianoRoll, *w),
                 "MainComponent splits body between ArrangeView (~58%) and PianoRollView (~42%)");

    // Double-click empty grid in PianoRollView to add a note
    const auto grid = w->pianoRoll.noteGridBoundsForTest();
    const auto keyC4 = w->pianoRoll.pianoKeyCenterForTest (60);
    const juce::Point<int> addPt { grid.getX() + 10, keyC4.y };
    w->pianoRoll.mouseDoubleClick (mouseAtComp (w->pianoRoll, addPt));
    test::check (w->session.tracks[0]->midiClips[0].notes.size() == 1,
                 "double-click on empty grid adds a MIDI note");
    {
        const auto& n0 = w->session.tracks[0]->midiClips[0].notes[0];
        test::check (std::abs (n0.startBeat - 0.0) < 1e-6 && n0.pitch == 60 && n0.velocity == 100,
                     "added note is snapped to beat 0, pitch 60, velocity 100");
    }

    // Add a second note via helper and test Shift+click multi-select + Escape
    w->pianoRoll.addNoteForTest (2.0, 1.0, 64, 90);
    test::check (w->session.tracks[0]->midiClips[0].notes.size() == 2, "second note added");
    const auto nb0 = w->pianoRoll.noteBoundsForTest (0);
    const auto nb1 = w->pianoRoll.noteBoundsForTest (1);
    test::check (! nb0.isEmpty() && ! nb1.isEmpty(), "both notes have visible bounds");
    w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, nb0.getCentre()));
    w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, nb0.getCentre()));
    w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, nb1.getCentre(), juce::ModifierKeys::shiftModifier));
    w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, nb1.getCentre(), juce::ModifierKeys::shiftModifier));
    test::check (w->pianoRoll.selectedNotesCountForTest() == 2, "Shift+click toggles multi-selection");

    // Shift+click on selected note 1 deselects it without moving it
    const double note1BeatBefore = w->session.tracks[0]->midiClips[0].notes[1].startBeat;
    const int note1PitchBefore = w->session.tracks[0]->midiClips[0].notes[1].pitch;
    const auto nb1Center = nb1.getCentre();
    w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, nb1Center, juce::ModifierKeys::shiftModifier));
    w->pianoRoll.mouseDrag (mouseAtComp (w->pianoRoll, nb1Center + juce::Point<int> (80, -2 * PianoRollView::kRowHeight), juce::ModifierKeys::shiftModifier));
    w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, nb1Center + juce::Point<int> (80, -2 * PianoRollView::kRowHeight), juce::ModifierKeys::shiftModifier));
    test::check (w->pianoRoll.selectedNotesCountForTest() == 1
                 && std::abs (w->session.tracks[0]->midiClips[0].notes[1].startBeat - note1BeatBefore) < 1e-6
                 && w->session.tracks[0]->midiClips[0].notes[1].pitch == note1PitchBefore,
                 "Shift+clicking a selected note deselects it without moving it");

    // Drag note 0 body right by 1 beat (+80 px) and up by 2 semitones (-2 * kRowHeight)
    const auto nb0Center = nb0.getCentre();
    const auto dragTo = nb0Center + juce::Point<int> (80, -2 * PianoRollView::kRowHeight);
    w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, nb0Center));
    w->pianoRoll.mouseDrag (mouseAtComp (w->pianoRoll, dragTo));
    w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, dragTo));
    test::check (std::abs (w->session.tracks[0]->midiClips[0].notes[0].startBeat - 1.0) < 1e-6
                 && w->session.tracks[0]->midiClips[0].notes[0].pitch == 62,
                 "dragging note body moves startBeat and pitch as one gesture");
    test::check (w->editor.undo()
                 && std::abs (w->session.tracks[0]->midiClips[0].notes[0].startBeat - 0.0) < 1e-6
                 && w->session.tracks[0]->midiClips[0].notes[0].pitch == 60,
                 "undo reverts note move in one step");
    test::check (w->editor.redo()
                 && std::abs (w->session.tracks[0]->midiClips[0].notes[0].startBeat - 1.0) < 1e-6
                 && w->session.tracks[0]->midiClips[0].notes[0].pitch == 62,
                 "redo restores note move");

    // Resize note 0 right edge (+80 px = +1 beat)
    const auto nb0AfterMove = w->pianoRoll.noteBoundsForTest (0);
    const juce::Point<int> rightEdge { nb0AfterMove.getRight() - 2, nb0AfterMove.getCentreY() };
    w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, rightEdge));
    w->pianoRoll.mouseDrag (mouseAtComp (w->pianoRoll, rightEdge + juce::Point<int> (80, 0)));
    w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, rightEdge + juce::Point<int> (80, 0)));
    test::check (std::abs (w->session.tracks[0]->midiClips[0].notes[0].durationBeats - 2.0) < 1e-6,
                 "dragging note right edge resizes durationBeats");

    // Velocity lane drag: adjust velocity of note 0 near bottom -> low velocity, then undo/redo
    const auto velBounds = w->pianoRoll.velocityLaneBoundsForTest();
    const int stemX = w->pianoRoll.noteBoundsForTest (0).getX();
    const juce::Point<int> velLow { stemX, velBounds.getBottom() - 8 };
    w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, velLow));
    w->pianoRoll.mouseDrag (mouseAtComp (w->pianoRoll, velLow));
    w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, velLow));
    const int newVel = w->session.tracks[0]->midiClips[0].notes[0].velocity;
    test::check (newVel >= 1 && newVel < 40, "velocity lane click/drag lowers note velocity: " + juce::String (newVel));
    test::check (w->editor.undo() && w->session.tracks[0]->midiClips[0].notes[0].velocity == 100, "undo restores note velocity");
    test::check (w->editor.redo() && w->session.tracks[0]->midiClips[0].notes[0].velocity == newVel, "redo restores edited velocity");

    // Grid cycle (1/4 -> 1/8) and Quantize
    press (w->pianoRoll.gridButton);
    test::check (w->session.grid == Grid::Eighth && w->pianoRoll.gridButton.getButtonText() == "1/8",
                 "GRID button cycles from 1/4 to 1/8");
    w->pianoRoll.addNoteForTest (0.37, 0.5, 67, 110);
    press (w->pianoRoll.quantizeButton);
    test::check (std::abs (w->session.tracks[0]->midiClips[0].notes[2].startBeat - 0.5) < 1e-6,
                 "QUANTIZE snaps off-grid note to 1/8 grid (0.5 beat)");
    test::check (w->editor.undo() && std::abs (w->session.tracks[0]->midiClips[0].notes[2].startBeat - 0.37) < 1e-6,
                 "undo reverts quantize");

    // Piano keyboard preview pushes NoteOn/NoteOff to liveMidiFifo
    w->session.liveMidiFifo.clear();
    const auto keyPt = w->pianoRoll.pianoKeyCenterForTest (60);
    w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, keyPt));
    w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, keyPt));
    test::check (w->session.liveMidiFifo.getNumReady() == 2,
                 "clicking piano keyboard pushes NoteOn and NoteOff to liveMidiFifo");

    // Delete key removes selected note
    const auto nb2 = w->pianoRoll.noteBoundsForTest (2);
    w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, nb2.getCentre()));
    w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, nb2.getCentre()));
    test::check (w->pianoRoll.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey))
                 && w->session.tracks[0]->midiClips[0].notes.size() == 2,
                 "Delete key removes selected note in PianoRollView");

    // Pressing Delete in PianoRollView with empty selection does not delete the open MIDI clip
    test::check (w->pianoRoll.selectedNotesCountForTest() == 0, "selectedNotes is empty after deleting note");
    const bool deleteConsumed = w->pianoRoll.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
    if (! deleteConsumed)
        w->keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
    test::check (deleteConsumed && w->session.tracks[0]->midiClips.size() == 1 && w->pianoRoll.isVisible(),
                 "Delete key with empty selection in PianoRollView is consumed without deleting the open MIDI clip");

    // Toolbar -/+ bar length controls & clipEndX handle drag in PianoRollView
    test::check (w->pianoRoll.lengthTextForTest() == "1 bar",
                 "PianoRollView lengthLabel shows '1 bar' initially");
    const juce::int64 initialMidiLen = w->session.tracks[0]->midiClips[0].length;
    press (w->pianoRoll.lengthPlusButton);
    test::check (w->session.tracks[0]->midiClips[0].length == initialMidiLen * 2
                 && w->pianoRoll.lengthTextForTest() == "2 bars",
                 "lengthPlusButton extends MIDI clip by 1 bar and updates lengthLabel");
    press (w->pianoRoll.lengthMinusButton);
    test::check (w->session.tracks[0]->midiClips[0].length == initialMidiLen
                 && w->pianoRoll.lengthTextForTest() == "1 bar",
                 "lengthMinusButton shortens MIDI clip back to 1 bar");
    press (w->pianoRoll.lengthMinusButton);
    test::check (w->session.tracks[0]->midiClips[0].length == initialMidiLen / 4
                 && w->pianoRoll.lengthTextForTest() == "0.25 bars",
                 "lengthMinusButton at 1 bar clamps down to 1 beat (0.25 bars)");
    test::check (w->editor.undo() && w->session.tracks[0]->midiClips[0].length == initialMidiLen,
                 "undo restores MIDI clip length after lengthMinusButton");
    w->pianoRoll.refresh();

    {
        const int endX = w->pianoRoll.clipEndXForTest();
        const juce::Point<int> clipHandle { endX, grid.getY() + 8 };
        w->pianoRoll.mouseMove (mouseAtComp (w->pianoRoll, clipHandle));
        test::check (w->pianoRoll.getMouseCursor() == juce::MouseCursor::LeftRightResizeCursor,
                     "PianoRollView shows LeftRightResizeCursor over clipEndX handle");
        w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, clipHandle));
        w->pianoRoll.mouseDrag (mouseAtComp (w->pianoRoll, clipHandle + juce::Point<int> (160, 0)));
        w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, clipHandle + juce::Point<int> (160, 0)));
        test::check (w->session.tracks[0]->midiClips[0].length > initialMidiLen
                     && w->pianoRoll.lengthTextForTest() == "1.5 bars",
                     "dragging clipEndX handle resizes MIDI clip to 1.5 bars");
        test::check (w->editor.undo() && w->session.tracks[0]->midiClips[0].length == initialMidiLen,
                     "undo reverts PianoRollView clipEndX drag");
        w->pianoRoll.refresh();
    }

    // Draggable splitterBar in MainComponent resizes ArrangeView / PianoRollView split
    {
        const double origRatio = w->bodySplitRatioForTest();
        const int origPianoH = w->pianoRoll.getHeight();
        const int origArrangeH = w->arrange.getHeight();
        const auto sb = w->splitterBoundsForTest();
        test::check (w->splitterBar.isVisible() && ! sb.isEmpty() && sb.getHeight() == 6,
                     "splitterBar is visible in the 6px gap between ArrangeView and PianoRollView");
        const auto center = w->splitterBar.getLocalBounds().getCentre();
        w->splitterBar.mouseDown (mouseAtComp (w->splitterBar, center));
        w->splitterBar.mouseDrag (mouseAtComp (w->splitterBar, center + juce::Point<int> (0, -80)));
        w->splitterBar.mouseUp (mouseAtComp (w->splitterBar, center + juce::Point<int> (0, -80)));
        test::check (w->bodySplitRatioForTest() < origRatio
                     && w->pianoRoll.getHeight() > origPianoH
                     && w->arrange.getHeight() < origArrangeH,
                     "dragging splitterBar up increases PianoRollView height and decreases ArrangeView height");

        w->splitterBar.mouseDown (mouseAtComp (w->splitterBar, center));
        w->splitterBar.mouseDrag (mouseAtComp (w->splitterBar, center + juce::Point<int> (0, -2000)));
        w->splitterBar.mouseUp (mouseAtComp (w->splitterBar, center + juce::Point<int> (0, -2000)));
        test::check (std::abs (w->bodySplitRatioForTest() - 0.20) < 1e-6,
                     "splitterBar drag clamps bodySplitRatio to 0.20 minimum");

        w->splitterBar.mouseDown (mouseAtComp (w->splitterBar, center));
        w->splitterBar.mouseDrag (mouseAtComp (w->splitterBar, center + juce::Point<int> (0, 2000)));
        w->splitterBar.mouseUp (mouseAtComp (w->splitterBar, center + juce::Point<int> (0, 2000)));
        test::check (std::abs (w->bodySplitRatioForTest() - 0.80) < 1e-6,
                     "splitterBar drag clamps bodySplitRatio to 0.80 maximum");
    }

    // Paint ArrangeView (with miniature MIDI note bars) and PianoRollView, plus non-blocking refresh under renderBusy
    const auto arrangeImg = w->arrange.createComponentSnapshot (w->arrange.getLocalBounds());
    const auto pianoImg = w->pianoRoll.createComponentSnapshot (w->pianoRoll.getLocalBounds());
    test::check (arrangeImg.isValid() && pianoImg.isValid(), "ArrangeView and PianoRollView paint cleanly");
    {
        w->session.renderBusy = true;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        w->pianoRoll.refresh();
        const double took = juce::Time::getMillisecondCounterHiRes() - t0;
        w->session.renderBusy = false;
        test::check (took < 200.0, "PianoRollView::refresh is non-blocking when renderRunning() is true");
    }

    // Seam 2: toolbar Scale/Tools buttons, marquee selection, multi-note drag + audition, shortcuts, playhead, scale & tools
    {
        // Restore enough PianoRoll height for grid interaction after the splitter clamp test
        const auto sbCenter = w->splitterBar.getLocalBounds().getCentre();
        w->splitterBar.mouseDown (mouseAtComp (w->splitterBar, sbCenter));
        w->splitterBar.mouseDrag (mouseAtComp (w->splitterBar, sbCenter + juce::Point<int> (0, -220)));
        w->splitterBar.mouseUp (mouseAtComp (w->splitterBar, sbCenter + juce::Point<int> (0, -220)));

        test::check (w->pianoRoll.scaleButton.isVisible() && w->pianoRoll.toolsButton.isVisible()
                     && inside (w->pianoRoll.scaleButton, w->pianoRoll)
                     && inside (w->pianoRoll.toolsButton, w->pianoRoll)
                     && ! w->pianoRoll.scaleButton.getBounds().intersects (w->pianoRoll.toolsButton.getBounds())
                     && ! w->pianoRoll.toolsButton.getBounds().intersects (w->pianoRoll.lengthMinusButton.getBounds()),
                     "Scale and Tools buttons sit cleanly in PianoRollView toolbar");

        // Marquee box selection selects both notes
        w->pianoRoll.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
        test::check (w->pianoRoll.selectedNotesCountForTest() == 0, "Escape clears selection before marquee");
        const auto gBounds = w->pianoRoll.noteGridBoundsForTest();
        const auto r0 = w->pianoRoll.noteBoundsForTest (0);
        const auto r1 = w->pianoRoll.noteBoundsForTest (1);
        const juce::Point<int> mStart { gBounds.getX() + 10, juce::jmax (gBounds.getY() + 2, juce::jmin (r0.getY(), r1.getY()) - 6) };
        const juce::Point<int> mEnd { juce::jmax (r0.getRight(), r1.getRight()) + 10,
                                       juce::jmin (gBounds.getBottom() - 2, juce::jmax (r0.getBottom(), r1.getBottom()) + 6) };
        w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, mStart));
        w->pianoRoll.mouseDrag (mouseAtComp (w->pianoRoll, mEnd));
        w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, mEnd));
        test::check (w->pianoRoll.selectedNotesCountForTest() == 2,
                     "marquee box selection selects both notes");

        // Multi-note drag moves all selected notes together, auditions pitch changes, and undoes in one gesture
        const double b0Before = w->session.tracks[0]->midiClips[0].notes[0].startBeat;
        const int p0Before = w->session.tracks[0]->midiClips[0].notes[0].pitch;
        const double b1Before = w->session.tracks[0]->midiClips[0].notes[1].startBeat;
        const int p1Before = w->session.tracks[0]->midiClips[0].notes[1].pitch;
        w->session.liveMidiFifo.clear();
        const auto dragStart = r0.getCentre();
        const auto dragEnd = dragStart + juce::Point<int> (40, -PianoRollView::kRowHeight);
        w->pianoRoll.mouseDown (mouseAtComp (w->pianoRoll, dragStart));
        w->pianoRoll.mouseDrag (mouseAtComp (w->pianoRoll, dragEnd));
        w->pianoRoll.mouseUp (mouseAtComp (w->pianoRoll, dragEnd));
        test::check (std::abs (w->session.tracks[0]->midiClips[0].notes[0].startBeat - (b0Before + 0.5)) < 1e-6
                     && w->session.tracks[0]->midiClips[0].notes[0].pitch == p0Before + 1
                     && std::abs (w->session.tracks[0]->midiClips[0].notes[1].startBeat - (b1Before + 0.5)) < 1e-6
                     && w->session.tracks[0]->midiClips[0].notes[1].pitch == p1Before + 1,
                     "multi-note drag moves all selected notes together");
        test::check (w->session.liveMidiFifo.getNumReady() >= 3,
                     "note click and pitch drag push audition NoteOn/NoteOff events to liveMidiFifo");
        test::check (w->editor.undo()
                     && std::abs (w->session.tracks[0]->midiClips[0].notes[0].startBeat - b0Before) < 1e-6
                     && w->session.tracks[0]->midiClips[0].notes[0].pitch == p0Before
                     && std::abs (w->session.tracks[0]->midiClips[0].notes[1].startBeat - b1Before) < 1e-6
                     && w->session.tracks[0]->midiClips[0].notes[1].pitch == p1Before,
                     "undo reverts multi-note drag in one step");

        // Cmd+A selects all notes, Cmd+D duplicates selected notes
        w->pianoRoll.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
        test::check (w->pianoRoll.keyPressed (juce::KeyPress ('a', cmd(), 'a'))
                     && w->pianoRoll.selectedNotesCountForTest() == 2,
                     "Cmd+A selects all notes");
        test::check (w->pianoRoll.keyPressed (juce::KeyPress ('d', cmd(), 'd'))
                     && w->session.tracks[0]->midiClips[0].notes.size() == 4
                     && w->pianoRoll.selectedNotesCountForTest() == 2,
                     "Cmd+D duplicates selected notes and selects the duplicates");
        test::check (w->editor.undo() && w->session.tracks[0]->midiClips[0].notes.size() == 2,
                     "undo reverts Cmd+D duplicate");
        w->pianoRoll.refresh();

        // Arrow keys Up/Right transpose and nudge selected notes
        test::check (w->pianoRoll.keyPressed (juce::KeyPress ('a', cmd(), 'a'))
                     && w->pianoRoll.selectedNotesCountForTest() == 2,
                     "Cmd+A re-selects both notes");
        test::check (w->pianoRoll.keyPressed (juce::KeyPress (juce::KeyPress::upKey))
                     && w->session.tracks[0]->midiClips[0].notes[0].pitch == p0Before + 1
                     && w->session.tracks[0]->midiClips[0].notes[1].pitch == p1Before + 1,
                     "Up arrow transposes selected notes up 1 semitone");
        test::check (w->pianoRoll.keyPressed (juce::KeyPress (juce::KeyPress::rightKey))
                     && std::abs (w->session.tracks[0]->midiClips[0].notes[0].startBeat - (b0Before + 0.5)) < 1e-6
                     && std::abs (w->session.tracks[0]->midiClips[0].notes[1].startBeat - (b1Before + 0.5)) < 1e-6,
                     "Right arrow nudges selected notes forward by grid step");
        test::check (w->editor.undo() && w->editor.undo()
                     && std::abs (w->session.tracks[0]->midiClips[0].notes[0].startBeat - b0Before) < 1e-6
                     && w->session.tracks[0]->midiClips[0].notes[0].pitch == p0Before,
                     "undo reverts arrow nudge and transpose");
        w->pianoRoll.refresh();

        // Playhead line renders cleanly when inside the clip
        w->seek ((juce::int64) std::llround (w->session.tempo.beatsToSamples (1.5)));
        test::check (w->pianoRoll.playhead > 0.0, "seek/syncPlayhead updates pianoRoll.playhead");
        const auto phImg = w->pianoRoll.createComponentSnapshot (w->pianoRoll.getLocalBounds());
        test::check (phImg.isValid(), "PianoRollView with active playhead renders cleanly");

        // Scale highlighting and Tools menu actions
        w->pianoRoll.setScaleForTest (1);
        test::check (w->pianoRoll.activeScaleForTest() == 1
                     && w->pianoRoll.scaleButton.getButtonText() == "C Major"
                     && w->pianoRoll.createComponentSnapshot (w->pianoRoll.getLocalBounds()).isValid(),
                     "Scale highlighting renders cleanly when active");
        w->pianoRoll.setScaleForTest (0);
        test::check (w->pianoRoll.scaleButton.getButtonText() == "Scale", "Scale Off restores button label");

        w->pianoRoll.runToolsActionForTest (5); // Transpose +1 Oct
        test::check (w->session.tracks[0]->midiClips[0].notes[0].pitch == p0Before + 12,
                     "Tools Transpose +1 Oct shifts pitch by +12");
        test::check (w->editor.undo() && w->session.tracks[0]->midiClips[0].notes[0].pitch == p0Before,
                     "undo reverts Tools Transpose +1 Oct");
    }

    // Close button hides PianoRollView and restores full ArrangeView height
    press (w->pianoRoll.closeButton);
    test::check (! w->pianoRoll.isVisible() && ! w->splitterBar.isVisible() && w->arrange.getHeight() == fullArrangeH,
                 "Close button hides PianoRollView, hides splitterBar, and restores ArrangeView height");

    // Resizing MIDI clip via ArrangeView right-edge drag (and undo)
    {
        w->refreshNow();
        const auto mcR = w->arrange.midiClipBounds ({ 0, 0 });
        const juce::int64 lenBefore = w->session.tracks[0]->midiClips[0].length;
        const juce::Point<int> rightEdgePt { mcR.getRight() - 2, mcR.getCentreY() };
        w->arrange.mouseMove (mouseAt (w->arrange, rightEdgePt));
        test::check (w->arrange.getMouseCursor() == juce::MouseCursor::LeftRightResizeCursor,
                     "ArrangeView shows LeftRightResizeCursor on MIDI clip right edge");
        w->arrange.mouseDown (mouseAt (w->arrange, rightEdgePt));
        w->arrange.mouseDrag (mouseAt (w->arrange, rightEdgePt + juce::Point<int> (160, 0)));
        w->arrange.mouseUp (mouseAt (w->arrange, rightEdgePt + juce::Point<int> (160, 0)));
        test::check (w->session.tracks[0]->midiClips[0].length > lenBefore,
                     "dragging MIDI clip right edge in ArrangeView resizes clip length");
        test::check (w->editor.undo() && w->session.tracks[0]->midiClips[0].length == lenBefore,
                     "undo reverts ArrangeView MIDI clip right-edge resize");
    }
}
