// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Moving and duplicating a track, and what follows its number.

#include "../WindowSupport.h"

void section71()
{
    // [71] A track moved in the window: a drag of its header (by the name or the empty area) with a line where it lands, Move up and Move down in
    // the name's menu, the refusals during a recording, a closing take, a dialog and a render, and what holds a track's number after it.
    std::printf ("[71] Moving a track: a header drag moves it and shows a line where it lands, a click does not; Move up and Move down, disabled at the ends; refused during a recording or a render, "
                 "ignored while a take closes or a dialog is open; the selection and the piano roll follow, the clipboard and the plugin windows let go\n");
    {
        juce::String error;
        auto w = makeCleanWindow();
        auto& view = w->arrange;
        w->addTracks ({ makeWav ("move-a.wav").getFullPathName(), makeWav ("move-b.wav").getFullPathName() });
        press (w->addMidiButton);
        view.openLaneActionForTest (2, 0, 2);
        w->editor.renameTrack (2, "midi", error);
        w->refreshNow();
        const auto order = [&w]
        {
            juce::StringArray list;
            for (const auto& t : w->session.tracks) list.add (t->name);
            return list.joinIntoString (" ");
        };
        // the header drag, as the mouse makes it: a press on `on`, a move to `y` of the view, the release
        const auto dragTo = [&] (juce::Component& on, juce::Point<int> press, int y, bool release = true)
        {
            on.mouseDown (mouseAtComp (on, press));
            on.mouseDrag (mouseAtComp (on, { press.x, on.getLocalPoint (&view, juce::Point<int> (0, y)).y }));
            if (release) on.mouseUp (mouseAtComp (on, press));
        };
        const auto top = [&] (int track) { return view.getLocalPoint (view.trackHeaderForTest (track), juce::Point<int>()).y; };
        const juce::Point<int> empty (200, 88);   // under the fader: no control there
        test::check (order() == "move-a move-b midi" && view.trackHeaderForTest (0)->getComponentAt (empty) == view.trackHeaderForTest (0) && top (1) - top (0) == 92,
                     "three tracks, 92 px each, and a header has an empty area: " + order());

        // a click, and a move of less than 5 px, move nothing
        const auto label = w->editor.undoLabel();
        dragTo (*view.trackHeaderForTest (0), empty, top (0) + empty.y);
        dragTo (*view.trackHeaderForTest (0), empty, top (0) + empty.y + 4);
        dragTo (*view.trackHeaderForTest (0), empty, top (0) + empty.y + 4, false);
        const bool dragging = view.isInteracting();
        view.trackHeaderForTest (0)->mouseUp (mouseAtComp (*view.trackHeaderForTest (0), empty));
        w->refreshNow();
        test::check (! dragging && order() == "move-a move-b midi" && w->editor.undoLabel() == label && ! view.isInteracting(), "a click on a header, and a 4 px wobble, change nothing");

        // a drag shows the line where the track lands, and none where it would stay
        dragTo (*view.trackHeaderForTest (0), empty, top (1) + 20, false);
        test::check (view.headerDropLineForTest() == -1 && view.isInteracting(), "over the upper half of the next track there is no line: it would stay");
        view.trackHeaderForTest (0)->mouseDrag (mouseAtComp (*view.trackHeaderForTest (0), { empty.x, top (1) + 60 - top (0) }));
        const int line = view.headerDropLineForTest();
        const auto picture = view.createComponentSnapshot (view.getLocalBounds());
        test::check (line == top (2) && order() == "move-a move-b midi" && picture.getPixelAt (130, line) == colours::highlight && picture.getPixelAt (700, line) == colours::highlight,
                     "over its lower half the line is under it, across the headers and the lanes (y " + juce::String (line) + ")");
        view.trackHeaderForTest (0)->mouseUp (mouseAtComp (*view.trackHeaderForTest (0), empty));
        w->refreshNow();
        test::check (order() == "move-b move-a midi" && w->editor.undoLabel() == "Move track" && view.headerDropLineForTest() == -1 && ! view.isInteracting(), "the release moves it: " + order());
        test::check (dynamic_cast<juce::Label*> (view.trackNameForTest (0))->getText() == "move-b", "the headers show the new order");
        w->undoEdit();
        test::check (order() == "move-a move-b midi", "one undo puts it back");

        // the name: a drag past the last track lands last. The label tells its listeners, so the header is what gets the event
        {
            auto* header = view.trackHeaderForTest (0);
            auto* name = view.trackNameForTest (0);
            header->mouseDown (mouseAtComp (*name, { 10, 10 }));
            header->mouseDrag (mouseAtComp (*name, { 10, name->getLocalPoint (&view, juce::Point<int> (0, top (2) + 200)).y }));
            header->mouseUp (mouseAtComp (*name, { 10, 10 }));
            w->refreshNow();
            test::check (order() == "move-b midi move-a", "a drag by the name to under the last track: " + order());
            w->undoEdit();
            // a right-click is the menu's, not a drag's (a dialog flag keeps the native menu shut)
            *view.dialogOpen = true;
            header->mouseDown (mouseAtComp (*name, { 10, 10 }, juce::ModifierKeys::rightButtonModifier));
            header->mouseDrag (mouseAtComp (*name, { 10, 250 }));
            test::check (view.headerDropLineForTest() == -1, "a right-click on the name starts no drag");
            *view.dialogOpen = false;
        }

        // an undo while a header is held ends the drag: the number it holds may be another track's by then
        {
            auto& header = *view.trackHeaderForTest (0);
            w->moveTrack (0, 1);
            w->refreshNow();
            dragTo (header, empty, top (1) + 60, false);
            w->undoEdit();
            header.mouseUp (mouseAtComp (header, empty));
            w->refreshNow();
            test::check (order() == "move-a move-b midi", "an undo during a header drag ends it, and the release moves nothing: " + order());
        }

        // the menu: Move up and Move down, disabled at the ends
        const auto enabled = [&view] (int track, int id)
        {
            const auto menu = view.trackNameMenuItems (track);
            for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                if (it.getItem().itemID == id) return it.getItem().isEnabled ? 1 : 0;
            return -1;
        };
        const int up = ArrangeView::menuMoveUp, down = ArrangeView::menuMoveDown;
        test::check (enabled (0, up) == 0 && enabled (0, down) == 1 && enabled (1, up) == 1 && enabled (1, down) == 1 && enabled (2, up) == 1 && enabled (2, down) == 0,
                     "Move up is disabled on the first track and Move down on the last");
        view.trackMenuAction (0, up);
        view.trackMenuAction (2, down);
        test::check (order() == "move-a move-b midi", "and neither does anything there");
        view.trackMenuAction (0, down);
        test::check (order() == "move-b move-a midi" && w->editor.undoLabel() == "Move track", "Move down: " + order());
        view.trackMenuAction (1, up);
        test::check (order() == "move-a move-b midi", "Move up: " + order());

        // what holds a track's number: the selection and the piano roll follow, the clipboard and the plugin windows let go
        w->editor.addPlugin (0, "Test Gain", -1, error);
        w->refreshNow();
        w->openEditor (0, 0);
        view.selected = { 0, 0 };
        view.copySelected();
        view.onOpenMidiClip ({ 2, 0 });
        test::check (w->openEditors() == 1 && w->editor.hasClipboard() && w->pianoRoll.isVisible(), "a plugin window, a copied clip and the piano roll are open");
        w->moveTrack (2, 0);
        w->refreshNow();
        test::check (order() == "midi move-a move-b" && w->pianoRoll.isVisible() && w->pianoRoll.target().track == 0 && w->pianoRoll.target().clip == 0, "the piano roll follows its track to place 0");
        test::check (view.selected.track == 1 && view.selected.clip == 0 && view.selectedCount() == 1, "the selection stays on move-a's clip");
        test::check (! w->editor.hasClipboard() && w->openEditors() == 0, "the clipboard is empty and the plugin window closed");
        w->undoEdit();
        test::check (order() == "move-a move-b midi" && ! w->pianoRoll.isVisible() && ! w->pianoRoll.target().valid() && view.selectedCount() == 0, "an undo of the move closes the piano roll and drops the selection");
        // a snapshot taken before a move puts the old order back: the same holds for it, its undo and its redo
        {
            test::check (w->saveSnapshotNamed ("order"), "(a snapshot)");
            w->moveTrack (2, 0);
            w->refreshNow();
            const auto hold = [&] (int midiTrack)
            {
                view.onOpenMidiClip ({ midiTrack, 0 });
                view.selected = { midiTrack == 0 ? 1 : 0, 0 };
                view.copySelected();
                return w->pianoRoll.isVisible() && w->editor.hasClipboard();
            };
            const auto letGo = [&] { return ! w->pianoRoll.isVisible() && ! w->pianoRoll.target().valid() && ! w->editor.hasClipboard(); };
            test::check (hold (0) && w->restoreSnapshotNamed ("order") && order() == "move-a move-b midi" && letGo(), "a restored snapshot with another track order closes the piano roll and empties the clipboard");
            test::check (hold (2), "(open again)");
            w->undoEdit();
            test::check (order() == "midi move-a move-b" && letGo(), "so does its undo");
            test::check (hold (0), "(and again)");
            w->redoEdit();
            test::check (order() == "move-a move-b midi" && letGo(), "and its redo");
            w->undoEdit();
            w->undoEdit();
        }
        w->redoEdit();
        test::check (order() == "midi move-a move-b", "redo moves it again");
        w->undoEdit();

        // the refusals: silent with a dialog open, a message during a render and a recording, silent while a take closes
        gErrors.clear();
        *view.dialogOpen = true;
        w->moveTrack (0, 1);
        test::check (order() == "move-a move-b midi" && gErrors.empty(), "ignored while a dialog is open");
        *view.dialogOpen = false;
        w->session.renderBusy = true;
        w->moveTrack (0, 1);
        w->session.renderBusy = false;
        test::check (order() == "move-a move-b midi" && gErrors.size() == 1 && gErrors.back().contains ("render is running"), "refused with a message during a render");
        w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
        w->session.setTrackArm (0, true, error);
        w->session.setTrackInput (0, 0, -1, error);
        gErrors.clear();
        test::check (w->startRecording() && w->isRecording(), "a take starts");
        dragTo (*view.trackHeaderForTest (0), empty, top (1) + 60);
        test::check (order() == "move-a move-b midi" && gErrors.size() == 1 && gErrors.back() == "Stop the recording before you move a track.", "refused with a message during a recording");
        juce::int64 fed = 0;
        feedDevice (*w, fed, 48000.0, 4800);
        gErrors.clear();
        w->closeDelayForTest (600);
        bool ran = false, ignored = false;
        juce::MessageManager::callAsync ([&]
        {
            ran = w->closingTakeForChecks();
            w->moveTrack (0, 1);
            ignored = order() == "move-a move-b midi" && gErrors.empty();
        });
        w->stopRecording();
        test::check (ran && ignored, "ignored while the take's files are being closed");
        test::check (w->session.tracks[0]->clips.size() == 2, "and the take is on the track it was armed for");
    }
}

void section81()
{
    // [81] Duplicate track in the name's menu: the copy is under its track, what holds a later track's number follows it, and the refusals are those of a move.
    std::printf ("[81] Duplicate track: the menu puts the copy under its track as one undo step; the selection and the piano roll follow, the plugin windows close; refused during a recording or a render, ignored with a dialog open\n");
    {
        juce::String error;
        auto w = makeCleanWindow();
        auto& view = w->arrange;
        w->addTracks ({ makeWav ("copy-a.wav").getFullPathName(), makeWav ("copy-b.wav").getFullPathName() });
        press (w->addMidiButton);
        view.openLaneActionForTest (2, 0, 2);
        w->editor.renameTrack (2, "midi", error);
        w->editor.addPlugin (0, "Test Gain", -1, error);
        w->refreshNow();
        const auto order = [&w]
        {
            juce::StringArray list;
            for (const auto& t : w->session.tracks) list.add (t->name);
            return list.joinIntoString (", ");
        };
        const juce::String before = "copy-a, copy-b, midi", after = "copy-a, copy-a copy, copy-b, midi";
        bool offered = true;
        for (int i = 0; i < 3; ++i)
        {
            bool found = false;
            const auto menu = view.trackNameMenuItems (i);
            for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                found = found || (it.getItem().itemID == ArrangeView::menuDuplicate && it.getItem().text == "Duplicate track" && it.getItem().isEnabled);
            offered = offered && found;
        }
        test::check (order() == before && offered, "every track's menu offers it: " + order());

        w->openEditor (0, 0);
        view.selected = { 1, 0 };
        view.onOpenMidiClip ({ 2, 0 });
        test::check (w->openEditors() == 1 && w->pianoRoll.isVisible(), "(a plugin window and the piano roll are open)");
        gErrors.clear();
        view.trackMenuAction (0, ArrangeView::menuDuplicate);
        w->refreshNow();
        test::check (order() == after && gErrors.empty() && w->editor.undoLabel() == "Duplicate track", "the copy is under its track: " + order());
        test::check (dynamic_cast<juce::Label*> (view.trackNameForTest (1))->getText() == "copy-a copy" && w->session.tracks[1]->clips.size() == 1 && w->session.tracks[1]->chain.size() == 1, "with its header, its clip and its plugin");
        test::check (w->openEditors() == 0 && w->pianoRoll.isVisible() && w->pianoRoll.target().track == 3 && view.selected.track == 2 && view.selected.clip == 0, "the piano roll and the selection stay with their tracks, and the plugin window closed");
        w->undoEdit();
        test::check (order() == before && ! w->pianoRoll.isVisible() && view.selectedCount() == 0, "one undo takes it away, and what held a number lets go");
        w->redoEdit();
        test::check (order() == after, "redo brings it back");
        w->undoEdit();

        gErrors.clear();
        *view.dialogOpen = true;
        w->duplicateTrack (0);
        *view.dialogOpen = false;
        test::check (order() == before && gErrors.empty(), "ignored while a dialog is open");
        w->session.renderBusy = true;
        w->duplicateTrack (0);
        w->session.renderBusy = false;
        test::check (order() == before && gErrors.size() == 1 && gErrors.back().contains ("render is running"), "refused with a message during a render");
        w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
        w->session.setTrackArm (0, true, error);
        w->session.setTrackInput (0, 0, -1, error);
        gErrors.clear();
        test::check (w->startRecording(), "(a take starts)");
        w->duplicateTrack (0);
        test::check (order() == before && gErrors.size() == 1 && gErrors.back() == "Stop the recording before you duplicate a track.", "refused with a message during a recording");
        w->stopRecording();
    }
}
