// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The piano roll: staying on its clip, step patterns, controller lanes, selections and the clipboard.

#include "../WindowSupport.h"

void section69d()
{
    std::printf ("[69d] The piano roll stays on its clip: another clip deleted, undone, moved or the clip moved to another track; it closes when its clip is gone\n");
    {
        auto w = makeWindow();
        juce::String error;
        auto& ed = w->editor;
        auto& pr = w->pianoRoll;
        ed.addMidiTrack ("Keys");
        ed.addMidiTrack ("Other");
        const char* names[] { "One", "Two", "Three" };
        for (int i = 0; i < 3; ++i)
        {
            ed.addMidiClip (0, i * 96000, 96000, names[i], error);
            ed.addMidiNote (0, i, 0.0, 1.0, 60 + i, 100, 1, error);
        }
        const auto clipNamed = [&] (const char* name) -> const MidiClip*
        {
            for (auto& t : w->session.tracks)
                for (auto& c : t->midiClips)
                    if (c.name == name) return &c;
            return nullptr;
        };
        const auto openOn = [&] () -> juce::String
        {
            const auto ref = pr.target();
            if (! pr.isVisible() || ! ref.valid()) return "closed";
            return w->session.tracks[(size_t) ref.track]->midiClips[(size_t) ref.clip].name;
        };
        w->refreshNow();
        w->arrange.onOpenMidiClip ({ 0, 1 });
        pr.keyPressed (juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0));
        test::check (openOn() == "Two" && pr.selectedNotesCountForTest() == 1, "the roll is open on Two with its note selected");

        ed.deleteMidiClip (0, 0, error);
        w->arrange.onStructure();
        test::check (openOn() == "Two" && pr.selectedNotesCountForTest() == 1, "One deleted: the roll and its selection stay on Two (it is on " + openOn() + ")");
        pr.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        test::check (clipNamed ("Two")->notes.empty() && clipNamed ("Three")->notes.size() == 1, "Backspace then deletes the note of Two, not of Three");
        w->undoEdit();
        w->undoEdit();
        test::check (clipNamed ("One") != nullptr && openOn() == "Two", "the UNDO that brings One back leaves it on Two (it is on " + openOn() + ")");
        w->redoEdit();
        test::check (clipNamed ("One") == nullptr && openOn() == "Two", "and so does its REDO");
        w->undoEdit();

        // a structural step reads the whole session back from XML: the clips it did not change are the same clips
        ed.addEmptyTrack ("Audio");
        w->refreshNow();
        w->undoEdit();
        test::check (w->session.tracks.size() == 2 && openOn() == "Two", "the UNDO of a new track leaves the roll open on Two (it is on " + openOn() + ")");

        // a copy is another clip: with the original gone the roll closes instead of going on in the copy
        const auto copy = ed.duplicateMidiClip (0, 1, error);
        ed.copyClip ({ 0, 1, true }, error);
        ed.pasteClip (0, 960000, error);
        w->refreshNow();
        ed.moveMidiClipToTrack (0, 1, 1, 0, error);
        w->arrange.onStructure();
        test::check (copy.valid() && openOn() == "Two" && pr.target().track == 1, "Two moved to the other track: the roll follows it there");
        ed.deleteMidiClip (1, 0, error);
        w->arrange.onStructure();
        test::check (openOn() == "closed" && ! pr.target().valid(), "Two deleted, a duplicate and a pasted copy of it left: the roll closes (it is on " + openOn() + ")");
        w->arrange.onOpenMidiClip ({ 0, 0 });
        ed.deleteMidiClip (0, 0, error);
        w->arrange.onStructure();
        test::check (openOn() == "closed", "the open clip deleted with others after it: the roll closes (it is on " + openOn() + ")");

        // an edit made before the roll was drawn again goes to its clip too
        const auto pitchOf = [&] (int track, int clip) { return w->session.tracks[(size_t) track]->midiClips[(size_t) clip].notes[0].pitch; };
        const auto withNote = [&] (int track, juce::int64 start, const char* name, double beat, int pitch)
        {
            const auto ref = ed.addMidiClip (track, start, 96000, name, error);
            ed.addMidiNote (track, ref.clip, beat, 1.0, pitch, 100, 1, error);
            return ref;
        };
        const int a = ed.addMidiTrack ("A"), b = ed.addMidiTrack ("B");
        withNote (b, 0, "First", 0.0, 50);
        withNote (b, 96000, "Second", 4.0 / 3.0, 60);
        withNote (b, 192000, "Third", 0.0, 70);
        w->refreshNow();
        w->arrange.onOpenMidiClip ({ b, 1 });
        pr.keyPressed (juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0));
        ed.deleteMidiClip (b, 0, error);
        pr.keyPressed (juce::KeyPress (juce::KeyPress::upKey));
        test::check (pitchOf (b, 0) == 61 && pitchOf (b, 1) == 70, "Up right after the delete moves the note of Second, not of Third");
        // a start of 4/3 beats does not come back from XML to the last bit, and the clip is still the same one
        ed.addEmptyTrack ("Audio");
        w->undoEdit();
        test::check (openOn() == "Second", "the UNDO of a new track keeps a clip with a triplet note open (it is on " + openOn() + ")");

        // two clips alike on two tracks: the roll stays on the one it was opened on when the other track comes back
        ed.addMidiClip (a, 0, 96000, "Twin", error);
        const auto twin = ed.addMidiClip (b, 0, 96000, "Twin", error);
        w->removeTrack (a);
        w->refreshNow();
        w->arrange.onOpenMidiClip ({ b - 1, twin.clip });
        w->undoEdit();
        test::check (openOn() == "Twin" && pr.target().track == b, test::fmt ("the UNDO that brings the other track back leaves the roll on its own twin (track %d of %d)", pr.target().track, b));

        // a playlist made as a copy: the roll goes on in the copy that plays, and the clips put away are others
        test::check (ed.newPlaylist (b, "Copy", true, error), "(a playlist: " + error + ")");
        w->arrange.onStructure();
        test::check (openOn() == "Twin", "a new playlist that copies the clips leaves the roll open");
        ed.moveMidiClipToTrack (b, twin.clip, a, 0, error);
        ed.switchPlaylist (b, "Playlist 1", error);
        w->arrange.onStructure();
        test::check (openOn() == "Twin" && pr.target().track == a, "the copy moved to another track is the one it follows");
        ed.deleteMidiClip (pr.target().track, pr.target().clip, error);
        w->arrange.onStructure();
        test::check (openOn() == "closed", "and with it deleted the roll closes, though the original plays (it is on " + openOn() + ")");

        // a server batch that makes a clip again as it was changes nothing: the clip's identity is not part of the project
        const int c = ed.addMidiTrack ("Batch");
        ed.addMidiClip (c, 0, 96000, "Again", error);
        bool changed = true;
        const bool ran = ed.runBatch ("Again", [&] (juce::String& e) { return ed.deleteMidiClip (c, 0, e) && ed.addMidiClip (c, 0, 96000, "Again", e).valid(); }, false, changed, error);
        test::check (ran && ! changed, "a batch that deletes a clip and makes the same one again reports no change");
    }
}

void section70()
{
    // [70] Piano roll: Steps... writes a step pattern as notes in one undo step (a refusal adds nothing and says why, the playhead sets the
    // start), and the CTRL lane draws, adds, moves and deletes the shown controller's points, one undo each; the toolbar fits at several sizes
    std::printf ("[70] Piano roll: Steps... (notes from a pattern, one undo step, a refusal changes nothing, the playhead's start) and the CTRL controller lane (add, move, Alt+click delete, one undo each), toolbar layout\n");
    {
        const auto dir70 = tempFolder().getChildFile ("piano-roll-steps");
        dir70.deleteRecursively();
        dir70.createDirectory();
        auto w = makeWindow (true, dir70.getChildFile ("settings.xml"));
        press (w->addMidiButton);
        w->arrange.openLaneActionForTest (0, 0, 2);
        w->refreshNow();
        const auto mcBounds = w->arrange.midiClipBounds ({ 0, 0 });
        w->arrange.mouseDoubleClick (mouseAt (w->arrange, mcBounds.getCentre()));
        auto& pr = w->pianoRoll;
        const auto notesNow = [&] () -> const std::vector<MidiNote>& { return w->session.tracks[0]->midiClips[0].notes; };
        const auto ctlNow = [&] () -> const std::vector<MidiController>& { return w->session.tracks[0]->midiClips[0].controllers; };

        // the toolbar: every visible control inside the piano roll's top bar and over no other one
        const auto toolbarOk = [&] (const char* label)
        {
            juce::Array<juce::Component*> bar { &pr.scaleButton, &pr.stepsButton, &pr.ctrlButton, &pr.toolsButton, &pr.lengthMinusButton, &pr.lengthLabel,
                                                &pr.lengthPlusButton, &pr.snapButton, &pr.gridButton, &pr.quantizeButton, &pr.closeButton };
            if (pr.controllerBox.isVisible()) { bar.add (&pr.controllerBox); bar.add (&pr.moreLanesButton); bar.add (&pr.fewerLanesButton); }
            bool ok = inside (pr.stepsButton, pr) && pr.stepsButton.getBottom() <= PianoRollView::kToolbarHeight && pr.stepsButton.getX() >= 0;
            for (int i = 0; i < bar.size(); ++i)
            {
                ok = ok && inside (*bar[i], pr) && bar[i]->getBottom() <= PianoRollView::kToolbarHeight;
                for (int j = i + 1; j < bar.size(); ++j)
                    ok = ok && ! bar[i]->getBounds().intersects (bar[j]->getBounds());
            }
            test::check (ok, juce::String ("Steps... and the toolbar controls are inside the top bar and overlap none (") + label + ")");
        };
        toolbarOk ("CTRL hidden");

        // Steps: the seam answers the dialog; the grid is 1/4 and the pattern is a bar of kick hits on C2
        pr.chooseSteps = [] (PianoRollView::StepDialog& d)
        {
            d.pitch = "C2";
            d.pattern = "xxxx";   // one character is one step: four hits on the quarter grid are beats 0 to 3
            d.gridIndex = 0;
            return true;
        };
        pr.playhead = 0.0;
        gErrors.clear();
        press (pr.stepsButton);
        juce::String seen;
        for (const auto& n : notesNow()) seen << juce::String (n.startBeat, 3) << "/" << juce::String (n.durationBeats, 3) << "/" << juce::String (n.pitch) << "/" << juce::String (n.velocity) << " ";
        test::check (notesNow().size() == 4 && std::abs (notesNow()[0].startBeat) < 1e-9 && std::abs (notesNow()[1].startBeat - 1.0) < 1e-9
                     && std::abs (notesNow()[2].startBeat - 2.0) < 1e-9 && std::abs (notesNow()[3].startBeat - 3.0) < 1e-9
                     && notesNow()[0].pitch == 36 && std::abs (notesNow()[0].durationBeats - 0.5) < 1e-9 && notesNow()[0].velocity == 100,
                     "Steps 'xxxx' on C2 with 1/4: four notes at beats 0, 1, 2, 3, pitch 36, half a beat long (start/dur/pitch/vel: " + seen.toStdString() + ")");
        test::check (pr.selectedNotesCountForTest() == 4, "the notes written by Steps are selected");
        test::check (w->editor.undoLabel() == "Add MIDI notes" && w->editor.undo() && notesNow().empty(), "one undo removes all four notes");
        test::check (w->editor.redo() && notesNow().size() == 4, "redo writes them again");
        w->editor.undo();

        // a refusal: nothing added, the reason shown
        pr.chooseSteps = [] (PianoRollView::StepDialog& d)
        {
            d.pitch = "C2";
            d.pattern = "x.q.";
            d.gridIndex = 0;
            return true;
        };
        const auto labelBefore = w->editor.undoLabel();
        press (pr.stepsButton);
        test::check (notesNow().empty() && w->editor.undoLabel() == labelBefore && ! gErrors.empty() && gErrors.back().contains ("step 2"),
                     "a pattern with 'q' is refused with its step shown and nothing added: " + (gErrors.empty() ? juce::String() : gErrors.back()));
        pr.chooseSteps = [] (PianoRollView::StepDialog& d)
        {
            d.pitch = "C2";
            d.pattern = "x.x.";
            d.gridIndex = 0;
            d.repeat = "2x";   // not a whole number: refused, nothing added
            return true;
        };
        gErrors.clear();
        press (pr.stepsButton);
        test::check (notesNow().empty() && ! gErrors.empty() && gErrors.back().contains ("'repeat'"), "a repeat that is not a whole number is refused with nothing added");

        // the playhead sets the start: two beats in, the pattern 'x.x.' on 1/4 lands at beats 2 and 4
        const double clipStartBeat = w->session.tempo.samplesToBeats ((double) w->session.tracks[0]->midiClips[0].start);
        pr.playhead = (double) w->session.tempo.beatsToSamples (clipStartBeat + 2.0);
        pr.chooseSteps = [] (PianoRollView::StepDialog& d)
        {
            d.pitch = "60";
            d.pattern = "x.x.";
            d.gridIndex = 0;
            return true;
        };
        pr.stepsButton.onClick();   // not press(): a tick of the window's timer in its message loop would put the playhead back to the transport's
        test::check (notesNow().size() == 2 && std::abs (notesNow()[0].startBeat - 2.0) < 1e-6 && std::abs (notesNow()[1].startBeat - 4.0) < 1e-6 && notesNow()[0].pitch == 60,
                     "with the playhead at beat 2 the steps start there (beats 2 and 4, pitch 60 by number)");
        w->editor.undo();
        pr.playhead = 0.0;

        // CTRL: the lane takes its height out of the grid, under the velocity lane
        press (pr.ctrlButton);
        const auto lane = pr.controllerLaneBoundsForTest();
        test::check (pr.controllerLaneShownForTest() && lane.getHeight() == PianoRollView::kControllerHeight && lane.getBottom() == pr.getHeight()
                     && pr.velocityLaneBoundsForTest().getBottom() == lane.getY() && pr.noteGridBoundsForTest().getBottom() <= pr.velocityLaneBoundsForTest().getY()
                     && pr.controllerBox.isVisible(),
                     "CTRL shows the controller lane under the velocity lane, which takes the height from the grid");
        toolbarOk ("CTRL shown");

        // a click on empty space adds a sustain point at the snapped beat, its value from the height
        const auto at = [&] (double beat, int value) { return pr.controllerPositionForTest (beat, value); };
        pr.mouseDown (mouseAtComp (pr, at (2.0, 64)));
        pr.mouseUp (mouseAtComp (pr, at (2.0, 64)));
        test::check (ctlNow().size() == 1 && ctlNow()[0].kind == MidiController::Kind::Cc && ctlNow()[0].number == 64 && std::abs (ctlNow()[0].beat - 2.0) < 1e-6
                     && std::abs (ctlNow()[0].value - 64) <= 1,
                     "a click in the lane adds a sustain point at beat 2, value 64 (" + juce::String (ctlNow().empty() ? -1 : ctlNow()[0].value) + ")");
        test::check (w->editor.undoLabel() == "Add MIDI controller" && w->editor.undo() && ctlNow().empty() && w->editor.redo() && ctlNow().size() == 1,
                     "that point is one undo step, and redo puts it back");

        // a drag moves the point in beat and value: one undo step
        const auto p0 = pr.controllerPointCentreForTest (0);
        pr.mouseDown (mouseAtComp (pr, p0));
        pr.mouseDrag (mouseAtComp (pr, at (3.0, 100)));
        pr.mouseUp (mouseAtComp (pr, at (3.0, 100)));
        test::check (ctlNow().size() == 1 && std::abs (ctlNow()[0].beat - 3.0) < 1e-6 && std::abs (ctlNow()[0].value - 100) <= 1,
                     "a drag moves the point to beat 3, value 100 (" + juce::String (ctlNow()[0].value) + ")");
        test::check (w->editor.undoLabel() == "Move MIDI controller" && w->editor.undo() && std::abs (ctlNow()[0].beat - 2.0) < 1e-6,
                     "one undo puts the point back at beat 2");
        w->editor.redo();

        // a second point, then Alt+click deletes the one under the pointer: one undo step
        pr.mouseDown (mouseAtComp (pr, at (1.0, 30)));
        pr.mouseUp (mouseAtComp (pr, at (1.0, 30)));
        test::check (ctlNow().size() == 2, "a second point is added at beat 1");
        const auto victim = pr.controllerPointCentreForTest (0);
        pr.mouseDown (mouseAtComp (pr, victim, juce::ModifierKeys::altModifier));
        pr.mouseUp (mouseAtComp (pr, victim, juce::ModifierKeys::altModifier));
        test::check (ctlNow().size() == 1 && std::abs (ctlNow()[0].beat - 3.0) < 1e-6 && ctlNow()[0].value > 90 && w->editor.undoLabel() == "Delete MIDI controller",
                     "Alt+click deletes the point at beat 1 (the dragged point at beat 3 stays) and is one step");
        test::check (w->editor.undo() && ctlNow().size() == 2, "one undo brings the deleted point back");

        // layouts at several sizes: the toolbar and the lane fit
        for (const auto size : { juce::Point<int> (1280, 800), juce::Point<int> (1100, 760), juce::Point<int> (1600, 900) })
        {
            w->setSize (size.x, size.y);
            w->resized();
            w->pianoRoll.resized();
            toolbarOk ("resized");
            test::check (w->pianoRoll.getLocalBounds().contains (w->pianoRoll.controllerLaneBoundsForTest()) && w->pianoRoll.velocityLaneBoundsForTest().getBottom()
                         <= w->pianoRoll.controllerLaneBoundsForTest().getY(), "the lane and the velocity lane do not overlap at " + juce::String (size.x) + "x" + juce::String (size.y));
        }
        press (pr.ctrlButton);
        test::check (! pr.controllerLaneShownForTest() && pr.controllerLaneBoundsForTest().getHeight() == 0 && ! pr.controllerBox.isVisible(),
                     "CTRL off hides the lane and its combo box, and the grid takes the height back");
    }
}

void section80()
{
    // [80] The piano roll's Cmd+X, and the controller lane's selection of points.
    std::printf ("[80] Piano roll: Cmd+X cuts the selected notes; points of the CTRL lane are selected by a click, Shift+click and Shift+drag, and deleted, copied, cut and pasted; notes and points are never selected together; a render refuses\n");
    {
        juce::String error;
        auto w = makeCleanWindow();
        press (w->addMidiButton);
        const auto sampleAt = [&] (double beat) { return w->session.tempo.beatsToSamples (beat); };
        w->editor.addMidiClip (0, 0, (juce::int64) sampleAt (8.0), "Riff", error);
        w->editor.addMidiNote (0, 0, 1.0, 1.0, 60, 100, error);
        w->editor.addMidiNote (0, 0, 2.0, 0.5, 64, 90, error);
        w->editor.addMidiNote (0, 0, 3.0, 1.0, 67, 80, error);
        w->editor.setGrid (Grid::Quarter);
        w->refreshNow();
        w->arrange.mouseDoubleClick (mouseAt (w->arrange, w->arrange.midiClipBounds ({ 0, 0 }).getCentre()));
        auto& pr = w->pianoRoll;
        const auto notes = [&] () -> const std::vector<MidiNote>& { return w->session.tracks[0]->midiClips[0].notes; };
        const auto points = [&] () -> const std::vector<MidiController>& { return w->session.tracks[0]->midiClips[0].controllers; };
        const auto tidy = [] (double beat) { return std::round (beat * 1.0e6) / 1.0e6; }; // a paste's beat comes from the playhead's sample
        const auto lit = [&] { std::vector<double> beats; for (const auto& c : pr.selectedControllersForTest()) beats.push_back (tidy (c.beat)); std::sort (beats.begin(), beats.end()); return beats; };
        const auto beatsNow = [&] { std::vector<double> beats; for (const auto& c : points()) beats.push_back (tidy (c.beat)); return beats; };
        using Beats = std::vector<double>;
        const auto cmd = [&] (char c) { return pr.keyPressed (juce::KeyPress (c, juce::ModifierKeys::commandModifier, 0)); };
        const auto shift = juce::ModifierKeys (juce::ModifierKeys::shiftModifier);
        const auto click = [&] (juce::Point<int> p, juce::ModifierKeys mods = {}) { pr.mouseDown (mouseAtComp (pr, p, mods)); pr.mouseUp (mouseAtComp (pr, p, mods)); };
        const auto drag = [&] (juce::Point<int> a, juce::Point<int> b, juce::ModifierKeys mods = {}) { pr.mouseDown (mouseAtComp (pr, a, mods)); pr.mouseDrag (mouseAtComp (pr, b, mods)); pr.mouseUp (mouseAtComp (pr, b, mods)); };
        const auto depth = [&] { return w->editor.undoDepthForTest(); };
        pr.playhead = 0.0;

        // Cmd+X on notes
        int before = depth();
        test::check (cmd ('x') && notes().size() == 3 && depth() == before && w->session.tracks[0]->midiClips.size() == 1, "Cmd+X with nothing selected does nothing, to the notes and to the clip");
        click (pr.noteBoundsForTest (0).getCentre());
        click (pr.noteBoundsForTest (1).getCentre(), shift);
        test::check (pr.selectedNotesCountForTest() == 2 && cmd ('x') && notes().size() == 1 && notes()[0].pitch == 67 && pr.selectedNotesCountForTest() == 0, "Cmd+X takes the two selected notes away");
        test::check (depth() == before + 1 && w->editor.undoLabel() == "Cut MIDI notes", "in one undo step");
        pr.playhead = sampleAt (4.0);
        cmd ('v');
        test::check (notes().size() == 3 && tidy (notes()[1].startBeat) == 4.0 && notes()[1].pitch == 60 && tidy (notes()[2].startBeat) == 5.0 && notes()[2].pitch == 64 && notes()[2].velocity == 90, "and Cmd+V puts them at the playhead" + test::fmt (" (%d notes, beat %.3f, rate %.0f)", (int) notes().size(), notes().size() > 1 ? notes()[1].startBeat : -1.0, w->session.sampleRate));
        w->editor.undo();
        w->editor.undo();
        w->refreshNow();
        test::check (notes().size() == 3, "undo brings them back");

        // the points
        w->editor.setMidiControllers (0, 0, { { 1.0, MidiController::Kind::Cc, 64, 100, 1 }, { 2.0, MidiController::Kind::Cc, 64, 20, 1 }, { 3.0, MidiController::Kind::Cc, 64, 110, 1 }, { 2.0, MidiController::Kind::Cc, 1, 60, 1 } }, "Set", error);
        press (pr.ctrlButton);
        w->refreshNow();
        const auto pointAt = [&] (double beat, int value) { return pr.controllerPositionForTest (beat, value); };
        const auto original = beatsNow();
        before = depth();
        const auto unlit = pr.createComponentSnapshot (pr.getLocalBounds());
        click (pointAt (1.0, 100));
        test::check (lit() == Beats { 1.0 } && points().size() == 4 && depth() == before, "a click on a point selects it and changes nothing");
        const auto stem = pointAt (1.0, 100).translated (0, 8);
        const auto lamp = pr.createComponentSnapshot (pr.getLocalBounds()).getPixelAt (stem.x, stem.y);
        test::check (colourDistance (lamp, colours::highlight) < colourDistance (unlit.getPixelAt (stem.x, stem.y), colours::highlight), "and it is drawn as selected");
        click (pointAt (3.0, 110), shift);
        test::check (lit() == Beats { 1.0, 3.0 }, "Shift+click adds one");
        click (pointAt (1.0, 100), shift);
        test::check (lit() == Beats { 3.0 }, "and takes one away");
        click (pointAt (2.0, 20));
        test::check (lit() == Beats { 2.0 }, "a click without Shift selects that one alone");
        click (pointAt (0.2, 60));
        test::check (points().size() == 5 && depth() == before + 1 && w->editor.undoLabel() == "Add MIDI controller", "a click on the empty lane still adds a point");
        w->editor.undo();
        w->refreshNow();
        drag (pointAt (0.6, 60), pointAt (2.4, 60), shift);
        test::check (lit() == Beats { 1.0, 2.0 } && points().size() == 4 && depth() == before, "Shift+drag on the empty lane selects the points of the lane between its ends in time, whatever their value, and adds none");
        test::check (std::all_of (pr.selectedControllersForTest().begin(), pr.selectedControllersForTest().end(), [] (const MidiController& c) { return c.number == 64; }), "a point of another controller is not selected with them");

        // notes and points are not selected together
        click (pr.noteBoundsForTest (0).getCentre());
        test::check (lit().empty() && pr.selectedNotesCountForTest() == 1, "selecting a note lets go of the points");
        click (pointAt (1.0, 100));
        test::check (lit() == Beats { 1.0 } && pr.selectedNotesCountForTest() == 0, "selecting a point lets go of the notes");
        cmd ('a');
        test::check (lit().empty() && pr.selectedNotesCountForTest() == 3, "Cmd+A selects the notes and lets go of the point");
        pr.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));

        // delete
        drag (pointAt (0.6, 60), pointAt (2.4, 60), shift);
        before = depth();
        pr.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        test::check (beatsNow() == Beats { 2.0, 3.0 } && points()[0].number == 1 && notes().size() == 3 && lit().empty() && depth() == before + 1 && w->editor.undoLabel() == "Delete MIDI controllers",
                     "Delete removes the two selected points, no note and no other controller, in one undo step");
        w->editor.undo();
        w->refreshNow();
        test::check (beatsNow() == original, "one undo brings them back");

        // copy, cut, paste
        drag (pointAt (0.6, 60), pointAt (2.4, 60), shift);
        cmd ('c');
        test::check (points().size() == 4 && depth() == before, "Cmd+C changes nothing");
        pr.playhead = sampleAt (4.5);
        cmd ('v');
        test::check (beatsNow() == Beats { 1.0, 2.0, 2.0, 3.0, 4.5, 5.5 } && points()[4].value == 100 && points()[5].value == 20 && points()[4].number == 64 && lit() == Beats { 4.5, 5.5 }
                         && notes().size() == 3 && depth() == before + 1 && w->editor.undoLabel() == "Paste MIDI controllers",
                     "Cmd+V puts the copied points at the playhead, selected, in one undo step");
        cmd ('v');
        test::check (points().size() == 6 && depth() == before + 1, "a second paste at the same place adds nothing on top");
        w->editor.undo();
        w->refreshNow();
        pr.playhead = sampleAt (7.5); // of 8
        cmd ('v');
        test::check (points().size() == 5 && tidy (points().back().beat) == 7.5, "a point that would land past the clip's end is left out");
        w->editor.undo();
        w->refreshNow();
        drag (pointAt (1.6, 60), pointAt (3.4, 60), shift);
        before = depth();
        cmd ('x');
        test::check (beatsNow() == Beats { 1.0, 2.0 } && points()[1].number == 1 && notes().size() == 3 && depth() == before + 1 && w->editor.undoLabel() == "Cut MIDI controllers", "Cmd+X takes the selected points away in one undo step");
        gErrors.clear();
        pr.playhead = sampleAt (4.0);
        pr.controllerBox.setSelectedItemIndex (1, juce::sendNotificationSync);
        cmd ('v');
        test::check (points().size() == 2 && gErrors.size() == 1 && gErrors[0].contains ("Sustain (64)"), "they are not pasted into the lane of another controller, and the message names theirs");
        pr.controllerBox.setSelectedItemIndex (0, juce::sendNotificationSync);
        cmd ('v');
        test::check (beatsNow() == Beats { 1.0, 2.0, 4.0, 5.0 } && points()[2].value == 20 && points()[3].value == 110, "in the sustain lane they are, from the playhead on");
        pr.controllerBox.setSelectedItemIndex (1, juce::sendNotificationSync);
        test::check (lit().empty(), "a change of the lane's controller lets go of points that are no longer drawn");
        pr.controllerBox.setSelectedItemIndex (0, juce::sendNotificationSync);
        w->editor.undo();
        w->editor.undo();
        w->refreshNow();

        // a drag still moves the point pressed, which stays the selected one
        drag (pointAt (2.0, 20), pointAt (5.0, 90));
        test::check (beatsNow() == Beats { 1.0, 2.0, 3.0, 5.0 } && lit() == Beats { 5.0 } && w->editor.undoLabel() == "Move MIDI controller", "a drag moves a point past another, and it stays the selected one");
        w->editor.undo();
        w->refreshNow();
        test::check (lit().empty(), "undo of the move leaves no point selected that is not there");

        // Delete in the middle of a point's drag: what the mouse does next does not bring the point back
        before = depth();
        pr.mouseDown (mouseAtComp (pr, pointAt (1.0, 100)));
        pr.mouseDrag (mouseAtComp (pr, pointAt (1.5, 100)));
        pr.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        const auto afterDelete = beatsNow();
        pr.mouseDrag (mouseAtComp (pr, pointAt (4.0, 100)));
        pr.mouseUp (mouseAtComp (pr, pointAt (4.0, 100)));
        test::check (afterDelete == Beats { 2.0, 2.0, 3.0 } && beatsNow() == afterDelete, "a point deleted while it is dragged stays deleted");
        while (depth() > before) w->editor.undo();
        w->refreshNow();

        // the clip is split while the roll shows it: the numbers of the notes change, the selected notes do not
        // the clip's left edge is trimmed past its first note: the selected note is another number and another beat from the start
        click (pr.noteBoundsForTest (1).getCentre());
        before = depth();
        test::check (w->editor.resizeMidiClipStart (0, 0, (juce::int64) sampleAt (2.0), error) && notes().size() == 2 && notes()[0].pitch == 64, "a trim of the left edge takes the first note away");
        w->refreshNow();
        pr.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        test::check (notes().size() == 1 && notes()[0].pitch == 67, "Delete then takes the note that was selected");
        while (depth() > before) w->editor.undo();
        w->refreshNow();

        press (pr.ctrlButton); // the lane away: the grid is high enough for every note
        w->editor.addMidiNote (0, 0, 5.0, 1.0, 62, 100, error);
        w->editor.addMidiNote (0, 0, 0.0, 0.5, 58, 100, error); // the last in the list, the first in time
        w->refreshNow();
        before = depth();
        click (pr.noteBoundsForTest (3).getCentre());
        click (pr.noteBoundsForTest (1).getCentre(), shift);
        test::check (pr.selectedNotesCountForTest() == 2, "two notes are selected, one on each side of the cut to come");
        const auto pitches = [&] { std::vector<int> all; for (const auto& n : notes()) all.push_back (n.pitch); return all; };
        test::check (w->editor.splitMidiClip (0, 0, (juce::int64) sampleAt (4.5), error).valid() && pitches() == std::vector<int> { 60, 64, 67, 58 }, "a split takes the note after the cut out of the open clip");
        test::check (pr.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey)) && pitches() == std::vector<int> { 60, 67, 58 }, "Delete then takes the selected note that is left, not the one that has the other's number");
        while (depth() > before) w->editor.undo();
        w->editor.undo();
        w->editor.undo();
        w->refreshNow();
        test::check (notes().size() == 3 && beatsNow() == original, "undo brings the clip back");
        press (pr.ctrlButton);

        // during a render, with the lock held as a render holds it
        w->editor.setGrid (Grid::Eighth); // so that a note of a beat can be split at its middle
        w->refreshNow();
        std::atomic<bool> held { false }, release { false }, late { false };
        std::thread holder ([&]
        {
            w->session.renderBusy = true;
            const juce::ScopedLock sl (w->session.lock);
            held = true;
            const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds (20);
            while (! release)
            {
                if (std::chrono::steady_clock::now() > limit) { late = true; break; }
                std::this_thread::sleep_for (std::chrono::milliseconds (2));
            }
            w->session.renderBusy = false;
        });
        while (! held)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        before = depth();
        const auto refuses = [&] (const char* what, const std::function<void()>& act)
        {
            gErrors.clear();
            act();
            test::check (! late && gErrors.size() == 1 && gErrors[0].contains ("render is running"), std::string ("during a render: ") + what + test::fmt (" (%d messages)", (int) gErrors.size()));
        };
        gErrors.clear();
        click (pointAt (1.0, 100));
        click (pointAt (3.0, 110), shift);
        test::check (! late && gErrors.empty() && lit() == Beats { 1.0, 3.0 }, "during a render points are still selected");
        refuses ("Delete of points", [&] { pr.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey)); });
        refuses ("Cmd+X of points", [&] { cmd ('x'); });
        refuses ("Cmd+V of points", [&] { cmd ('v'); });
        refuses ("a drag of a point", [&] { drag (pointAt (1.0, 100), pointAt (4.0, 50)); });
        cmd ('a');
        refuses ("Cmd+X of notes", [&] { cmd ('x'); });
        refuses ("Cmd+D of notes", [&] { cmd ('d'); });
        refuses ("Delete of notes", [&] { pr.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey)); });
        refuses ("the up arrow", [&] { pr.keyPressed (juce::KeyPress (juce::KeyPress::upKey)); });
        refuses ("the right arrow", [&] { pr.keyPressed (juce::KeyPress (juce::KeyPress::rightKey)); });
        press (pr.ctrlButton);
        const auto noteAt = pr.noteBoundsForTest (0).getCentre();
        refuses ("a drag of a note", [&] { drag (noteAt, noteAt.translated (60, 0)); });
        const juce::Point<int> noteEnd { pr.noteBoundsForTest (0).getRight() - 2, noteAt.y };
        refuses ("a drag of a note's end", [&] { drag (noteEnd, noteEnd.translated (60, 0)); });
        refuses ("an Alt+click split of a note", [&] { click (noteAt, juce::ModifierKeys (juce::ModifierKeys::altModifier)); });
        refuses ("a double-click on the empty grid", [&] { pr.mouseDoubleClick (mouseAtComp (pr, noteAt.translated (0, pr.noteBoundsForTest (0).getHeight() * 2))); });
        refuses ("a sweep of the velocity lane", [&] { const auto lane = pr.velocityLaneBoundsForTest(); drag (lane.getCentre(), lane.getCentre().translated (20, 5)); });
        const juce::Point<int> clipEnd { pr.clipEndXForTest(), pr.noteGridBoundsForTest().getY() + 4 };
        refuses ("a drag of the clip's end", [&] { drag (clipEnd, clipEnd.translated (-60, 0)); });
        for (const int action : { 1, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12 })
        {
            pr.runToolsActionForTest (8); // Select All, which a render does not refuse
            refuses (("tool " + std::to_string (action)).c_str(), [&] { pr.runToolsActionForTest (action); });
        }
        gErrors.clear();
        const bool ghosts = pr.isGhostNotesForTest();
        pr.runToolsActionForTest (13);
        test::check (gErrors.empty() && pr.isGhostNotesForTest() != ghosts, "during a render: Ghost Notes, which edits nothing, still works");
        pr.runToolsActionForTest (13);
        refuses ("Snap", [&] { pr.snapButton.onClick(); });
        refuses ("the grid", [&] { pr.gridButton.onClick(); });
        refuses ("Quantize", [&] { pr.quantizeButton.onClick(); });
        refuses ("a shorter clip", [&] { pr.lengthMinusButton.onClick(); });
        refuses ("a longer clip", [&] { pr.lengthPlusButton.onClick(); });
        press (pr.ctrlButton);
        release = true;
        holder.join();
        test::check (depth() == before && notes().size() == 3 && beatsNow() == original, "nothing changed");
        pr.playhead = sampleAt (4.0);
        cmd ('v');
        test::check (points().size() == 6 && notes().size() == 3, "and the refused cuts left the roll's clipboard as it was");
    }
}

void section83()
{
    // [83] The piano roll: several controller lanes, every controller kind, notes selected by rule, and the step grid of the Steps dialog.
    std::printf ("[83] Piano roll: lanes for several controllers at once, pressure and program points, another controller by number, Select Notes By, the grid of the Steps dialog\n");
    {
        using Kind = MidiController::Kind;
        juce::String error;
        const auto dir = tempFolder().getChildFile ("piano-roll-lanes");
        dir.createDirectory();
        auto w = makeWindow (true, dir.getChildFile ("settings.xml"));
        press (w->addMidiButton);
        w->arrange.openLaneActionForTest (0, 0, 2);
        w->refreshNow();
        w->arrange.mouseDoubleClick (mouseAt (w->arrange, w->arrange.midiClipBounds ({ 0, 0 }).getCentre()));
        auto& pr = w->pianoRoll;
        const auto points = [&] () -> const std::vector<MidiController>& { return w->session.tracks[0]->midiClips[0].controllers; };
        const auto notes = [&] () -> const std::vector<MidiNote>& { return w->session.tracks[0]->midiClips[0].notes; };
        const auto click = [&] (juce::Point<int> p) { pr.mouseDown (mouseAtComp (pr, p)); pr.mouseUp (mouseAtComp (pr, p)); };
        w->editor.setMidiControllers (0, 0, { { 1.0, Kind::Cc, 64, 100, 1 }, { 1.0, Kind::Cc, 74, 30, 1 }, { 1.0, Kind::Pressure, 0, 80, 1 } }, "Set", error);
        w->refreshNow();

        // two more lanes: those the clip has points for come first, all three are drawn at once, one under the other
        test::check (! pr.moreLanesButton.isVisible() && ! pr.fewerLanesButton.isVisible(), "the lane buttons are away while CTRL is off");
        press (pr.ctrlButton);
        const int gridBefore = pr.noteGridBoundsForTest().getHeight();
        pr.moreLanesButton.onClick();
        pr.moreLanesButton.onClick();
        const auto lanes = pr.controllerLanes();
        test::check (lanes.size() == 3 && lanes[1] == PianoRollView::LaneControl { Kind::Cc, 74 } && lanes[2] == PianoRollView::LaneControl { Kind::Pressure, 0 } && pr.controllerBox.getText() == "Channel pressure",
                     "+ adds a lane for each controller the clip holds (74, then channel pressure), and the box names the new one");
        bool stacked = pr.controllerLaneBoundsForTest (2).getBottom() == pr.getHeight() && pr.velocityLaneBoundsForTest().getBottom() == pr.controllerLaneBoundsForTest (0).getY();
        for (int i = 0; i < 2; ++i) stacked = stacked && pr.controllerLaneBoundsForTest (i).getBottom() == pr.controllerLaneBoundsForTest (i + 1).getY() && pr.controllerLaneBoundsForTest (i).getHeight() >= 28;
        test::check (stacked && pr.noteGridBoundsForTest().getHeight() < gridBefore && pr.noteGridBoundsForTest().getHeight() >= 2 * PianoRollView::kRowHeight, "the lanes are stacked under the velocity lane, high enough to use, and notes stay in view"
                     + test::fmt (" (roll %d, lane %d, notes %d)", pr.getHeight(), pr.controllerLaneBoundsForTest (0).getHeight(), pr.noteGridBoundsForTest().getHeight()));
        const auto picture = pr.createComponentSnapshot (pr.getLocalBounds());
        w->editor.setMidiControllers (0, 0, {}, "Clear", error);
        w->refreshNow();
        const auto bare = pr.createComponentSnapshot (pr.getLocalBounds());
        int drawn = 0;
        for (int i = 0; i < 3; ++i)
        {
            const auto lane = pr.controllerLaneBoundsForTest (i);
            const int x = pr.controllerPositionForTest (1.0, 0).x, y = lane.getBottom() - 7;
            drawn += picture.getPixelAt (x, y) != bare.getPixelAt (x, y) ? 1 : 0;
        }
        test::check (drawn == 3, "every lane draws its own controller's points (" + juce::String (drawn) + " of 3)");
        w->editor.undo();
        w->refreshNow();

        // a press makes a lane the active one and edits its controller
        click ({ pr.controllerPositionForTest (2.0, 0).x, pr.controllerLaneBoundsForTest (1).getCentreY() });
        test::check (pr.activeLaneForTest() == 1 && points().size() == 4 && points().back().kind == Kind::Cc && points().back().number == 74 && pr.controllerBox.getText() == "Controller 74",
                     "a click in the second lane adds a point of controller 74 and the box follows");
        click ({ pr.controllerPositionForTest (2.0, 0).x, pr.controllerLaneBoundsForTest (2).getCentreY() });
        test::check (points().size() == 5 && points().back().kind == Kind::Pressure && std::abs (pr.controllerPositionForTest (2.0, points().back().value).y - pr.controllerLaneBoundsForTest (2).getCentreY()) <= 1, "and in the third one of channel pressure (" + juce::String (points().size()) + " points, " + juce::String (points().back().value) + ")");
        w->editor.undo();
        w->editor.undo();
        w->refreshNow();
        pr.fewerLanesButton.onClick();
        test::check (pr.controllerLanes().size() == 2 && points().size() == 3, "- takes the lane away and leaves its points");

        // any other control change by its number; a number that is none is refused and the lane stays
        gErrors.clear();
        pr.chooseControllerNumber = [] { return 71; };
        pr.controllerBox.setSelectedId (99, juce::sendNotificationSync);
        test::check (pr.controllerLanes()[1] == PianoRollView::LaneControl { Kind::Cc, 71 } && pr.controllerBox.getText() == "Controller 71", "Other controller... shows the number that is given");
        pr.chooseControllerNumber = [] { return 128; };
        pr.controllerBox.setSelectedId (99, juce::sendNotificationSync);
        test::check (gErrors.size() == 1 && pr.controllerBox.getText() == "Controller 71", "128 is refused and the box goes back");
        gErrors.clear();
        pr.showController ({ Kind::Cc, 64 });
        test::check (pr.activeLaneForTest() == 0 && pr.controllerLanes().size() == 2, "a controller that another lane shows makes that lane the active one");

        // key pressure is for a key: the selected note's
        pr.showController ({ Kind::KeyPressure, 0 });
        const auto keyPoint = pr.controllerPositionForTest (2.0, 90);
        click (keyPoint);
        test::check (gErrors.size() == 1 && points().size() == 3, "a key pressure with no note selected is refused");
        gErrors.clear();
        int first = 0;
        w->editor.addMidiNotes (0, 0, { { 0.0, 1.0, 60, 100, 1 }, { 1.0, 1.0, 64, 40, 1 }, { 2.0, 1.0, 72, 110, 2 }, { 3.0, 1.0, 60, 90, 1 } }, first, error);
        w->refreshNow();

        // Select Notes By...: every filled field must hold
        const auto pick = [&] (PianoRollView::SelectDialog d)
        {
            pr.chooseSelection = [d] (PianoRollView::SelectDialog& out) { out = d; return true; };
            pr.runToolsActionForTest (16);
            return pr.selectedNotesCountForTest();
        };
        PianoRollView::SelectDialog high, loudOne, late, bad, none;
        high.pitchMin = "E4";
        loudOne.velocityMin = "90"; loudOne.channel = "1";
        late.startMin = "1"; late.startMax = "3";
        bad.pitchMin = "H4";
        none.pitchMin = "100";
        test::check (pick (high) == 2 && pick (loudOne) == 2 && pick (late) == 2, "Select Notes By: E4 and up, velocity 90 and up on channel 1, starts from beat 1 to 3");
        test::check (pick (bad) == 2 && pick (none) == 2 && gErrors.size() == 2, "a pitch that is none, and a rule no note meets, say so and leave the selection");
        gErrors.clear();
        pick (high);
        pr.runToolsActionForTest (5);
        test::check (notes()[0].pitch == 60 && notes()[1].pitch == 76 && notes()[2].pitch == 84 && notes()[3].pitch == 60, "a tool then acts on those notes alone");
        w->editor.undo();
        w->refreshNow();
        pick (high);
        click (keyPoint);
        test::check (points().size() == 4 && points().back().kind == Kind::KeyPressure && points().back().number == 64, "a key-pressure point is for the first selected note's key");
        w->editor.undo();
        w->editor.undo();
        w->refreshNow();
        test::check (notes().empty(), "the notes are away again");

        // a drag past another note takes the dragged note's key pressure along and leaves the other's; so does a step in the scale
        {
            w->editor.setMidiControllers (0, 0, { { 0.5, Kind::KeyPressure, 60, 50, 1 }, { 0.6, Kind::KeyPressure, 61, 70, 1 } }, "Set", error);
            w->editor.addMidiNotes (0, 0, { { 0.0, 1.0, 60, 100, 1 }, { 0.0, 1.0, 61, 100, 1 } }, first, error);
            w->refreshNow();
            pr.scrollToPitch (60);
            const auto from = pr.noteBoundsForTest (0).getCentre();
            const auto to = [&] (int up) { return from.translated (0, -up * PianoRollView::kRowHeight); };
            pr.mouseDown (mouseAtComp (pr, from));
            for (const int up : { 1, 2, 1, 2 }) pr.mouseDrag (mouseAtComp (pr, to (up)));
            pr.mouseUp (mouseAtComp (pr, to (2)));
            test::check (notes()[0].pitch == 62 && points()[0].number == 62 && points()[1].number == 61, test::fmt ("C4 dragged past C#4 to D4: its pressure is on %d, the other's on %d", points()[0].number, points()[1].number));
            w->editor.undo();
            w->refreshNow();
            test::check (notes()[0].pitch == 60 && points()[0].number == 60, "in one undo step");
            w->editor.undo();
            w->editor.undo();
            w->refreshNow();
        }

        // the Steps dialog's grid (the box round it needs a screen): it is clicked and dragged, and what it shows is written, every lane in one step
        pr.playhead = 0.0;
        pr.chooseSteps = [] (PianoRollView::StepDialog& d)
        {
            StepGrid grid;
            PianoRollView::fillGrid (grid, d);
            test::check (grid.patternText (0) == "x...x...x...x...", "Steps... opens a grid with a kick on every beat");
            const auto press = [&grid] (int row, int step) { grid.mouseDown (mouseAtComp (grid, grid.cell (row, step).getCentre())); };
            const auto let = [&grid] { grid.mouseUp (mouseAtComp (grid, {})); };
            press (0, 0); let();    // hit to accent
            press (3, 0);           // a drag over four steps of the fourth lane, one of them from another row
            for (int i = 1; i < 4; ++i) grid.mouseDrag (mouseAtComp (grid, grid.cell (i == 2 ? 5 : 3, i).getCentre()));
            let();
            press (0, 12); let();
            press (0, 12); let();   // accent to rest
            test::check (grid.patternText (0) == "X...x...x......." && grid.patternText (3) == "xxxx............" && ! grid.hasHits (5), "clicks go hit, accent, rest; a drag fills its own lane");
            grid.setSteps (8);
            test::check (grid.patternText (0) == "X...x...", "8 steps shows the first eight");
            PianoRollView::readGrid (grid, d);
            return true;
        };
        pr.stepsButton.onClick();
        int kicks = 0, hats = 0;
        for (const auto& n : notes()) { kicks += n.pitch == 36 ? 1 : 0; hats += n.pitch == 42 ? 1 : 0; }
        test::check (kicks == 2 && hats == 4 && notes().size() == 6 && notes()[0].velocity == 127 && w->editor.undo() && notes().empty(), "OK writes both lanes as one undo step");
        pr.chooseSteps = [] (PianoRollView::StepDialog&) { return false; };
        pr.stepsButton.onClick();
        test::check (notes().empty(), "Cancel writes nothing");
    }
}
