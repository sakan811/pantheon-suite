// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The session (undo, partial rendering, project files, export), the player, and the real window driven with synthetic mouse
// events and key presses. Headless: no window is shown and no audio device is opened.
//
//   OrpheusUiCheck

#include "Check.h"
#include "TestSignals.h"
#include "UI/MainComponent.h"

using namespace orpheus;
using namespace orpheus::gui;

namespace
{
juce::MouseEvent mouse (juce::Component& c, juce::Point<float> at, juce::Point<float> downAt, bool dragged, juce::ModifierKeys mods = {}, int clicks = 1)
{
    return { juce::Desktop::getInstance().getMainMouseSource(), at, mods,
             juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
             juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
             juce::MouseInputSource::defaultTiltY, &c, &c, juce::Time::getCurrentTime(),
             downAt, juce::Time::getCurrentTime(), clicks, dragged };
}

void dragFrom (juce::Component& view, juce::Point<float> from, juce::Point<float> to, juce::ModifierKeys mods = {})
{
    view.mouseDown (mouse (view, from, from, false, mods));
    for (int step = 1; step <= 8; ++step)
        view.mouseDrag (mouse (view, from + (to - from) * ((float) step / 8.0f), from, true, mods));
    view.mouseUp (mouse (view, to, from, true, mods));
}

void click (juce::Component& view, juce::Point<float> at, juce::ModifierKeys mods = {})
{
    view.mouseDown (mouse (view, at, at, false, mods));
    view.mouseUp (mouse (view, at, at, false, mods));
}

void doubleClick (juce::Component& view, juce::Point<float> at)
{
    view.mouseDown (mouse (view, at, at, false, {}, 2));
    view.mouseDoubleClick (mouse (view, at, at, false, {}, 2));
    view.mouseUp (mouse (view, at, at, false, {}, 2));
}

// What the window told the user instead of opening a dialog, and what it asked (the answer is gAnswer).
std::vector<juce::String> gErrors, gAsked;
bool gAnswer = false;

std::unique_ptr<MainComponent> makeBare()
{
    auto w = std::make_unique<MainComponent> (false);
    w->setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
    w->reportError = [] (const juce::String& m) { gErrors.push_back (m); };
    w->ask = [] (const juce::String& message, const juce::String&, std::function<void()> onOk)
    {
        gAsked.push_back (message);
        if (gAnswer)
            onOk();
    };
    return w;
}

// Lets the message loop run until the analysis the window started has been adopted.
void waitIdle (MainComponent& w)
{
    for (int waited = 0; w.isBusy() && waited < 120000; waited += 20)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
}

std::unique_ptr<MainComponent> makeWindow (bool chromatic = false, double detune = 0.0)
{
    auto w = makeBare();
    auto notes = test::outOfTunePhrase();
    if (detune != 0.0) // every note on the same off-grid: the singer is flat or sharp all the way through
        for (auto& n : notes)
        {
            n.midi = std::round (n.midi) + detune;
            n.vibratoCents = n.driftCents = 0.0; // a note that wanders has no single pitch to be off by
        }
    const auto voice = test::sing (notes, 7.0);
    juce::AudioBuffer<float> audio (1, (int) voice.audio.size());
    std::copy (voice.audio.begin(), voice.audio.end(), audio.getWritePointer (0));
    w->session.adoptAudio (std::move (audio), voice.rate, juce::File ("phrase.wav"));
    w->analyseNow();
    w->session.key.root = 0;
    w->session.key.scale = chromatic ? kChromatic : kMajor;
    return w;
}

bool sameAudio (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples())
        return false;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        if (std::memcmp (a.getReadPointer (ch), b.getReadPointer (ch), sizeof (float) * (size_t) a.getNumSamples()) != 0)
            return false;
    return true;
}

juce::Point<float> centreOf (MainComponent& w, size_t note) { return w.roll.noteRect (w.session.notes[note]).getCentre(); }
juce::KeyPress key (int code, juce::ModifierKeys mods = {}) { return { code, mods, 0 }; }
juce::KeyPress character (juce::juce_wchar c, juce::ModifierKeys mods = {}) { return { (int) c, mods, c }; }
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    std::printf ("Orpheus UI check\n");
    test::check (ui::hasEditorAspect (MainComponent::kDesignWidth, MainComponent::kDesignHeight), "the window is drawn at 16:10, the shape of every plugin");

    // ---- [1] the session ----------------------------------------------------------------------------------------------
    std::printf ("\n[1] session\n");
    {
        auto w = makeWindow();
        auto& s = w->session;
        test::check (s.notes.size() == 9, test::fmt ("the nine sung notes are found (%zu)", s.notes.size()));
        const auto detected = detectKey (s.notes);
        test::check (detected.root == 0 && ! detected.minor, test::fmt ("the key of the phrase is found: %s %s", kNoteNames[detected.root], detected.minor ? "minor" : "major"));
        test::check (sameAudio (s.output, s.source), "before any edit the output is the source, bit for bit");

        s.correct (1.0f);
        bool onGrid = true;
        for (const auto& n : s.notes)
            onGrid = onGrid && std::fabs (n.target - std::round (n.target)) < 1e-4f && s.key.allows ((int) std::lround (n.target));
        test::check (onGrid, "Correct all puts every note on a note of C major");
        test::check (! sameAudio (s.output, s.source), "and the audio changes");
        juce::AudioBuffer<float> corrected;
        corrected.makeCopyOf (s.output);

        s.notes[3].target += 0.35f;
        s.changed (s.notes[3].start, s.notes[3].end);
        juce::AudioBuffer<float> partial;
        partial.makeCopyOf (s.output);
        s.changedAll();
        test::check (sameAudio (partial, s.output), "after moving one note, rebuilding only that note gives the same audio as rebuilding everything");

        s.notes[3].target -= 0.35f;
        s.changed (s.notes[3].start, s.notes[3].end);
        test::check (sameAudio (corrected, s.output), "moving it back gives the corrected audio again");

        test::check (s.undo(), "undo works");
        bool untouched = true;
        for (const auto& n : s.notes)
            untouched = untouched && ! n.edited();
        test::check (untouched && sameAudio (s.output, s.source), "undoing Correct all gives the original audio again, bit for bit");
        test::check (s.redo() && sameAudio (s.output, corrected), "redo brings the correction back");
        s.undo();
        test::check (! s.canUndo() && s.canRedo(), "undo and redo know where they are");

        // a project file
        s.correct (0.6f);
        s.notes[2].vibrato = 0.4f;
        s.notes[2].formant = 1.5f;
        s.notes[4].gainDb = -3.0f;
        s.changedAll();
        s.key.root = 7;
        s.key.scale = 8; // Mixolydian
        s.key.a4Hz = 432.0;
        const auto xml = s.toXml();
        auto w2 = makeWindow();
        const bool applied = w2->session.applyXml (*xml);
        bool same = applied && w2->session.notes.size() == s.notes.size();
        for (size_t i = 0; same && i < s.notes.size(); ++i)
            same = std::fabs (w2->session.notes[i].target - s.notes[i].target) < 1e-5f && std::fabs (w2->session.notes[i].vibrato - s.notes[i].vibrato) < 1e-6f
                   && std::fabs (w2->session.notes[i].formant - s.notes[i].formant) < 1e-6f && std::fabs (w2->session.notes[i].gainDb - s.notes[i].gainDb) < 1e-6f;
        test::check (same && w2->session.key.root == 7 && w2->session.key.a4Hz == 432.0 && sameAudio (w2->session.output, s.output), "a saved project, applied to the same recording, gives the same notes, key and audio");
        juce::XmlElement wrong ("Orpheus");
        wrong.setAttribute ("frames", 5);
        test::check (! w2->session.applyXml (wrong), "a project for another recording is refused");

        // the file
        const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("orpheus-check.wav");
        juce::String error;
        test::check (s.exportWav (tmp, error), test::fmt ("export writes a WAV %s", error.toRawUTF8()));
        Session read;
        const bool loaded = read.load (tmp, error);
        double worst = 0.0;
        for (int i = 0; loaded && i < s.output.getNumSamples(); ++i)
            worst = std::max (worst, (double) std::fabs (read.source.getSample (0, i) - s.output.getSample (0, i)));
        test::check (loaded && read.numSamples() == s.numSamples() && worst < 1.0e-6, test::fmt ("read back, it is the corrected audio to 24-bit accuracy (%.2e)", worst));
        tmp.deleteFile();
    }

    // ---- [2] playback ---------------------------------------------------------------------------------------------------
    std::printf ("\n[2] player\n");
    {
        auto w = makeWindow();
        auto& s = w->session;
        s.correct (1.0f);
        auto& p = w->playback;
        juce::AudioBuffer<float> block (2, 512);
        juce::AudioSourceChannelInfo info (&block, 0, 512);
        p.setNextReadPosition (20000);
        p.getNextAudioBlock (info);
        bool matches = true;
        for (int i = 0; i < 512; ++i)
            matches = matches && block.getSample (0, i) == s.output.getSample (0, 20000 + i) && block.getSample (1, i) == block.getSample (0, i);
        test::check (matches && p.position() == 20512, "plays the corrected audio (a mono recording on both channels)");
        p.corrected.store (false);
        p.setNextReadPosition (20000);
        p.getNextAudioBlock (info);
        matches = true;
        for (int i = 0; i < 512; ++i)
            matches = matches && block.getSample (0, i) == s.source.getSample (0, 20000 + i);
        test::check (matches, "ORIGINAL plays the recording as it was, at the same position");
        p.corrected.store (true);
        p.loopStart.store (1000);
        p.loopEnd.store (1300);
        p.looping.store (true);
        p.setNextReadPosition (1200);
        p.getNextAudioBlock (info);
        test::check (block.getSample (0, 100) == s.output.getSample (0, 1000) && p.position() >= 1000 && p.position() < 1300, "a loop wraps at its end");
        p.looping.store (false);
        p.setNextReadPosition (s.numSamples() - 100);
        p.getNextAudioBlock (info);
        test::check (block.getSample (0, 200) == 0.0f, "at the end of the recording it plays silence");
        p.playTone (69.0);
        p.getNextAudioBlock (info);
        test::check (block.getMagnitude (0, 512) > 0.01f, "the reference tone sounds");
    }

    // ---- [3] the window -------------------------------------------------------------------------------------------------
    std::printf ("\n[3] the window\n");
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

    {
        // seeking and the clock, without a device
        auto w = makeWindow();
        w->seek (48000);
        test::check (w->playback.position() == 48000, "seek moves the playhead");
        click (w->roll, { (float) w->roll.xOfSample (96000.0), (float) w->roll.kRulerHeight / 2.0f });
        test::check (std::abs (w->playback.position() - 96000) < 400, "a click on the ruler moves the playhead there");
    }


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

    // ---- a note the detector missed is added by hand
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

    // ---- [4] files, limits, and the tools of the editing session -----------------------------------------------------
    std::printf ("\n[4] files and tools\n");
    {
        const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("orpheus-check-" + juce::String (juce::Time::currentTimeMillis()));
        dir.createDirectory();
        const auto take = dir.getChildFile ("take");
        take.createDirectory();
        const auto wav = take.getChildFile ("phrase.wav");
        juce::String error;
        {
            auto src = makeWindow();
            test::check (src->session.exportWav (wav, error) && wav.existsAsFile(), "a recording is written to a WAV for the file checks");
            // exportWav goes through a temporary file: nothing is left beside the result, and an existing file is replaced
            test::check (src->session.exportWav (wav, error) && take.getNumberOfChildFiles (juce::File::findFiles, "*") == 1, "exporting over an existing file replaces it and leaves no temporary file behind");
            test::check (! src->session.exportWav (dir.getChildFile ("no/such/folder/x.wav"), error) && error.isNotEmpty(), "an export that cannot be written says so");
        }

        // a bad file dropped during an analysis neither cancels it nor stops the playback
        {
            auto w = makeBare();
            w->loadFile (wav);
            test::check (w->isBusy(), "opening a recording starts its analysis");
            const auto junk = dir.getChildFile ("junk.wav");
            junk.replaceWithText ("this is not audio");
            gErrors.clear();
            w->loadFile (junk);
            test::check (w->isBusy() && gErrors.size() == 1 && gErrors[0].contains ("Cannot read"), "a file that is not audio is refused, and the analysis that is running goes on");
            waitIdle (*w);
            test::check (w->session.isAnalysed() && w->session.notes.size() == 9, "which then finishes (the nine notes)");
            gErrors.clear();
            w->loadFile (junk);
            test::check (w->session.isAnalysed() && ! w->isBusy() && w->session.notes.size() == 9 && gErrors.size() == 1, "and a bad file after it leaves the open recording and its notes alone");
            test::check (w->windowTitle() == "Orpheus - phrase.wav", "the window is titled by its file");

            // dirty marker, and asking before edits are lost
            auto& s = w->session;
            test::check (! s.dirty(), "an opened recording is not 'edited'");
            s.correct (1.0f);
            test::check (s.dirty() && w->windowTitle().endsWithChar ('*'), "an edit marks the session unsaved, with a star in the title");
            s.undo();
            test::check (! s.dirty(), "undoing back to where it was is clean again");
            s.correct (1.0f);
            gAsked.clear();
            gAnswer = false;
            w->loadFile (wav);
            test::check (gAsked.size() == 1 && gAsked[0].contains ("not saved") && ! w->isBusy(), "opening a file over unsaved edits asks first; 'cancel' opens nothing");
            gAnswer = true;
            w->loadFile (wav);
            test::check (w->isBusy(), "and agreeing opens it");
            waitIdle (*w);
            gAnswer = false;
            test::check (! s.dirty(), "the new recording starts clean");

            // Save, silently, to the project it has; relative path and fingerprint in the file
            s.correct (1.0f);
            s.notes[3].gainDb = -4.0f;
            s.changedAll();
            const auto project = take.getChildFile ("phrase.orpheus");
            int titles = 0;
            w->onTitleChanged = [&titles] { ++titles; };
            test::check (w->saveTo (project) && ! s.dirty() && titles >= 1, "Save As writes the project, marks it saved and changes the title");
            const auto xml = juce::XmlDocument::parse (project);
            test::check (xml != nullptr && xml->getStringAttribute ("sourceRelative") == "phrase.wav" && xml->getStringAttribute ("fingerprint").isNotEmpty(), "the project holds the path relative to itself and a fingerprint of the audio");
            test::check (take.getNumberOfChildFiles (juce::File::findFiles, "*.orpheus") == 1 && take.getNumberOfChildFiles (juce::File::findFiles, "*") == 2, "a save leaves no temporary file");
            s.notes[2].gainDb = 3.0f;
            s.changedAll();
            test::check (s.dirty(), "an edit after the save is unsaved again");
            test::check (w->keyPressed (character ('s', juce::ModifierKeys (juce::ModifierKeys::commandModifier))) && ! s.dirty(), "Cmd+S saves to the project without asking where");
            const auto saved = juce::XmlDocument::parse (project);
            test::check (saved != nullptr && saved->getNumChildElements() == 9, "and the file has the nine notes");
            double gain2 = 0.0;
            int idx = 0;
            for (const auto* e : saved->getChildWithTagNameIterator ("Note"))
                if (idx++ == 2)
                    gain2 = e->getDoubleAttribute ("gain");
            test::check (std::fabs (gain2 - 3.0) < 1e-6, "Cmd+S wrote the edit made after the first save");

            // the project, with its folder moved: found by the relative path
            const auto moved = dir.getChildFile ("moved");
            test::check (take.moveFileTo (moved), "(the folder with the audio and the project is moved)");
            auto w2 = makeBare();
            gErrors.clear();
            w2->loadFile (moved.getChildFile ("phrase.orpheus"));
            waitIdle (*w2);
            test::check (gErrors.empty() && w2->session.isAnalysed() && w2->session.notes.size() == 9 && std::fabs (w2->session.notes[3].gainDb + 4.0f) < 1e-5f,
                         "a project whose folder has moved is found by its relative path and brings its edits");
            test::check (! w2->session.dirty() && w2->windowTitle() == "Orpheus - phrase.orpheus", "a loaded project is clean, and titled by the project");

            // the audio alone has moved: the window asks where it is, and the project opens on it with its edits
            {
                const auto elsewhere = dir.getChildFile ("elsewhere");
                const auto movedProject = moved.getChildFile ("phrase.orpheus"), movedWav = moved.getChildFile ("phrase.wav"), newWav = elsewhere.getChildFile ("renamed take.wav");
                elsewhere.createDirectory();
                test::check (movedWav.moveFileTo (newWav), "(the audio alone is moved, and renamed)");
                auto w5 = makeBare();
                juce::File asked;
                juce::File answer;
                w5->locateAudio = [&] (const juce::File& missing, std::function<void (const juce::File&)> found) { asked = missing; if (answer != juce::File()) found (answer); };
                gErrors.clear();
                w5->loadFile (movedProject);
                test::check (asked.getFileName() == "phrase.wav" && ! w5->isBusy() && ! w5->session.isLoaded() && gErrors.empty(), "a project whose audio is gone asks where it is; no answer opens nothing");
                answer = dir.getChildFile ("another.wav");
                {
                    auto other = makeWindow (false, 0.3);
                    test::check (other->session.exportWav (answer, error), "(another take)");
                }
                w5->loadFile (movedProject);
                test::check (gErrors.size() == 1 && gErrors[0].contains ("different recording") && ! w5->session.isLoaded(), "another recording is refused as the project's audio");
                gErrors.clear();
                answer = newWav;
                // an older project has no fingerprint: a file of another length is refused before it takes the open recording's place
                {
                    const auto older = moved.getChildFile ("older.orpheus");
                    auto text = juce::XmlDocument::parse (movedProject);
                    text->removeAttribute ("fingerprint");
                    text->writeTo (older);
                    const auto shorter = dir.getChildFile ("shorter.wav");
                    juce::AudioBuffer<float> samples;
                    double rate = 0.0;
                    juce::WavAudioFormat format;
                    test::check (Session::read (newWav, samples, rate, error), "(read)");
                    std::unique_ptr<juce::OutputStream> out (shorter.createOutputStream());
                    if (auto writer = format.createWriterFor (out, juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (samples.getNumChannels()).withBitsPerSample (24)))
                        writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples() / 2);
                    answer = shorter;
                    w5->loadFile (older);
                    test::check (gErrors.size() == 1 && ! w5->session.isLoaded(), "an older project refuses a file of another length, and nothing is opened");
                    gErrors.clear();
                    answer = newWav;
                }
                // an answer that comes after something else was opened is too late
                {
                    std::function<void (const juce::File&)> late;
                    auto w6 = makeBare();
                    w6->locateAudio = [&] (const juce::File&, std::function<void (const juce::File&)> found) { late = std::move (found); };
                    w6->loadFile (movedProject);
                    w6->loadFile (newWav);
                    waitIdle (*w6);
                    late (newWav);
                    test::check (! w6->isBusy() && w6->windowTitle() == "Orpheus - renamed take.wav", "a late answer does not replace what was opened since");
                }
                w5->loadFile (movedProject);
                waitIdle (*w5);
                test::check (gErrors.empty() && w5->session.isAnalysed() && w5->session.notes.size() == 9 && std::fabs (w5->session.notes[3].gainDb + 4.0f) < 1e-5f, "the file that is pointed out opens with every edit");
                test::check (w5->session.dirty(), "... and counts as unsaved, since the project still names the old place");
                test::check (w5->saveTo (movedProject) && ! w5->session.dirty(), "(saved)");
                asked = juce::File();
                w5->loadFile (movedProject);
                waitIdle (*w5);
                test::check (asked == juce::File() && w5->session.file == newWav && ! w5->session.dirty(), "saved, the project knows the new place");
                test::check (newWav.copyFileTo (movedWav), "(the audio is back for the checks below)");
                const auto xmlBack = juce::XmlDocument::parse (movedProject);
                xmlBack->setAttribute ("source", movedWav.getFullPathName());
                xmlBack->setAttribute ("sourceRelative", "phrase.wav");
                xmlBack->writeTo (movedProject);
            }

            // same name, other audio: refused by the fingerprint, with the open recording left as it was
            {
                auto other = makeWindow (false, 0.3);
                test::check (other->session.exportWav (moved.getChildFile ("phrase.wav"), error), "(the audio file is replaced by another take)");
            }
            gErrors.clear();
            const auto before = w2->session.notes.size();
            w2->loadFile (moved.getChildFile ("phrase.orpheus"));
            test::check (! w2->isBusy() && gErrors.size() == 1 && gErrors[0].contains ("different recording") && w2->session.notes.size() == before, "a project whose audio is another take is refused, and the open recording stays");
            // ... while one from before fingerprints (nothing but the frame count) still loads
            auto old = juce::XmlDocument::parse (moved.getChildFile ("phrase.orpheus"));
            old->removeAttribute ("fingerprint");
            old->removeAttribute ("sourceRelative");
            old->setAttribute ("source", moved.getChildFile ("phrase.wav").getFullPathName());
            const auto oldFile = moved.getChildFile ("old.orpheus");
            old->writeTo (oldFile);
            gErrors.clear();
            w2->loadFile (oldFile);
            waitIdle (*w2);
            test::check (w2->session.isAnalysed() && w2->session.notes.size() > 0, "a project without a fingerprint (an older one) is still opened");

            // One whose notes do not fit the recording is refused after the audio has opened: the window must not take its file for the one Save writes to.
            old->setAttribute ("frames", old->getIntAttribute ("frames") + 1);
            const auto misfit = moved.getChildFile ("misfit.orpheus");
            old->writeTo (misfit);
            gErrors.clear();
            w2->loadFile (misfit);
            waitIdle (*w2);
            test::check (gErrors.size() == 1 && w2->session.isAnalysed() && w2->windowTitle() == "Orpheus - phrase.wav", "a project that does not fit its recording is refused, and Save has no project file to write over (the window is titled by the audio)");
        }

        // applyXml: what a hand-edited or damaged project can do
        {
            auto w = makeWindow();
            auto& s = w->session;
            auto xml = s.toXml();
            test::check (s.applyXml (*xml), "(the project of this recording applies)");
            xml->setAttribute ("fingerprint", "123abc");
            test::check (! s.applyXml (*xml), "a project with another fingerprint is refused by applyXml too");
            xml->removeAttribute ("fingerprint");
            xml->setAttribute ("a4", 1000.0);
            xml->setAttribute ("glide", 5000.0);
            // notes out of order, one overlapping its neighbour, one with NaN and absurd values
            const auto a = *xml->getChildByName ("Note");
            xml->deleteAllChildElementsWithTagName ("Note");
            const auto note = [&] (int start, int end, double target)
            {
                auto* e = xml->createNewChildElement ("Note");
                e->setAttribute ("start", start);
                e->setAttribute ("end", end);
                e->setAttribute ("target", target);
            };
            const int first = a.getIntAttribute ("start");
            note (first + 400, first + 500, 70.0);
            note (first, first + 100, 60.0);
            note (first + 50, first + 150, 61.0);   // overlaps the one before it: dropped
            note (first + 200, first + 300, 9999.0); // absurd: held to the model's range
            auto* nan = xml->createNewChildElement ("Note");
            nan->setAttribute ("start", first + 600);
            nan->setAttribute ("end", first + 700);
            nan->setAttribute ("target", "nan");
            nan->setAttribute ("gain", 400.0);
            test::check (s.applyXml (*xml) && s.notes.size() == 4, test::fmt ("a project's notes are put in order and the overlapping one dropped (%zu notes)", s.notes.size()));
            bool ordered = true;
            for (size_t i = 1; i < s.notes.size(); ++i)
                ordered = ordered && s.notes[i - 1].end <= s.notes[i].start;
            test::check (ordered && s.notes[0].start == first, "... in order and without overlap");
            test::check (std::fabs (s.notes[2].target - s.notes[2].centre) <= kMaxShiftSemitones + 1e-4f && s.notes[3].target == s.notes[3].centre && s.notes[3].gainDb == 12.0f,
                         "an absurd or NaN target is held to the range, an absurd gain to the knob's");
            test::check (s.key.a4Hz == kMaxA4Hz && s.glideMs == 200.0, "the reference pitch and the glide are held to the knobs' ranges (one constant for the A4 range)");
        }

        // TRANSITION in a project: written per note, read back, and a project from before the attribute opens at 0
        {
            auto w = makeWindow();
            auto& s = w->session;
            s.notes[2].transition = 0.7f;
            s.changedAll();
            auto xml = s.toXml();
            auto w2 = makeWindow();
            const bool applied = w2->session.applyXml (*xml);
            test::check (applied && std::fabs (w2->session.notes[2].transition - 0.7f) < 1e-6f && w2->session.notes[1].transition == 0.0f,
                         "a project keeps TRANSITION per note (70 % on one note, 0 on the others)");
            for (auto* e : xml->getChildWithTagNameIterator ("Note"))
                e->removeAttribute ("transition");
            auto w3 = makeWindow();
            test::check (w3->session.applyXml (*xml) && w3->session.notes[2].transition == 0.0f, "a project from before the attribute opens with TRANSITION 0");
        }

        // the split that cannot happen
        {
            auto w = makeWindow();
            auto& s = w->session;
            s.correct (1.0f);
            s.undo();
            test::check (s.canRedo(), "(undone: there is a redo step)");
            const auto edge = (juce::int64) s.notes[2].start * s.contour.hop + s.contour.hop;
            w->roll.select ({ 2 });
            test::check (! w->roll.splitAtSample (edge) && s.canRedo() && ! s.canUndo(), "a split too close to the edge of a note is refused and leaves undo and redo as they were");
        }

        // limits on the target
        {
            auto w = makeWindow (true);
            auto& s = w->session;
            w->roll.fitToSession();
            w->refreshInspector();
            const auto from = centreOf (*w, 1);
            dragFrom (w->roll, from, from - juce::Point<float> (0.0f, (float) w->roll.rowH * 90.0f));
            test::check (s.notes[1].target <= s.notes[1].centre + kMaxShiftSemitones + 1e-4f && s.notes[1].target > s.notes[1].centre + 10.0f,
                         test::fmt ("dragging a note 90 rows up stops %.1f semitones above its sung pitch", s.notes[1].target - s.notes[1].centre));
            w->roll.select ({ 4 });
            for (int i = 0; i < 40; ++i)
                w->keyPressed (key (juce::KeyPress::upKey));
            test::check (std::fabs (s.notes[4].target - (s.notes[4].centre + kMaxShiftSemitones)) < 1e-3f, "so does the Up key, held down");
            bool finite = true;
            for (int ch = 0; ch < s.output.getNumChannels(); ++ch)
                for (int i = 0; i < s.output.getNumSamples(); ++i)
                    finite = finite && std::isfinite (s.output.getSample (ch, i));
            test::check (finite, "and the audio stays finite");
        }

        // Export never writes over the recording, and a name with a dot keeps all of it
        {
            const auto take = dir.getChildFile ("take.wav");
            const auto voice = test::sing (test::outOfTunePhrase(), 7.0);
            juce::AudioBuffer<float> audio (1, (int) voice.audio.size());
            for (size_t i = 0; i < voice.audio.size(); ++i)
                audio.setSample (0, (int) i, voice.audio[i] * 0.3f);
            {
                juce::WavAudioFormat wav;
                std::unique_ptr<juce::OutputStream> stream (take.createOutputStream());
                auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (voice.rate).withNumChannels (1).withBitsPerSample (24));
                writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
            }
            juce::MemoryBlock original, now; // bytes: as text a WAV ends at its first zero
            take.loadFileAsData (original);
            auto w = makeBare();
            w->session.adoptAudio (std::move (audio), voice.rate, take);
            w->analyseNow();
            for (auto& n : w->session.notes)
                n.gainDb = 3.0f;
            w->session.changedAll();
            const auto untouched = [&] { now.reset(); take.loadFileAsData (now); return original.getSize() > 100000 && now == original; };
            const auto link = dir.getChildFile ("link.wav");
            const bool linked = take.createSymbolicLink (link, true);
            gErrors.clear();
            w->exportTo (take);
            w->exportTo (dir.getChildFile ("take"));
            w->exportTo (link);
            test::check (linked && gErrors.size() == 3 && gErrors[0].contains ("destroy the original") && untouched(), "EXPORT onto the recording, by its name, without the extension or through a link, is refused and the take is left as it was");

            const auto other = dir.getChildFile ("Mix 1.wav"), dotted = dir.getChildFile ("Mix 1.5.wav");
            other.replaceWithText ("someone else's");
            gErrors.clear();
            gAsked.clear();
            gAnswer = false;
            w->exportTo (dir.getChildFile ("Mix 1.5"));
            const auto first = dotted.getSize();
            test::check (first > 100000 && gAsked.empty() && gErrors.empty() && other.loadFileAsString() == "someone else's", "'Mix 1.5' is exported as 'Mix 1.5.wav', and 'Mix 1.wav' is left alone");
            dotted.replaceWithText ("in the way");
            w->exportTo (dir.getChildFile ("Mix 1.5"));
            test::check (gAsked.size() == 1 && gAsked[0].contains ("Mix 1.5.wav") && dotted.loadFileAsString() == "in the way", "a file the dialog could not ask about, as the extension was added after it, is asked about; 'cancel' writes nothing");
            gAnswer = true;
            w->exportTo (dir.getChildFile ("Mix 1.5"));
            test::check (dotted.getSize() == first, "... and 'replace' writes it");

            // The same for the file dialogs themselves: a name chosen in one that came up for another recording.
            {
                const auto dialog = w->askWhere;
                std::vector<std::function<void (const juce::File&)>> answers;
                w->askWhere = [&answers] (const juce::String&, const juce::File&, const juce::String&, std::function<void (const juce::File&)> done) { answers.push_back (std::move (done)); };
                w->saveAs();
                w->chooseAndExport();
                const auto project = dir.getChildFile ("Dialog.orpheus"), wav = dir.getChildFile ("Dialog.wav");
                test::check (answers.size() == 2, "(both dialogs are up)");
                w->loadFile (dotted); // opened from outside
                waitIdle (*w);
                gErrors.clear();
                answers[0] (project);
                answers[1] (wav);
                test::check (w->session.file == dotted && ! project.exists() && ! wav.exists() && gErrors.size() == 2 && gErrors[0].contains ("Another recording"),
                             "a name chosen in Save As or Export after another recording was opened writes nothing, and says so");
                answers.clear();
                gErrors.clear();
                w->saveAs();
                w->chooseAndExport();
                answers[0] ({});
                answers[1] ({});
                test::check (gErrors.empty() && ! project.exists() && ! wav.exists(), "... Cancel writes and says nothing");
                answers[0] (project);
                answers[1] (wav);
                test::check (project.existsAsFile() && wav.getSize() > 100000 && gErrors.empty(), "... and with the recording it came up for, it writes");
                answers.clear();
                w->reanalyse();
                const bool analysing = w->isBusy() && w->session.isAnalysed();
                w->saveAs();
                w->chooseAndExport();
                test::check (analysing && answers.empty(), "neither dialog comes up while the recording is analysed again");
                waitIdle (*w);
                w->askWhere = dialog;
                w->loadFile (take);
                waitIdle (*w);
                for (auto& n : w->session.notes)
                    n.gainDb = 3.0f;
                w->session.changedAll();
            }

            // An answer that comes after another recording was opened writes nothing: here the file to replace is that recording
            for (auto& n : w->session.notes)
                n.gainDb = 3.0f;
            w->session.changedAll();
            dotted.replaceWithData (original.getData(), original.getSize());
            const auto usual = w->ask;
            std::function<void()> late, lateSave;
            const auto inTheWay = dir.getChildFile ("Late 1.5.orpheus");
            inTheWay.replaceWithText ("in the way");
            w->ask = [&late] (const juce::String&, const juce::String&, std::function<void()> onOk) { late = std::move (onOk); };
            w->saveChosen (dir.getChildFile ("Late 1.5"));
            lateSave = std::move (late);
            late = nullptr;
            w->exportTo (dir.getChildFile ("Mix 1.5"));
            w->ask = usual;
            gAnswer = true;
            gErrors.clear();
            w->loadFile (dotted);
            waitIdle (*w);
            const bool opened = w->session.file == dotted && late != nullptr && lateSave != nullptr;
            if (opened)
            {
                for (auto& n : w->session.notes)
                    n.gainDb = 3.0f; // else the export is the same bytes again
                w->session.changedAll();
                late();
                lateSave();
            }
            now.reset(); // loadFileAsData adds to what is there
            dotted.loadFileAsData (now);
            test::check (opened && now == original, "'replace' answered after that file was opened as the recording does not write over it");
            test::check (opened && inTheWay.loadFileAsString() == "in the way" && gErrors.size() == 2, "... nor is a project saved under a name chosen for another recording, and both are said");

            const auto otherProject = dir.getChildFile ("Song 1.orpheus"), project = dir.getChildFile ("Song 1.5.orpheus");
            otherProject.replaceWithText ("someone else's");
            gAsked.clear();
            gAnswer = false;
            w->saveChosen (dir.getChildFile ("Song 1.5"));
            const auto saved = project.loadFileAsString();
            test::check (saved.isNotEmpty() && gAsked.empty() && otherProject.loadFileAsString() == "someone else's", "Save As keeps 'Song 1.5' too");
            project.replaceWithText ("in the way");
            w->saveChosen (dir.getChildFile ("Song 1.5"));
            test::check (gAsked.size() == 1 && project.loadFileAsString() == "in the way", "... and asks before it replaces a file the dialog did not ask about");
        }

        // peak, clip warning, export
        {
            auto w = makeBare();
            auto notes = test::outOfTunePhrase();
            const auto voice = test::sing (notes, 7.0);
            juce::AudioBuffer<float> audio (1, (int) voice.audio.size());
            float peak = 0.0f;
            for (const float v : voice.audio)
                peak = std::max (peak, std::fabs (v));
            for (size_t i = 0; i < voice.audio.size(); ++i)
                audio.setSample (0, (int) i, voice.audio[i] * 0.8f / peak);
            w->session.adoptAudio (std::move (audio), voice.rate, juce::File ("loud.wav"));
            w->analyseNow();
            test::check (std::fabs (w->session.outputPeak() - 0.8f) < 1e-4f, test::fmt ("the output peak is read off the audio (%.3f)", w->session.outputPeak()));
            test::check (w->notes().empty(), "a take at -2 dB: nothing to warn about");
            for (auto& n : w->session.notes)
                n.gainDb = 12.0f;
            w->session.changedAll();
            test::check (w->session.outputPeak() > 1.5f && ui::hasNote (w->notes(), "will clip", ui::Severity::warning), test::fmt ("GAIN +12 dB on every note takes it to %.1f: the strip warns that it will clip", w->session.outputPeak()));
            const auto target = dir.getChildFile ("loud_tuned.wav");
            gAsked.clear();
            gAnswer = false;
            w->exportTo (target);
            test::check (gAsked.size() == 1 && gAsked[0].contains ("peaks at +") && ! target.existsAsFile(), "EXPORT of a result that clips asks first; 'cancel' writes nothing");
            gAnswer = true;
            w->exportTo (target);
            test::check (target.existsAsFile(), "and 'export anyway' writes it");
            // Past full scale and in the way: two questions, and yes to the first is not yes to the second
            const auto inTheWay = dir.getChildFile ("Loud 1.5.wav");
            inTheWay.replaceWithText ("in the way");
            const auto usual = w->ask;
            std::vector<juce::String> asked;
            w->ask = [&asked] (const juce::String& message, const juce::String&, std::function<void()> onOk)
            {
                asked.push_back (message);
                if (asked.size() == 1)
                    onOk();
            };
            w->exportTo (dir.getChildFile ("Loud 1.5"));
            w->ask = usual;
            test::check (asked.size() == 2 && asked[0].contains ("peaks at +") && asked[1].contains ("Loud 1.5.wav") && inTheWay.loadFileAsString() == "in the way", "'export anyway' still asks before it replaces a file");
            gAnswer = false;
            w->session.resetNotes();
            gAsked.clear();
            w->exportTo (dir.getChildFile ("quiet.wav"));
            test::check (gAsked.empty() && dir.getChildFile ("quiet.wav").existsAsFile(), "a result that does not clip is exported without a question");

            // 'export anyway' answered after another recording was opened: that one is not written under the name chosen for this one
            for (auto& n : w->session.notes)
                n.gainDb = 12.0f;
            w->session.changedAll();
            const auto never = dir.getChildFile ("late.wav"), next = dir.getChildFile ("quiet.wav");
            std::function<void()> late;
            w->ask = [&late] (const juce::String&, const juce::String&, std::function<void()> onOk) { late = std::move (onOk); };
            w->exportTo (never);
            w->ask = usual;
            gAnswer = true;
            w->loadFile (next);
            waitIdle (*w);
            const bool opened = w->session.file == next && late != nullptr;
            if (opened)
                late();
            test::check (opened && ! never.exists(), "'export anyway' answered after another recording was opened writes nothing");
            gAnswer = false;
        }

        // the voice range
        {
            test::check (analysisSettingsFor (0).minHz == 65.0 && analysisSettingsFor (0).maxHz == 1100.0 && analysisSettingsFor (1).maxHz == 400.0 && analysisSettingsFor (3).minHz == 200.0,
                         "the voice ranges map to the tracker's limits (wide is the tracker's own)");
            auto w = makeWindow();
            auto& s = w->session;
            const auto highest = [&]
            {
                double top = 0.0;
                for (int f = 0; f < s.contour.numFrames(); ++f)
                    if (s.contour.isVoiced (f))
                        top = std::max<double> (top, s.contour.midi[(size_t) f]);
                return top;
            };
            const double wide = highest();
            s.correct (1.0f);
            gAsked.clear();
            gAnswer = false;
            w->rangeBox.setSelectedId (2, juce::sendNotificationSync);
            test::check (s.voiceRange == 1 && s.analysedRange == 0, "choosing LOW in the box sets the range for the next analysis only");
            w->reanalyseButton.onClick();
            test::check (gAsked.size() == 1 && gAsked[0].contains ("not saved") && ! w->isBusy(), "RE-ANALYSE over edits asks first");
            gAnswer = true;
            w->reanalyseButton.onClick();
            waitIdle (*w);
            gAnswer = false;
            test::check (s.analysedRange == 1 && highest() < hzToMidi (400.0 * 1.06) && wide > 68.5, test::fmt ("re-analysed LOW (65 to 400 Hz) the contour tops out at MIDI %.1f, wide found %.1f", highest(), wide));
            bool clean = ! s.dirty();
            for (const auto& n : s.notes)
                clean = clean && ! n.edited();
            test::check (clean, "and the edits are gone");
            const auto saved = s.toXml();
            test::check (saved->getIntAttribute ("range") == 1, "the range the notes were found with is saved in the project");
            // a project of another range is analysed with it
            const auto lowWav = dir.getChildFile ("low.wav"), lowProject = dir.getChildFile ("low.orpheus");
            s.exportWav (lowWav, error);
            auto w3 = makeBare();
            w3->loadFile (lowWav);
            waitIdle (*w3);
            w3->session.voiceRange = 1;
            w3->reanalyseButton.onClick();
            waitIdle (*w3);
            w3->saveTo (lowProject);
            auto w4 = makeBare();
            w4->loadFile (lowProject);
            waitIdle (*w4);
            test::check (w4->session.voiceRange == 1 && w4->session.analysedRange == 1 && w4->rangeBox.getSelectedId() == 2, "opening that project analyses with its range, and the box shows it");
        }

        // selecting by how far off, zooming to the selection, copy and paste
        {
            auto w = makeWindow();
            auto& s = w->session;
            auto& roll = w->roll;
            int expected = 0;
            for (const auto& n : s.notes)
                expected += std::fabs (s.key.snap (n.target) - n.target) * 100.0 > 15.0 ? 1 : 0;
            const int found = roll.selectOffScale (15.0);
            test::check (found == expected && found > 0 && (int) roll.selectedIndices().size() == found, test::fmt ("SELECT finds the %d notes more than 15 ct off the scale", found));
            for (const auto i : roll.selectedIndices())
                test::check (std::fabs (s.key.snap (s.notes[i].target) - s.notes[i].target) * 100.0 > 15.0, test::fmt ("... note %zu is one of them", i));
            s.correct (1.0f);
            roll.select ({ 1 });
            test::check (roll.selectOffScale (5.0) == 0 && roll.selectedIndices() == std::vector<size_t> { 1 }, "after Correct all none is off, and the selection is left alone");
            w->offBox.setSelectedId (5, juce::dontSendNotification);
            s.resetNotes();
            w->selectOffButton.onClick();
            test::check (! roll.selectedIndices().empty(), "the SELECT button uses the limit in the box");

            roll.fitToSession();
            roll.select ({ 7 });
            const double visible = roll.visibleSeconds();
            w->keyPressed (character ('z'));
            const double t0 = s.notes[7].start * s.contour.hop / s.sampleRate, t1 = s.notes[7].end * s.contour.hop / s.sampleRate;
            test::check (roll.visibleSeconds() < visible * 0.5 && roll.scrollSec <= t0 && roll.scrollSec + roll.visibleSeconds() >= t1, test::fmt ("Z zooms to the selected note (%.1f s shown instead of %.1f)", roll.visibleSeconds(), visible));
            const auto r = roll.noteRect (s.notes[7]);
            test::check (roll.graphArea().toFloat().contains (r), "and the note is on screen, in time and in pitch");
            w->keyPressed (character ('f'));

            // copy and paste of one note's settings
            s.notes[2].target = s.notes[2].centre + 0.6f;
            s.notes[2].drift = 0.5f;
            s.notes[2].vibrato = 0.3f;
            s.notes[2].formant = -2.0f;
            s.notes[2].gainDb = 2.5f;
            s.changedAll();
            roll.select ({ 2, 3 });
            w->keyPressed (character ('c', juce::ModifierKeys (juce::ModifierKeys::commandModifier)));
            test::check (! w->hasCopiedSettings(), "COPY with two notes selected copies nothing");
            roll.select ({ 2 });
            w->copyButton.onClick();
            test::check (w->hasCopiedSettings(), "COPY takes the settings of the one selected note");
            roll.select ({ 4, 5 });
            const bool wasClean = ! s.notes[4].edited();
            w->keyPressed (character ('v', juce::ModifierKeys (juce::ModifierKeys::commandModifier)));
            bool ok = wasClean;
            for (const size_t i : { (size_t) 4, (size_t) 5 })
                ok = ok && std::fabs (s.notes[i].shift() - 0.6f) < 1e-5f && s.notes[i].drift == 0.5f && s.notes[i].vibrato == 0.3f && s.notes[i].formant == -2.0f && s.notes[i].gainDb == 2.5f;
            test::check (ok, "PASTE puts shift (the same distance from each note's own pitch), drift, vibrato, formant and gain on every selected note");
            w->undo();
            test::check (! s.notes[4].edited() && ! s.notes[5].edited() && s.notes[2].edited(), "and one undo takes the paste back from both");
        }

        // recent files, and the last one again
        {
            const auto store = dir.getChildFile ("recent.txt");
            RecentFiles list (store);
            list.add (dir.getChildFile ("moved/phrase.wav"));
            list.add (dir.getChildFile ("low.wav"));
            list.add (dir.getChildFile ("moved/phrase.wav"));
            list.add (dir.getChildFile ("gone.wav"));
            RecentFiles again (store);
            const auto files = again.files();
            test::check (files.size() == 2 && files[0] == dir.getChildFile ("moved/phrase.wav") && files[1] == dir.getChildFile ("low.wav"),
                         "the recent list is newest first, without repeats, without files that are gone, and is kept in its file");
            {
                RecentFiles many (dir.getChildFile ("many.txt"));
                for (int i = 0; i < 12; ++i)
                {
                    const auto f = dir.getChildFile ("f" + juce::String (i) + ".wav");
                    f.replaceWithText ("x");
                    many.add (f);
                }
                test::check (many.files().size() == RecentFiles::kMax && many.last() == dir.getChildFile ("f11.wav"), "the list holds the last eight");
            }
            auto w = makeBare();
            w->recent = RecentFiles (store);
            w->reopenLast();
            test::check (w->isBusy() && w->session.file == again.last(), "REOPEN LAST opens the file used last");
            waitIdle (*w);
            test::check (w->session.isAnalysed(), "(and it analyses)");
            test::check (w->recent.last() == again.last(), "opening a file puts it first");
        }
        dir.deleteRecursively();
    }

    {
        // Advice: the notes that keep the editor from being used for the wrong job
        using ui::Severity;
        const auto has = [] (const std::vector<ui::Note>& n, const char* word, Severity sev) { return ui::hasNote (n, word, sev); };
        AdviceInput fine;
        fine.hasAudio = true; fine.notes = 9; fine.shortestNoteMs = 300.0;
        test::check (adviceFor (fine).empty(), "a recording with notes, nothing edited: nothing to say");
        auto in = fine; in.hasAudio = false;
        test::check (has (adviceFor (in), "Open a recording", Severity::info), "no recording: say what to open and that it is one voice");
        in = fine; in.busy = true;
        test::check (has (adviceFor (in), "Analysing", Severity::info), "while analysing: say so");
        in = fine; in.playingOriginal = true;
        test::check (has (adviceFor (in), "ORIGINAL is lit", Severity::warning), "ORIGINAL lit: a warning");
        in = fine; in.unsaved = true;
        test::check (has (adviceFor (in), "not saved", Severity::warning), "edits not saved: a warning");
        in.unsaved = false;
        test::check (! has (adviceFor (in), "not saved", Severity::warning), "... which saving takes away");
        in = fine; in.outputPeakDb = 2.5;
        test::check (has (adviceFor (in), "peaks at +2.5 dB", Severity::warning), "a result past full scale: it will clip");
        in.outputPeakDb = -0.5;
        test::check (adviceFor (in).empty(), "... and just under it, nothing to say");
        in = fine; in.largestShiftSemitones = 8.0;
        test::check (has (adviceFor (in), "8 semitones", Severity::warning), "a shift of 8 semitones: the voice changes character");
        in = fine; in.shortestNoteMs = 60.0;
        test::check (has (adviceFor (in), "under 100 ms", Severity::info), "a 60 ms note may be a mis-cut");

        size_t longest = 0;
        for (int mask = 0; mask < 128; ++mask)
        {
            AdviceInput all;
            all.hasAudio = true; all.notes = 9; all.playingOriginal = mask & 1; all.unsaved = mask & 2; all.outputPeakDb = (mask & 64) ? 12.3 : -6.0; all.largestShiftSemitones = (mask & 4) ? 12.0 : 0.0;
            all.shortestNoteMs = (mask & 8) ? 50.0 : 300.0; all.busy = mask & 16; all.hasAudio = ! (mask & 32);
            for (auto& n : adviceFor (all))
                longest = std::max (longest, n.text.size());
        }
        test::check ((int) longest <= ui::kMaxNoteChars, test::fmt ("the longest note is %d characters (a line holds %d)", (int) longest, ui::kMaxNoteChars));

        auto w = makeWindow();
        test::check (w->notes().empty(), "a window with the phrase open and nothing done: no warning");
        w->originalButton.setToggleState (true, juce::sendNotification);
        test::check (has (w->notes(), "ORIGINAL is lit", Severity::warning), "ORIGINAL pressed in the window reaches its notes");
        w->originalButton.setToggleState (false, juce::sendNotification);
        w->session.correct (1.0f);
        test::check (has (w->notes(), "not saved", Severity::warning), "Correct all without saving: the edits are not saved");
        test::check (w->guideButton.isVisible() && std::strlen (guideText()) > 400 && std::string (guideText()).find ("NOT FOR") != std::string::npos,
                     "the GUIDE button is there and its text says what the app is not for");
    }

    return test::finish ("OrpheusUiCheck");
}
