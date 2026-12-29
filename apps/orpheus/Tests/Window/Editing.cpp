// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Editing notes in the window: clicks, drags, keys, the knobs, AMOUNT, navigation, TRANSITION, and adding a note the detector missed.

#include "Support.h"

namespace
{
void editNotes()
{
    auto w = makeWindow (true); // chromatic: dragging snaps to semitones, so the result is predictable
    auto& roll = w->roll;
    auto& s = w->session;
    roll.fitToSession();
    w->refreshInspector();

    click (roll, centreOf (*w, 2));
    test::check (roll.selectedIndices() == std::vector<size_t> { 2 }, "a click on a note selects it");
    click (roll, centreOf (*w, 4), juce::ModifierKeys (juce::ModifierKeys::shiftModifier));
    test::check (roll.selectedIndices() == std::vector<size_t> { 2, 4 }, "shift-click adds a note");
    click (roll, centreOf (*w, 4), juce::ModifierKeys (juce::ModifierKeys::shiftModifier));
    test::check (roll.selectedIndices() == std::vector<size_t> { 2 }, "shift-click on a selected note takes it out");
    click (roll, { (float) roll.graphArea().getX() + 6.0f, (float) roll.graphArea().getBottom() - 10.0f });
    test::check (roll.selectedIndices().empty(), "a click on empty space selects nothing");

    // dragging a note: one row up is one semitone, and it snaps to the semitone grid
    const float before = s.notes[1].target;
    const auto from = centreOf (*w, 1);
    dragFrom (roll, from, from - juce::Point<float> (0.0f, (float) roll.rowH));
    test::check (std::fabs (s.notes[1].target - std::round (before + 1.0f)) < 1e-4f, test::fmt ("dragging a note one row up moves it to the next semitone (%.3f -> %.3f)", before, s.notes[1].target));
    test::check (roll.selectedIndices() == std::vector<size_t> { 1 } && s.canUndo(), "the dragged note is selected, and the drag can be undone");
    test::check (std::fabs (s.plan.outMidi[(size_t) s.notes[1].start + 10] - s.contour.midi[(size_t) s.notes[1].start + 10] - (s.notes[1].target - s.notes[1].centre)) < 0.02, "and the plan follows it");
    w->undo();
    test::check (std::fabs (s.notes[1].target - before) < 1e-6f && sameAudio (s.output, s.source), "undo puts the note and the audio back");

    // fine drag
    const auto at = centreOf (*w, 1);
    dragFrom (roll, at, at - juce::Point<float> (0.0f, (float) roll.rowH * 2.0f), juce::ModifierKeys (juce::ModifierKeys::shiftModifier));
    test::check (std::fabs (s.notes[1].target - (before + 0.2f)) < 0.01f, test::fmt ("Shift-drag moves in tenths: two rows = 20 cents (%.1f)", (s.notes[1].target - before) * 100.0));
    w->undo();

    // free drag with snap off
    w->snapButton.setToggleState (false, juce::sendNotification);
    const auto at2 = centreOf (*w, 1);
    dragFrom (roll, at2, at2 - juce::Point<float> (0.0f, (float) roll.rowH * 0.5f));
    test::check (std::fabs (s.notes[1].target - (before + 0.5f)) < 0.05f, test::fmt ("with SNAP off a drag is free: half a row = %.1f cents (50, to the pixel)", (s.notes[1].target - before) * 100.0));
    w->undo();
    // Alt reverses it: with SNAP off, Alt-drag snaps (to the semitone, the scale being chromatic here)
    const auto at3 = centreOf (*w, 1);
    dragFrom (roll, at3, at3 - juce::Point<float> (0.0f, (float) roll.rowH * 0.5f), juce::ModifierKeys (juce::ModifierKeys::altModifier));
    test::check (std::fabs (s.notes[1].target - std::round (s.notes[1].target)) < 1e-4f, "Alt reverses SNAP: with it off, an Alt-drag lands on a note of the scale");
    w->undo();
    w->snapButton.setToggleState (true, juce::sendNotification);
    const auto at4 = centreOf (*w, 1);
    dragFrom (roll, at4, at4 - juce::Point<float> (0.0f, (float) roll.rowH * 0.5f), juce::ModifierKeys (juce::ModifierKeys::altModifier));
    test::check (std::fabs (s.notes[1].target - (before + 0.5f)) < 0.05f, "and with it on, an Alt-drag is free");
    w->undo();

    // double click: snap, then back
    doubleClick (roll, centreOf (*w, 3));
    const bool snapped = std::fabs (s.notes[3].target - std::round (s.notes[3].centre)) < 1e-4f;
    doubleClick (roll, centreOf (*w, 3));
    test::check (snapped && std::fabs (s.notes[3].target - s.notes[3].centre) < 1e-6f, "double-click snaps a note, and a second one takes it back");

    // marquee
    dragFrom (roll, { (float) roll.graphArea().getX() + 2.0f, (float) roll.graphArea().getY() + 2.0f }, { (float) roll.graphArea().getX() + 560.0f, (float) roll.graphArea().getBottom() - 4.0f });
    const auto picked = roll.selectedIndices();
    test::check (picked.size() >= 3 && picked.front() == 0, test::fmt ("dragging a box on empty space selects the notes in it (%zu)", picked.size()));

    // keys
    roll.select ({ 5 });
    const float k0 = s.notes[5].target;
    w->keyPressed (key (juce::KeyPress::upKey));
    test::check (std::fabs (s.notes[5].target - (k0 + 1.0f)) < 1e-5f, "Up moves the selection a semitone");
    w->keyPressed (key (juce::KeyPress::downKey, juce::ModifierKeys (juce::ModifierKeys::shiftModifier)));
    test::check (std::fabs (s.notes[5].target - (k0 + 0.9f)) < 1e-5f, "Shift+Down moves it 10 cents");
    w->keyPressed (key (juce::KeyPress::downKey, juce::ModifierKeys (juce::ModifierKeys::altModifier)));
    test::check (std::fabs (s.notes[5].target - (k0 + 0.89f)) < 1e-5f, "Alt+Down moves it 1 cent");
    w->keyPressed (key (juce::KeyPress::backspaceKey));
    test::check (! s.notes[5].edited(), "Backspace takes the correction back");
    w->keyPressed (character ('z', juce::ModifierKeys (juce::ModifierKeys::commandModifier)));
    test::check (std::fabs (s.notes[5].target - (k0 + 0.89f)) < 1e-5f, "Cmd+Z undoes it");
    w->keyPressed (character ('z', juce::ModifierKeys (juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier)));
    test::check (! s.notes[5].edited(), "Shift+Cmd+Z redoes it");
    roll.select ({ 5 });
    w->keyPressed (key (juce::KeyPress::returnKey));
    test::check (std::fabs (s.notes[5].target - std::round (s.notes[5].centre)) < 1e-4f, "Enter snaps the selection");

    // split and merge
    roll.select ({ 6 });
    const size_t count = s.notes.size();
    const auto noteStart = s.notes[6].start, noteEnd = s.notes[6].end;
    w->seek ((juce::int64) ((noteStart + (noteEnd - noteStart) / 2) * s.contour.hop));
    w->keyPressed (character ('s'));
    test::check (s.notes.size() == count + 1 && s.notes[6].end == s.notes[7].start && roll.selectedIndices().size() == 2, "S cuts the selected note at the playhead; both halves stay selected");
    w->keyPressed (character ('m'));
    test::check (s.notes.size() == count && s.notes[6].start == noteStart && s.notes[6].end == noteEnd, "M joins them again");
    w->undo();
    w->undo();

    // the inspector
    roll.select ({ 2 });
    s.notes[2].target = s.notes[2].centre + 0.37f;
    w->refreshInspector();
    test::check (std::fabs (w->shiftKnob.getValue() - 37.0) < 1e-3, "SHIFT shows the offset of the selected note in cents");
    w->shiftKnob.onGestureStart();
    w->shiftKnob.onChange (-80.0);
    w->shiftKnob.onGestureEnd();
    test::check (std::fabs (s.notes[2].target - (s.notes[2].centre - 0.8f)) < 1e-5f, "turning SHIFT moves the note to centre - 80 cents");
    w->driftKnob.onGestureStart();
    w->driftKnob.onChange (100.0);
    w->driftKnob.onGestureEnd();
    w->vibratoKnob.onGestureStart();
    w->vibratoKnob.onChange (0.0);
    w->vibratoKnob.onGestureEnd();
    w->gainKnob.onGestureStart();
    w->gainKnob.onChange (-6.0);
    w->gainKnob.onGestureEnd();
    w->formantKnob.onGestureStart();
    w->formantKnob.onChange (2.0);
    w->formantKnob.onGestureEnd();
    test::check (s.notes[2].drift == 1.0f && s.notes[2].vibrato == 0.0f && s.notes[2].gainDb == -6.0f && s.notes[2].formant == 2.0f, "DRIFT, VIBRATO, GAIN and FORMANT set the note");
    w->correctKnob.onGestureStart();
    w->correctKnob.onChange (100.0);
    w->correctKnob.onGestureEnd();
    test::check (std::fabs (s.notes[2].target - std::round (s.notes[2].centre)) < 1e-4f && std::fabs (w->shiftKnob.getValue() - 100.0 * s.notes[2].shift()) <= 0.5, "CORRECT 100 % lands on the grid, and SHIFT follows (to the cent)");
    {
        // A knob that shows "mixed" holds one value: setting that very value, typed or by a double-click, still tells its owner.
        ui::ValueKnob k;
        k.setup ("K", 0.0, 10.0, 0.0, 4.0, [] (double v) { return juce::String (v, 1); }, [] (const juce::String& text) { return text.getDoubleValue(); });
        k.setSize (100, 100);
        juce::Slider* slider = nullptr;
        juce::TextEditor* entry = nullptr;
        for (auto* child : k.getChildren())
        {
            if (auto* found = dynamic_cast<juce::Slider*> (child)) slider = found;
            if (auto* found = dynamic_cast<juce::TextEditor*> (child)) entry = found;
        }
        int changes = 0, gestures = 0;
        double last = -1.0;
        k.onGestureStart = [&] { ++gestures; };
        k.onChange = [&] (double v) { ++changes; last = v; };
        k.setValue (4.0, true);
        k.beginTyping();
        entry->setText ("4", false);
        entry->onReturnKey();
        test::check (changes == 1 && last == 4.0, "typing the value a mixed knob holds sets the whole selection to it");
        k.beginTyping();
        entry->setText ("4", false);
        entry->onReturnKey();
        test::check (changes == 1, "... and typing it again, no longer mixed, is no edit");
        k.setValue (4.0, true);
        const auto now = juce::Time::getCurrentTime();
        slider->mouseDoubleClick (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), { 10.0f, 10.0f }, {}, juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
                                                    slider, slider, now, { 10.0f, 10.0f }, now, 2, false));
        test::check (changes == 2 && gestures == 2 && last == 4.0, "a double-click on a mixed knob resets the whole selection, even when it already holds the reset value, as one gesture");
    }
    roll.select ({ 2, 3 });
    test::check (s.notes[3].drift == 0.0f && s.notes[2].drift == 1.0f, "(selecting two notes with different settings does not change them)");
    w->undo();
    w->resetAllButton.onClick();
    bool clean = true;
    for (const auto& n : s.notes)
        clean = clean && ! n.edited();
    test::check (clean && sameAudio (s.output, s.source), "RESET ALL takes every correction back");

    // scale panel
    s.key.scale = kMajor;
    w->refreshScalePanel();
    w->correctAllButton.onClick();
    bool onScale = true;
    for (const auto& n : s.notes)
        onScale = onScale && s.key.allows ((int) std::lround (n.target));
    test::check (onScale, "CORRECT ALL pulls every note onto the scale");
    w->amountKnob.onChange (50.0);
    w->resetAllButton.onClick();
    w->correctAllButton.onClick();
    double worst = 0.0;
    for (const auto& n : s.notes)
        worst = std::max (worst, std::fabs ((n.target - n.centre) - 0.5 * (s.key.snap (n.centre) - n.centre)));
    test::check (worst < 1e-4, "with AMOUNT at 50 % CORRECT ALL moves every note half the way");
    w->detectKeyButton.onClick();
    test::check (s.key.root == 0 && s.key.scale == kMajor, "DETECT KEY finds C major");
    w->detectTuneButton.onClick();
    test::check (s.key.a4Hz == 440.0, "DETECT A4 on notes that are each off in their own way finds no reference and leaves 440 Hz");
}

void singerOffTheGrid()
{
    // a singer who is 30 cents sharp all the way through
    auto w = makeWindow (false, 0.30);
    auto& s = w->session;
    w->detectTuneButton.onClick();
    test::check (std::fabs (s.key.a4Hz - 440.0 * std::exp2 (0.3 / 12.0)) < 0.2, test::fmt ("a singer 30 cents sharp: DETECT A4 reads %.1f Hz (%.1f)", s.key.a4Hz, 440.0 * std::exp2 (0.3 / 12.0)));
    w->detectKeyButton.onClick();
    test::check (s.key.root == 0 && s.key.scale == kMajor, "and the key is still C major");
    w->correctAllButton.onClick();
    double worst = 0.0;
    for (const auto& n : s.notes)
        worst = std::max (worst, std::fabs (n.target - n.centre) * 100.0);
    test::check (worst < 3.0, test::fmt ("correcting to the singer's own grid moves no note by more than %.1f cents (they were already on it)", worst));
}

void liveAmount()
{
    // AMOUNT after CORRECT ALL: live, re-applied from the notes before it, one undo step per drag, ended by a hand edit
    auto targets = [] (const std::vector<Note>& notes)
    {
        std::vector<float> t;
        for (const auto& n : notes)
            t.push_back (n.target);
        return t;
    };
    const auto sameTargets = [&] (const std::vector<Note>& a, const std::vector<Note>& b)
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (std::fabs (a[i].target - b[i].target) > 1e-6f)
                return false;
        return true;
    };
    const auto freshAt = [] (float amount)
    {
        auto r = makeWindow();
        r->session.key.scale = kMajor;
        r->session.key.root = 0;
        r->refreshScalePanel();
        r->session.correct (amount);
        return r;
    };
    auto w = makeWindow();
    auto& s = w->session;
    s.key.scale = kMajor;
    s.key.root = 0;
    w->refreshScalePanel();
    const auto sung = s.notes;
    test::check (! s.correctLive(), "before CORRECT ALL there is nothing for AMOUNT to re-apply");
    w->amountKnob.onGestureStart();
    w->amountKnob.onChange (50.0);
    w->amountKnob.onGestureEnd();
    test::check (sameTargets (s.notes, sung), "AMOUNT does nothing before CORRECT ALL (and leaves the notes alone)");

    w->correctAllButton.onClick();
    const auto at100 = s.notes;
    test::check (s.correctLive(), "after CORRECT ALL the AMOUNT is live");
    bool said = false, fits = true;
    for (const auto& n : w->notes())
    {
        said = said || n.text.find ("AMOUNT is live") != std::string::npos;
        fits = fits && n.text.size() <= 108;
    }
    test::check (said && fits, "and the strip says so, in a line that fits");

    w->amountKnob.onGestureStart();
    w->amountKnob.onChange (80.0);
    w->amountKnob.onChange (60.0);
    w->amountKnob.onChange (30.0);
    w->amountKnob.onGestureEnd();
    const auto at30 = s.notes;
    auto ref30 = freshAt (0.3f);
    test::check (sameTargets (at30, ref30->session.notes) && sameAudio (s.output, ref30->session.output),
                 "a drag of AMOUNT to 30 % gives exactly what CORRECT ALL at 30 % gives on the same notes");
    test::check (s.correctLive() && ! sameTargets (at30, at100), "and it stays live");

    w->undo();
    test::check (sameTargets (s.notes, at100) && s.correctLive(), "the whole drag is one undo step: undo goes back to the CORRECT ALL result");
    test::check (std::fabs (w->amountKnob.getValue() - 50.0) < 1e-6, test::fmt ("and the AMOUNT knob goes back with it, to the 50 %% it was corrected at (%.0f %%)", w->amountKnob.getValue()));
    w->undo();
    test::check (sameTargets (s.notes, sung), "the next undo takes CORRECT ALL back");
    w->redo();
    w->redo();
    test::check (sameTargets (s.notes, at30) && sameAudio (s.output, ref30->session.output), "redo brings the drag back");
    test::check (std::fabs (w->amountKnob.getValue() - 30.0) < 1e-6, "with its amount on the knob");

    // undo while the knob is still held takes back the move so far, and only that
    w->amountKnob.onGestureStart();
    w->amountKnob.onChange (70.0);
    w->undo();
    test::check (sameTargets (s.notes, at30) && std::fabs (w->amountKnob.getValue() - 30.0) < 1e-6, "undo during a move of AMOUNT takes back that move only");
    w->amountKnob.onGestureEnd();
    test::check (sameTargets (s.notes, at30) && s.canRedo(), "... and letting go afterwards adds no step");

    w->correctAllButton.onClick();
    auto ref50 = freshAt (0.5f);
    w->amountKnob.onChange (50.0);
    test::check (sameTargets (s.notes, ref50->session.notes), "pressing CORRECT ALL again does not pull the corrected notes further: AMOUNT works from the notes before");
    w->correctAllButton.onClick();
    test::check (sameTargets (s.notes, ref50->session.notes), "and a second CORRECT ALL at the same amount gives the same result");

    // a hand edit ends it: AMOUNT no longer overwrites the note
    s.pushUndo();
    s.notes[3].target += 0.35f;
    s.changed (s.notes[3].start, s.notes[3].end);
    const auto edited = s.notes;
    test::check (! s.correctLive(), "a hand edit ends the live CORRECT ALL");
    w->amountKnob.onGestureStart();
    w->amountKnob.onChange (20.0);
    w->amountKnob.onGestureEnd();
    test::check (sameTargets (s.notes, edited), "after that AMOUNT leaves the hand edit alone");
    w->undo();
    test::check (s.correctLive(), "undoing the hand edit makes it live again");

    s.key.root = 2;
    test::check (! s.correctLive(), "a change of key ends it too");
    s.key.root = 0;
    w->refreshScalePanel();
}

void notesChangeUnderADrag()
{
    // The notes change under a drag that is still held: what it holds is let go, and it touches nothing that is there now.
    auto w = makeWindow();
    w->setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
    auto& roll = w->roll;
    auto& s = w->session;
    const auto same = [] (const std::vector<Note>& a, const std::vector<Note>& b)
    {
        bool all = a.size() == b.size();
        for (size_t i = 0; all && i < a.size(); ++i)
            all = a[i].identicalTo (b[i]);
        return all;
    };
    const auto sung = s.notes;
    const auto hold = [&] (size_t note)
    {
        const auto at = roll.noteRect (s.notes[note]).getCentre();
        roll.mouseDown (mouse (roll, at, at, false));
        roll.mouseDrag (mouse (roll, at.translated (0.0f, -40.0f), at, true));
        return at;
    };
    const auto finish = [&] (juce::Point<float> at)
    {
        roll.mouseDrag (mouse (roll, at.translated (0.0f, -80.0f), at, true));
        roll.mouseUp (mouse (roll, at.translated (0.0f, -80.0f), at, true));
    };
    auto at = hold (3);
    test::check (std::fabs (s.notes[3].target - sung[3].target) > 0.1f, "(a note is held in a drag)");
    w->undo();
    finish (at);
    test::check (same (s.notes, sung) && sameAudio (s.output, s.source), "undo during a drag takes it back, and the rest of the drag does nothing");
    test::check (! s.canUndo(), "... and leaves no undo step");

    at = hold (3);
    w->keyPressed (character ('z', juce::ModifierKeys (juce::ModifierKeys::commandModifier)));
    finish (at);
    test::check (same (s.notes, sung) && sameAudio (s.output, s.source) && ! s.canUndo(), "Cmd+Z during a drag does the same");

    at = hold (sung.size() - 1);
    s.notes.erase (s.notes.begin() + 1, s.notes.end()); // what a new analysis can do
    s.changedAll();
    const auto fewer = s.notes;
    finish (at);
    test::check (same (s.notes, fewer), "fewer notes than the drag holds: it is dropped");

    w->analyseNow();
    const auto again = s.notes;
    at = hold (2);
    s.notes.erase (s.notes.begin()); // note 2 is another note now
    const auto shifted = s.notes;
    finish (at);
    test::check (same (s.notes, shifted) && again.size() == shifted.size() + 1, "another note under the number it holds is not moved");
}

// The SHIFT knob of a note, by the hand's own events: each way to turn it is one undo step, a click that turns nothing is none.
void turnAKnob()
{
    auto w = makeWindow();
    auto& s = w->session;
    w->roll.select ({ 2 });
    juce::Slider* slider = nullptr;
    juce::TextEditor* entry = nullptr;
    for (auto* child : w->shiftKnob.getChildren())
    {
        if (auto* found = dynamic_cast<juce::Slider*> (child)) slider = found;
        if (auto* found = dynamic_cast<juce::TextEditor*> (child)) entry = found;
    }
    const auto middle = slider->getLocalBounds().toFloat().getCentre();
    const juce::ModifierKeys left (juce::ModifierKeys::leftButtonModifier);
    const auto settle = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (60); };
    const auto once = [&] (const char* what, const std::function<void()>& turn)
    {
        const float before = s.notes[2].target;
        turn();
        settle();
        const float after = s.notes[2].target;
        const bool recorded = s.canUndo();   // before undo(), which writes down a move that is still held
        w->undo();
        test::check (recorded && std::fabs (after - before) > 0.005f && std::fabs (s.notes[2].target - before) < 1e-6f && ! s.canUndo(),
                     test::fmt ("%s SHIFT is one undo step (%.0f cents)", what, 100.0 * (after - before)));
    };
    test::check (! s.canUndo(), "(nothing is edited yet)");
    once ("dragging", [&] { dragFrom (*slider, middle, middle.translated (0.0f, -40.0f), left); });
    once ("the mouse wheel on", [&]
    {
        juce::MouseWheelDetails wheel;
        wheel.deltaX = 0.0f;
        wheel.deltaY = 0.2f;
        wheel.isReversed = wheel.isSmooth = wheel.isInertial = false;
        slider->mouseWheelMove (mouse (*slider, middle, middle, false), wheel);
    });
    once ("typing a value of", [&]
    {
        w->shiftKnob.beginTyping();
        entry->setText ("35", false);
        entry->onReturnKey();
    });
    s.notes[2].target = s.notes[2].centre + 0.5f;   // a shift to take away, put in without an undo step
    w->refreshInspector();
    once ("a double-click on", [&]
    {
        click (*slider, middle, left);
        doubleClick (*slider, middle);
    });
    const float still = s.notes[2].target;
    click (*slider, middle, left);
    settle();
    test::check (! s.canUndo() && s.notes[2].target == still, "a plain click on SHIFT changes nothing and adds no undo step");

    // two turns, one after the other, are two steps
    dragFrom (*slider, middle, middle.translated (0.0f, -20.0f), left);
    settle();
    const float first = s.notes[2].target;
    dragFrom (*slider, middle, middle.translated (0.0f, 30.0f), left);
    settle();
    const float second = s.notes[2].target;
    w->undo();
    const float back = s.notes[2].target;
    w->undo();
    test::check (first != still && second != first && back == first && s.notes[2].target == still && ! s.canUndo(), "two drags of SHIFT are two undo steps");
}

void navigate()
{
    // navigation: the bar, the zoom buttons, the wheel, the pitch scrollbar
    auto w = makeWindow();
    auto& roll = w->roll;
    w->setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
    roll.setViewSeconds (0.0, 2.0);
    const double visible0 = roll.visibleSeconds();
    test::check (std::fabs (visible0 - 2.0) < 0.01, test::fmt ("the display can be set to show exactly 2 s (%.2f)", visible0));
    auto& nav = w->navigator;
    const auto view = nav.viewRect();
    dragFrom (nav, view.getCentre(), view.getCentre() + juce::Point<float> (nav.getWidth() * 0.4f, 0.0f));
    test::check (roll.scrollSec > 1.5 && std::fabs (roll.visibleSeconds() - visible0) < 0.01, test::fmt ("dragging the window in the navigator scrolls the display (now at %.2f s, same zoom)", roll.scrollSec));
    const auto view2 = nav.viewRect();
    dragFrom (nav, { view2.getRight(), view2.getCentreY() }, { view2.getRight() + 150.0f, view2.getCentreY() });
    test::check (roll.visibleSeconds() > visible0 * 1.3, test::fmt ("dragging its right edge zooms out (%.2f s visible)", roll.visibleSeconds()));
    click (nav, { 8.0f, nav.getHeight() * 0.5f });
    test::check (roll.scrollSec < 0.3, "clicking the start of the bar goes to the start");
    const double before = roll.pxPerSec;
    w->zoomInButton.onClick();
    test::check (roll.pxPerSec > before * 1.4, "the + button zooms in");
    w->zoomOutButton.onClick();
    w->zoomOutButton.onClick();
    test::check (roll.pxPerSec < before, "and the - button zooms out");
    w->fitButton.onClick();
    test::check (roll.scrollSec == 0.0, "FIT goes back to the start");
    roll.scrollToSeconds (0.0);
    juce::MouseWheelDetails wheelMove;
    wheelMove.deltaX = 0.0f;
    wheelMove.deltaY = -0.2f;
    wheelMove.isReversed = false;
    roll.mouseWheelMove (mouse (roll, { 300.0f, 300.0f }, { 300.0f, 300.0f }, false), wheelMove);
    test::check (roll.scrollSec > 0.5, test::fmt ("the mouse wheel scrolls along the recording (to %.2f s)", roll.scrollSec));
    const double top = roll.topMidi;
    roll.mouseWheelMove (mouse (roll, { 300.0f, 300.0f }, { 300.0f, 300.0f }, false, juce::ModifierKeys (juce::ModifierKeys::shiftModifier)), wheelMove);
    test::check (std::fabs (roll.topMidi - top) > 0.5, "Shift + wheel scrolls the pitch");
    roll.scrollPitch (-3.0);
    test::check (roll.topMidi < top + 0.01, "scrolling the pitch moves the rows");
}

void seek()
{
    // seeking and the clock, without a device
    auto w = makeWindow();
    w->seek (48000);
    test::check (w->playback.position() == 48000, "seek moves the playhead");
    click (w->roll, { (float) w->roll.xOfSample (96000.0), (float) w->roll.kRulerHeight / 2.0f });
    test::check (std::abs (w->playback.position() - 96000) < 400, "a click on the ruler moves the playhead there");
}

void transition()
{
    // TRANSITION: the knob is on the note panel, inside the window and over no other control; it sets the selected note; COPY and PASTE carry it
    auto w = makeWindow();
    auto& s = w->session;
    w->roll.select ({ 2 });
    w->refreshInspector();
    const auto knob = w->transitionKnob.getBounds();
    test::check (w->transitionKnob.isVisible() && w->getLocalBounds().contains (knob), "the TRANSITION knob is on the window, inside it");
    bool clear = true;
    for (auto* c : w->getChildren())
        if (c != &w->transitionKnob && c->isVisible() && c->getBounds().intersects (knob))
            clear = false;
    test::check (clear, "and it overlaps no other control of the window");

    w->transitionKnob.onGestureStart();
    w->transitionKnob.onChange (60.0);
    w->transitionKnob.onGestureEnd();
    test::check (std::fabs (s.notes[2].transition - 0.6f) < 1e-6f && s.notes[3].transition == 0.0f, "TRANSITION 60 % sets the selected note, and no other");
    w->refreshInspector();
    test::check (std::fabs (w->transitionKnob.getValue() - 60.0) < 1e-6, "the knob shows it when the note is selected again");
    w->undo();
    test::check (s.notes[2].transition == 0.0f, "one undo takes it back");

    // a knob that is clicked, or moved and put back, is no edit: no undo step, and REDO is still there
    for (auto* k : { &w->tuningKnob, &w->glideKnob, &w->amountKnob, &w->correctKnob, &w->shiftKnob, &w->driftKnob, &w->vibratoKnob, &w->formantKnob, &w->gainKnob, &w->transitionKnob })
    {
        k->onGestureStart();
        k->onGestureEnd();
    }
    w->gainKnob.onGestureStart();
    w->gainKnob.onChange (-3.0);
    w->gainKnob.onChange (0.0);
    w->gainKnob.onGestureEnd();
    test::check (! s.canUndo() && s.canRedo(), "a click on a knob, or a move back to where it was, adds no undo step and keeps REDO");
    w->redo();
    test::check (std::fabs (s.notes[2].transition - 0.6f) < 1e-6f, "... which still works");
    w->undo();
    for (auto* k : { &w->tuningKnob, &w->glideKnob })
    {
        const auto was = s.state();
        k->onGestureStart();
        k->onChange (k == &w->tuningKnob ? 432.0 : 60.0);
        k->onChange (k == &w->tuningKnob ? 435.0 : 80.0);
        k->onGestureEnd();
        const bool moved = ! (s.state() == was);
        w->undo();
        test::check (moved && s.state() == was && ! s.canUndo(), k == &w->tuningKnob ? "a move of TUNING is one undo step" : "a move of GLIDE is one undo step");
    }

    // a step held by a knob does not mix with what comes while it is held
    {
        const auto was = s.state();
        w->roll.select ({ 2 });
        w->gainKnob.onGestureStart();
        w->gainKnob.onChange (-3.0);
        const auto turned = s.state();
        s.pushUndo(); // as every other edit does
        s.notes[4].drift = 1.0f;
        s.changedNote (4);
        w->gainKnob.onChange (-5.0);
        w->gainKnob.onGestureEnd();
        test::check (w->undoButton.isEnabled(), "UNDO lights when a knob's move ends");
        w->undo();
        const bool knobBack = s.notes[2].gainDb == -3.0f && s.notes[4].drift == 1.0f;
        w->undo();
        const bool editBack = s.state() == turned;
        w->undo();
        test::check (knobBack && editBack && s.state() == was && ! s.canUndo(), "an edit made while a knob is held is a step of its own, and three undos take the three back in order");
    }
    {
        const auto was = s.state();
        w->roll.select ({ 2 });
        s.notes[2].vibrato = 0.5f;
        w->copyButton.onClick();
        s.notes[2].vibrato = was.notes[2].vibrato;
        w->roll.select ({ 4 });
        w->pasteButton.onClick();
        const bool pasted = s.notes[4].vibrato == 0.5f;
        w->undo();
        test::check (pasted && s.state() == was && ! s.canUndo(), "PASTE is one undo step, and leaves nothing held");
        w->gainKnob.onGestureStart();
        w->gainKnob.onChange (-3.0);
        w->analyseNow(); // new notes while the knob is held
        w->gainKnob.onGestureEnd();
        test::check (! s.canUndo(), "new notes drop a move that is held: the old ones cannot come back by UNDO");
        w->undo();
    }

    // Fit drops the selection, and the note knobs know it
    w->roll.select ({ 2 });
    const bool lit = w->snapNoteButton.isEnabled();
    w->fitButton.onClick();
    test::check (lit && w->roll.selectedIndices().empty() && ! w->snapNoteButton.isEnabled(), "Fit drops the selection, and the note panel goes off with it");

    s.notes[2].transition = 0.4f;
    s.changedAll();
    w->roll.select ({ 2 });
    w->copyButton.onClick();
    w->roll.select ({ 4 });
    w->pasteButton.onClick();
    test::check (std::fabs (s.notes[4].transition - 0.4f) < 1e-6f, "COPY and PASTE carry TRANSITION with the other settings");
}

// a note the detector missed is added by hand
void addMissedNote()
{
    auto w = makeBare();
    auto phrase = test::outOfTunePhrase();
    const auto voice = test::sing (phrase, 7.0);
    juce::AudioBuffer<float> audio (1, (int) voice.audio.size());
    std::copy (voice.audio.begin(), voice.audio.end(), audio.getWritePointer (0));
    const auto& quiet = phrase[5]; // 3.7 s, between two rests: 54 dB down, below what the detector listens to
    for (int i = (int) (quiet.start * voice.rate); i < (int) ((quiet.start + quiet.duration) * voice.rate); ++i)
        audio.getWritePointer (0)[i] *= 0.002f;
    w->session.adoptAudio (std::move (audio), voice.rate, juce::File ("phrase.wav"));
    w->analyseNow();
    w->session.key.scale = kChromatic;
    w->session.markSaved();
    auto& s = w->session;
    auto& roll = w->roll;
    roll.fitToSession();
    w->refreshInspector();
    const auto placeOf = [&] (double seconds) { return juce::Point<float> ((float) roll.xOfSample (seconds * s.sampleRate), (float) roll.graphArea().getBottom() - 8.0f); };
    const size_t had = s.notes.size();
    const auto marksBefore = s.marks;
    const auto contourBefore = s.contour.midi;
    const double middle = quiet.start + quiet.duration / 2.0;
    test::check (had == 8 && edit::noteAt (s.notes, s.contour.frameAtSample (middle * s.sampleRate)) < 0, test::fmt ("(the quiet note is missed: %zu notes)", had));

    doubleClick (roll, placeOf (2.17));
    test::check (s.notes.size() == had && ! s.canUndo() && ! s.dirty(), "a double-click where nothing was sung adds nothing and leaves no undo step");
    test::check (w->noticeText().contains ("No pitch"), "... and the note panel says why");
    doubleClick (roll, placeOf (middle));
    test::check (s.notes.size() == had + 1 && s.canUndo() && s.dirty(), "a double-click in the gap adds the missed note, as one step to undo");
    const int added = edit::noteAt (s.notes, s.contour.frameAtSample (middle * s.sampleRate));
    test::check (added == 5 && std::fabs (s.notes[5].centre - quiet.midi) < 0.05, test::fmt ("it sits between its neighbours at the pitch that was sung (%.2f, sung %.2f)", added >= 0 ? s.notes[(size_t) added].centre : 0.0f, quiet.midi));
    if (added == 5)
    {
        test::check (roll.selectedIndices() == std::vector<size_t> { 5 }, "and is the selected note");
        bool apart = true;
        for (size_t i = 1; i < s.notes.size(); ++i)
            apart = apart && s.notes[i].start >= s.notes[i - 1].end;
        test::check (apart && s.addMissedNote (s.notes[5].start) < 0 && s.addMissedNote (s.notes[5].end - 1) < 0 && s.notes.size() == had + 1, "no note overlaps another, and none is added where one is");
        test::check (sameAudio (s.output, s.source), "adding it changes no audio");

        const auto at = centreOf (*w, 5);
        dragFrom (roll, at, at - juce::Point<float> (0.0f, (float) roll.rowH * 2.0f));
        test::check (s.notes[5].shift() > 1.0f && ! sameAudio (s.output, s.source), "it is dragged like any other note, and the audio follows");
        juce::AudioBuffer<float> edited;
        edited.makeCopyOf (s.output);

        const auto xml = s.toXml();
        auto w2 = makeBare();
        juce::AudioBuffer<float> again;
        again.makeCopyOf (s.source);
        w2->session.adoptAudio (std::move (again), s.sampleRate, juce::File ("phrase.wav"));
        w2->analyseNow();
        const bool opened = w2->session.applyXml (*xml);
        test::check (opened && w2->session.notes.size() == had + 1 && w2->session.notes[5].identicalTo (s.notes[5]) && sameAudio (w2->session.output, edited), "a saved project opens with the added note, sounding the same");

        w->undo();
        w->undo();
        test::check (s.notes.size() == had && s.marks == marksBefore && s.contour.midi == contourBefore && ! s.dirty() && sameAudio (s.output, s.source), "two UNDOs take the drag and the note back, the pitch found for it included");
        w->redo();
        w->redo();
        test::check (s.notes.size() == had + 1 && sameAudio (s.output, edited), "and two REDOs bring both again, sounding the same");
        w->undo();
        w->undo();
        w->seek ((juce::int64) (middle * s.sampleRate));
        w->keyPressed (character ('n'));
        test::check (s.notes.size() == had + 1, "N adds the note missed at the playhead");

        // cut, joined with its neighbour, and all of it taken back
        const auto whole = s.notes;
        roll.select ({ 5 });
        roll.splitAtSample ((juce::int64) (middle * s.sampleRate));
        roll.select ({ 6 });
        roll.mergeSelected(); // with the next detected one
        test::check (s.notes.size() == had + 1 && ! s.notes[5].identicalTo (whole[5]), "an added note is split and merged like any other");
        w->undo();
        w->undo();
        bool back = s.notes.size() == whole.size();
        for (size_t i = 0; back && i < whole.size(); ++i)
            back = s.notes[i].identicalTo (whole[i]);
        test::check (back && sameAudio (s.output, s.source), "... and UNDO brings it back whole");

        // taken away again, also in the project that is opened later, and nothing else with it
        {
            auto& t = w2->session;
            auto& r = w2->roll;
            const auto others = t.notes;
            test::check (t.isAddedNote (5) && ! t.isAddedNote (4) && ! t.isAddedNote (6), "a reopened project knows which note was added by hand");
            r.select ({ 4 });
            w2->keyPressed (juce::KeyPress (juce::KeyPress::backspaceKey, juce::ModifierKeys::shiftModifier, 0));
            test::check (t.notes.size() == had + 1 && w2->noticeText().contains ("you added yourself"), "Shift+Backspace leaves a detected note, and says why");
            r.select ({ 5 });
            r.splitAtSample ((juce::int64) (middle * t.sampleRate));
            r.select ({ 4, 5, 6 }); // a detected one, and both halves of the added one
            w2->keyPressed (juce::KeyPress (juce::KeyPress::backspaceKey, juce::ModifierKeys::shiftModifier, 0));
            test::check (t.notes.size() == had && t.found.empty() && t.contour.midi == contourBefore && t.marks == marksBefore && sameAudio (t.output, t.source) && t.notes[4].identicalTo (others[4]) && r.selectedIndices() == std::vector<size_t> { 4 },
                         "Shift+Backspace takes the added note away with its pitch and its sound, and no other note");
            test::check (w2->noticeText().contains ("you added yourself"), "... and says that the detected one stays");
            auto w3 = makeBare();
            juce::AudioBuffer<float> third;
            third.makeCopyOf (s.source);
            w3->session.adoptAudio (std::move (third), s.sampleRate, juce::File ("phrase.wav"));
            w3->analyseNow();
            test::check (w3->session.applyXml (*t.toXml()) && w3->session.notes.size() == had, "... and it stays away in the saved project");
            w2->undo();
            test::check (t.notes.size() == had + 2 && t.found.size() == 1, "... one UNDO brings it back as it was, split");

            // One half merged with a detected note: that one keeps the pitch found for it.
            juce::AudioBuffer<float> whole2;
            r.select ({ 6 });
            r.mergeSelected();
            t.notes[5].reset();        // a note that is added again comes without edits
            t.notes[6].target += 1.0f; // so that its sound depends on its pitch
            t.changedAll();
            whole2.makeCopyOf (t.output);
            const auto pitch = t.contour.midi;
            r.select ({ 5, 6 });
            test::check (t.isAddedNote (5) && ! t.isAddedNote (6) && r.removeAddedSelected() && t.notes.size() == had && t.found.size() == 1 && t.contour.isVoiced (t.notes[5].start),
                         "a half that was merged with a detected note stays, with its pitch; the other half goes");
            const int back = t.addMissedNote (t.found[0].start + 2);
            test::check (back == 5 && t.notes.size() == had + 1 && t.found.size() == 1 && t.contour.midi == pitch && sameAudio (t.output, whole2), "... it can be added again, and the merged one keeps its pitch and its sound");
            w3->analyseNow();
            test::check (w3->session.applyXml (*t.toXml()) && sameAudio (w3->session.output, t.output), "... also in the saved project");

            // Two added notes merged are an added note still. (Both halves again, as two stretches a project may hold.)
            auto two = t.toXml();
            while (auto* e = two->getChildByName ("Found"))
                two->removeChildElement (e, true);
            while (auto* e = two->getChildByName ("Note"))
                two->removeChildElement (e, true);
            const auto span = t.found[0];
            const int cut = (span.start + span.end) / 2;
            for (const auto& [a, b] : { std::pair { span.start, cut - 1 }, std::pair { cut + 1, span.end } })
                for (const char* tag : { "Found", "Note" })
                {
                    auto* e = two->createNewChildElement (tag);
                    e->setAttribute ("start", a);
                    e->setAttribute ("end", b);
                }
            w3->analyseNow();
            const bool read = w3->session.applyXml (*two) && w3->session.notes.size() == 2 && w3->session.found.size() == 2;
            w3->roll.select ({ 0, 1 });
            w3->roll.mergeSelected();
            test::check (read && w3->session.notes.size() == 1 && w3->session.isAddedNote (0) && w3->roll.removeAddedSelected() && w3->session.notes.empty() && w3->session.found.empty(),
                         "two added notes merged into one are taken away as one");
        }

        // a damaged project: the stretch is lost, or thousands of splinters are in its place
        auto lost = s.toXml();
        while (auto* e = lost->getChildByName ("Found"))
            lost->removeChildElement (e, true);
        test::check (s.applyXml (*lost) && s.notes.size() == had && s.contour.midi == contourBefore, "a project that lost the stretch of an added note opens without that note");
        for (int i = 0; i < 1000; ++i)
        {
            auto* e = lost->createNewChildElement ("Found");
            e->setAttribute ("start", i);
            e->setAttribute ("end", i + 1);
        }
        test::check (s.applyXml (*lost) && s.found.empty() && s.contour.midi == contourBefore, "stretches too short to be a note are not read");
    }
}
} // namespace

void section3()
{
    std::printf ("\n[3] the window\n");
    editNotes();
    singerOffTheGrid();
    liveAmount();
    notesChangeUnderADrag();
    turnAKnob();
    navigate();
    seek();
    transition();
    addMissedNote();
}
