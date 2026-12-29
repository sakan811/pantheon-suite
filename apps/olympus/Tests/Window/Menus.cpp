// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The menus of the ruler, the clips, the tracks, the markers, the lanes and Lib.

#include "../WindowSupport.h"

void section72()
{
    // [72] The ruler's menu: a tempo at the nearest beat, a time signature at the nearest bar line, and what is there edited, removed or made to glide.
    std::printf ("[72] The ruler's menu adds, edits and removes tempos and time signatures and turns a glide on; the first ones stay; a refusal says why and changes nothing; each change is one undo step\n");
    {
        using View = ArrangeView;
        juce::String error;
        auto w = makeCleanWindow();
        auto& view = w->arrange;
        w->addTracks ({ makeWav ("ruler.wav", 48000 * 60).getFullPathName() });
        auto& map = w->session.tempo;
        const auto xOf = [&] (double beat) { return view.sampleXForTest ((juce::int64) std::llround (map.beatsToSamples (beat))); };
        const auto spotAt = [&] (double beat, int y) { return view.rulerSpotForTest ({ xOf (beat) + 1, y }); };
        const auto answer = [&] (const View::RulerSpot& spot, int action, const char* text) { view.openRulerActionForTest (spot, action); view.finishOpenDialogForTest (true, text); };
        const auto item = [&] (const View::RulerSpot& spot, int action, bool& enabled, bool& ticked)
        {
            const auto menu = view.rulerMenuForTest (spot);
            juce::PopupMenu::MenuItemIterator it (menu);
            while (it.next())
                if (it.getItem().itemID == action) { enabled = it.getItem().isEnabled; ticked = it.getItem().isTicked; return true; }
            return false;
        };
        const auto offers = [&] (const View::RulerSpot& spot, int action) { bool on = false, tick = false; return item (spot, action, on, tick) && on; };
        const auto describe = [&] { return juce::String (map.describe()); };
        const auto start = describe();
        gErrors.clear();

        // a right-click opens the menu and leaves the playhead alone
        view.playhead = 12000.0;
        view.mouseDown (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), juce::Point<int> (xOf (2.0), 10).toFloat(), juce::ModifierKeys::rightButtonModifier, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                          &view, &view, juce::Time::getCurrentTime(), juce::Point<int> (xOf (2.0), 10).toFloat(), juce::Time::getCurrentTime(), 1, false));
        test::check (view.rulerMenuAsked != nullptr && std::abs (view.rulerMenuAsked->beat - 2.0) < 1.0e-9 && std::abs (view.playhead - 12000.0) < 1.0e-9, "a right-click on the ruler asks for the menu of that beat and does not move the playhead");

        // S1: a tempo at the nearest beat
        auto spot = spotAt (3.2, 30);
        test::check (spot.tempo == -1 && std::abs (spot.beat - 3.0) < 1.0e-9 && offers (spot, View::setTempoHere) && ! offers (spot, View::removeTempoHere), "a click near beat 3 is about a new tempo at beat 3");
        answer (spot, View::setTempoHere, "90");
        test::check (map.points.size() == 2 && map.points[1].beat == 3.0 && map.points[1].bpm == 90.0, "the tempo is added there");
        spot = view.rulerSpotForTest ({ xOf (3.0) + 20, 5 });
        test::check (spot.tempo == 1, "a click on the flag's number is about that tempo");
        answer (spot, View::setTempoHere, "95.5");
        test::check (map.points.size() == 2 && map.points[1].bpm == 95.5, "and edits it");
        bool on = false, ticked = false;
        test::check (item (spot, View::rampFromHere, on, ticked) && ! on, "the last tempo has nothing to glide to");
        const auto first = spotAt (0.0, 5);
        view.openRulerActionForTest (first, View::rampFromHere);
        test::check (map.rampsFrom (0) && item (first, View::rampFromHere, on, ticked) && on && ticked, "the first tempo glides to the next, and the menu ticks it");
        view.openRulerActionForTest (first, View::rampFromHere);
        test::check (! map.rampsFrom (0), "and no longer");

        // S2: the first ones stay
        test::check (first.tempo == 0 && first.meter == 0 && offers (first, View::setTempoHere) && offers (first, View::setMeterHere) && ! offers (first, View::removeTempoHere) && ! offers (first, View::removeMeterHere),
                     "the first tempo and time signature can be edited and not removed");
        answer (first, View::setTempoHere, "100");
        answer (first, View::setMeterHere, "6/8");
        test::check (map.points[0].bpm == 100.0 && map.meters.size() == 1 && map.meters[0].numerator == 6 && map.meters[0].denominator == 8, "edited");
        test::check (std::abs (spotAt (1.4, 30).beat - 1.5) < 1.0e-9, "in 6/8 the beat is an eighth");

        // S3: a time signature at the nearest bar line, with a flag
        spot = spotAt (3.4, 30);
        test::check (spot.bar == 2 && spot.meter == -1, "a click a little after bar 2 is about bar 2");
        const auto pictureOf = [&view, &xOf]
        {
            const juce::Rectangle<int> flag (xOf (3.0), 24, 30, 12);
            const auto image = view.createComponentSnapshot (flag);
            int lit = 0;
            for (int y = 0; y < image.getHeight(); ++y)
                for (int x = 0; x < image.getWidth(); ++x)
                    if (const auto c = image.getPixelAt (x, y); colourDistance (c, colours::accent) < colourDistance (c, colours::background)) ++lit;
            return lit;
        };
        const int unlit = pictureOf();
        answer (spot, View::setMeterHere, "3/4");
        test::check (map.meters.size() == 2 && map.meters[1].bar == 2 && map.meters[1].numerator == 3, "the time signature is added there");
        test::check (pictureOf() > unlit + 20, "and its flag is drawn");
        spot = view.rulerSpotForTest ({ xOf (map.meterStartBeat (1)) + 20, 30 });
        test::check (spot.meter == 1 && spot.bar == 2 && offers (spot, View::removeMeterHere), "a click on its flag is about it");

        // S4: refusals, and one undo step each
        const auto kept = describe();
        const int undoable = w->editor.undoDepthForTest();
        for (const char* bad : { "", "fast", "19", "301", "-90" }) answer (first, View::setTempoHere, bad);
        for (const char* bad : { "", "3", "3/5", "0/4", "33/4", "3/4/4", "a/b", "/4" }) answer (spot, View::setMeterHere, bad);
        test::check (gErrors.size() == 13 && describe() == kept && w->editor.undoDepthForTest() == undoable, "a tempo or a time signature that cannot be is refused with a message, and nothing changes");
        gErrors.clear();
        view.openRulerActionForTest (spot, View::removeMeterHere);
        test::check (map.meters.size() == 1 && w->editor.undoDepthForTest() == undoable + 1, "the time signature is removed in one step");
        view.openRulerActionForTest (spot, View::removeMeterHere);
        test::check (map.meters.size() == 1 && gErrors.empty(), "a menu's answer for one that has gone does nothing");
        view.openRulerActionForTest (spotAt (3.0, 5), View::removeTempoHere);
        test::check (map.points.size() == 1 && w->editor.undoDepthForTest() == undoable + 2, "the tempo too");
        int steps = 0;
        while (w->editor.undo() && steps < 50) if (++steps; describe() == start && map.points.size() == 1) break;
        test::check (describe() == start && steps == 9, "nine changes, nine steps back to the start: " + juce::String (steps));

        // a glide goes with the tempo it led to, and does not come back with a later one
        answer (spotAt (4.0, 30), View::setTempoHere, "90");
        view.openRulerActionForTest (spotAt (0.0, 5), View::rampFromHere);
        view.openRulerActionForTest (spotAt (4.0, 5), View::removeTempoHere);
        answer (spotAt (6.0, 30), View::setTempoHere, "90");
        test::check (map.points.size() == 2 && ! map.rampsFrom (0), "a removed glide does not come back with a tempo added later");

        // zoomed out, a click beside a tempo is about it; one scrolled off the left edge takes no click
        const int px = xOf (6.0);
        for (int i = 0; i < 40; ++i) view.zoomBy (0.7);
        test::check (view.rulerSpotForTest ({ xOf (0.0) + 3, 30 }).tempo == 0 && view.rulerSpotForTest ({ xOf (6.0) - 2, 30 }).tempo >= 0 && xOf (6.0) < px, "zoomed out, a click a few pixels beside a tempo is about it");
        view.zoomToFit();
        view.scrollTo (0);
        w->editor.setTempo (2.0, 100.0, error);
        view.zoomBy (20.0 * 100.0 / (view.sampleXForTest (24000 * 100) - view.sampleXForTest (0))); // 20 px to a beat: the click below is nearest to the next one
        const double perPixel = 48000.0 / (view.sampleXForTest (48000) - view.sampleXForTest (0));
        view.scrollTo ((juce::int64) (map.beatsToSamples (2.0) + 10.0 * perPixel));
        const int gone = xOf (2.0);
        test::check (gone < View::kHeaderWidth && view.rulerSpotForTest ({ View::kHeaderWidth + 6, 5 }).tempo == -1, "a flag scrolled off the edge takes no click (" + juce::String (gone) + ")");
        view.zoomToFit();
        w->editor.removeTempo (1, error);

        // OK with nothing typed keeps a tempo of more decimals than the box shows; a render refuses
        w->editor.setTempo (6.0, 93.4567, error);
        const int depth = w->editor.undoDepthForTest();
        auto fine = spotAt (6.0, 5);
        answer (fine, View::setTempoHere, "93.46");
        test::check (fine.tempo == 1 && map.points[1].bpm == 93.4567 && w->editor.undoDepthForTest() == depth, "OK with nothing typed changes nothing");
        gErrors.clear();
        view.openRulerActionForTest (fine, View::setTempoHere);
        w->session.renderBusy = true;
        view.finishOpenDialogForTest (true, "70");
        view.openRulerActionForTest (fine, View::removeTempoHere);
        w->session.renderBusy = false;
        test::check (gErrors.size() == 2 && gErrors[0].contains ("render is running") && map.points.size() == 2 && map.points[1].bpm == 93.4567, "during a render the ruler's menu refuses with a message");
        gErrors.clear();
        view.openRulerActionForTest (fine, View::removeTempoHere);

        // a frozen track with a beat-locked clip refuses the tempo that would move it
        test::check (w->editor.setClipLock (0, 0, true, error) && w->editor.moveClip (0, 0, 48000, error), "(a beat-locked clip away from the start)");
        w->session.tracks[0]->frozen = true;
        answer (spotAt (0.0, 5), View::setTempoHere, "80");
        test::check (gErrors.size() == 1 && describe() == start, "a tempo that would move a frozen track's clip says why and changes nothing");
        w->session.tracks[0]->frozen = false;
    }
}

void section73()
{
    // [73] The clip menus: a MIDI clip is muted, renamed and locked to its beat, an audio clip locked; the menu ticks a lock that is on.
    std::printf ("[73] A MIDI clip's menu mutes, renames and locks it, an audio clip's menu locks it; a lock that is on is ticked; a muted MIDI clip is drawn as a muted audio clip and stays muted after save and open\n");
    {
        juce::String error;
        auto w = makeCleanWindow();
        auto& view = w->arrange;
        w->addTracks ({ makeWav ("menu.wav").getFullPathName() });
        press (w->addMidiButton);
        w->editor.addMidiClip (1, 6000, 96000, "Riff", error);
        w->editor.addMidiNote (1, 0, 0.0, 1.0, 60, 100, error);
        w->refreshNow();
        const auto item = [&] (bool midi, int id)
        {
            const auto menu = view.clipMenuForTest ({ midi ? 1 : 0, 0, midi });
            juce::PopupMenu::MenuItemIterator it (menu);
            while (it.next())
                if (it.getItem().itemID == id) return it.getItem().text + (it.getItem().isTicked ? " (ticked)" : "");
            return juce::String ("none");
        };
        const auto& mc = w->session.tracks[1]->midiClips[0];
        const auto& clip = w->session.tracks[0]->clips[0];
        // how far the clip's body, away from its name and note, is from the veil a muted clip is covered with
        const auto shade = [&] (int track)
        {
            const auto img = view.createComponentSnapshot (view.getLocalBounds());
            const int top = view.getLocalPoint (view.trackHeaderForTest (track), juce::Point<int>()).y;
            return img.getPixelAt (view.sampleXForTest (90000), top + 60).withAlpha (1.0f);
        };
        w->editor.moveClip (0, 0, 80000, error);
        const auto midiBefore = shade (1), audioBefore = shade (0);
        const int depth = w->editor.undoDepthForTest();
        test::check (item (true, 5) == "Mute" && item (true, 6) == "Rename..." && item (true, 7) == "Lock to beats" && item (false, 16) == "Lock to beats", "the menus offer them, unticked");
        view.openMidiClipActionForTest ({ 1, 0 }, 5);
        view.openClipActionForTest ({ 0, 0 }, 5);
        const auto midiAfter = shade (1), audioAfter = shade (0);
        test::check (mc.mute && w->editor.undoLabel() == "Mute clip" && item (true, 5) == "Unmute", "Mute mutes the MIDI clip, and the menu then says Unmute");
        const auto toVeil = [] (juce::Colour c) { return colourDistance (c, colours::panelEdge); };
        test::check (toVeil (midiAfter) < toVeil (midiBefore) * 0.7f && toVeil (audioAfter) < toVeil (audioBefore) * 0.7f,
                     test::fmt ("a muted MIDI clip is veiled as a muted audio clip is (distance to the veil %d to %d, audio %d to %d)",
                                toVeil (midiBefore), toVeil (midiAfter), toVeil (audioBefore), toVeil (audioAfter)));

        view.openMidiClipActionForTest ({ 1, 0 }, 6);
        test::check (view.hasOpenDialog(), "Rename... asks for the name");
        view.finishOpenDialogForTest (true, " Hook ");
        test::check (mc.name == "Hook" && w->editor.undoLabel() == "Rename MIDI clip", "and gives it");
        gErrors.clear();
        view.openMidiClipActionForTest ({ 1, 0 }, 6);
        view.finishOpenDialogForTest (true, "  ");
        test::check (mc.name == "Hook" && gErrors.size() == 1, "an empty name is refused with a message");
        view.openMidiClipActionForTest ({ 1, 0 }, 6);
        w->editor.moveMidiClip (1, 0, 12000, error);
        view.finishOpenDialogForTest (true, "Other");
        test::check (mc.name == "Hook", "a clip that moved while the box was open is not renamed");
        w->editor.undo();

        view.openMidiClipActionForTest ({ 1, 0 }, 7);
        view.openClipActionForTest ({ 0, 0 }, 16);
        test::check (mc.beatLocked && clip.beatLocked && item (true, 7) == "Lock to beats (ticked)" && item (false, 16) == "Lock to beats (ticked)", "Lock to beats locks each, and is ticked");
        const auto project = tempFolder().getChildFile ("menu.olympus");
        test::check (w->saveTo (project), "(saved)");
        auto opened = makeCleanWindow();
        test::check (opened->openProject (project) && opened->session.tracks[1]->midiClips[0].mute && opened->session.tracks[1]->midiClips[0].name == "Hook", "opened again it is still muted, under its name");
        view.openMidiClipActionForTest ({ 1, 0 }, 7);
        view.openClipActionForTest ({ 0, 0 }, 16);
        test::check (! mc.beatLocked && ! clip.beatLocked && item (true, 7) == "Lock to beats" && item (false, 16) == "Lock to beats", "and again unlocks it");
        w->editor.undo();
        w->editor.undo();
        gErrors.clear();
        w->session.renderBusy = true;
        view.openMidiClipActionForTest ({ 1, 0 }, 5);
        view.openMidiClipActionForTest ({ 1, 0 }, 7);
        view.openClipActionForTest ({ 0, 0 }, 16);
        w->session.renderBusy = false;
        test::check (gErrors.size() == 3 && mc.mute && mc.beatLocked && clip.beatLocked, "during a render they refuse with a message");
        gErrors.clear();
        view.openMidiClipActionForTest ({ 1, 0 }, 5);
        int steps = 0;
        while (w->editor.undoDepthForTest() > depth && w->editor.undo()) ++steps;
        test::check (steps == 6 && ! mc.mute && mc.name == "Riff" && ! mc.beatLocked, "each is one undo step: " + std::to_string (steps));
    }
}

void section79()
{
    // [79] What an audio clip's menu and keys do, on a MIDI clip: split at the playhead, duplicate, copy and cut, alone and with audio clips.
    std::printf ("[79] A MIDI clip is split at the playhead, duplicated, copied and cut as an audio clip is, from its menu and from the keys, alone and together with audio clips, each one undo step\n");
    {
        juce::String error;
        auto w = makeCleanWindow();
        auto& view = w->arrange;
        w->addTracks ({ makeWav ("both.wav").getFullPathName() });
        press (w->addMidiButton);
        w->editor.addMidiClip (1, 0, 96000, "Riff", error);
        w->editor.addMidiNote (1, 0, 0.0, 4.0, 60, 100, error);
        w->refreshNow();
        const auto& audio = w->session.tracks[0]->clips;
        const auto& midi = w->session.tracks[1]->midiClips;
        const auto audioLength = audio[0].length;
        const auto selection = [&] { return view.selectedClips; };
        const auto selectMidi = [&] { view.clearSelection(); view.selectedMidi = { 1, 0 }; };
        const auto undoOne = [&] (int depth) { const bool one = w->editor.undoDepthForTest() == depth + 1; w->editor.undo(); w->refreshNow(); return one && w->editor.undoDepthForTest() == depth; };
        const int depth = w->editor.undoDepthForTest();
        const auto at = juce::jmin ((juce::int64) 24000, audioLength / 2);

        view.playhead = (double) at;
        selectMidi();
        view.splitAtPlayhead();
        test::check (midi.size() == 2 && midi[0].length == at && midi[1].start == at && midi[1].end() == 96000 && audio.size() == 1 && selection() == std::vector<ClipRef> { { 1, 1, true } },
                     "S splits the selected MIDI clip alone, and selects the right half");
        test::check (undoOne (depth) && midi.size() == 1, "in one undo step");

        view.clearSelection();
        view.splitAtPlayhead();
        test::check (midi.size() == 2 && audio.size() == 2 && audio[1].start == at && midi[1].start == at, "S with nothing selected splits the audio and the MIDI clip under the playhead");
        test::check (undoOne (depth) && midi.size() == 1 && audio.size() == 1, "in one undo step");

        gErrors.clear();
        view.playhead = (double) (audioLength + 96000);
        view.splitAtPlayhead();
        test::check (gErrors.size() == 1 && gErrors[0].contains ("No clip is under the playhead"), "past every clip S says that none is under the playhead");
        w->editor.moveClip (0, 0, 480000, error);
        w->refreshNow();
        gErrors.clear();
        view.playhead = 24000.0;
        view.clearSelection();
        view.splitAtPlayhead();
        test::check (gErrors.empty() && midi.size() == 2, "over a MIDI clip alone it splits it and says nothing");
        w->editor.undo();
        w->session.tracks[1]->frozen = true;
        view.splitAtPlayhead();
        w->session.tracks[1]->frozen = false;
        test::check (gErrors.size() == 1 && gErrors[0].contains ("frozen") && midi.size() == 1, "a frozen track's MIDI clip is not split, and the message says why");
        w->editor.undo();
        w->refreshNow();

        // the menu
        const auto items = [&] (ClipRef ref)
        {
            juce::StringArray names;
            const auto menu = view.clipMenuForTest (ref);
            for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
                if (! it.getItem().isSeparator) names.add (it.getItem().text);
            return names;
        };
        const auto midiItems = items ({ 1, 0, true }), audioItems = items ({ 0, 0, false });
        const auto run = midiItems.indexOf ("Split at playhead"), audioRun = audioItems.indexOf ("Split at playhead");
        bool sameOrder = run >= 0 && audioRun >= 0;
        for (int i = 0; i < 5; ++i) sameOrder = sameOrder && midiItems[run + i] == audioItems[audioRun + i];
        test::check (sameOrder && midiItems[run + 3] == "Cut", "the MIDI clip's menu has Split at playhead, Duplicate, Copy, Cut and Mute in the audio clip's order: " + midiItems.joinIntoString (", ").toStdString());

        view.playhead = 24000.0;
        view.clearSelection();
        view.openMidiClipActionForTest ({ 1, 0 }, 8);
        test::check (midi.size() == 2 && audio.size() == 1 && selection() == std::vector<ClipRef> { { 1, 1, true } } && undoOne (depth), "Split at playhead splits that clip only and selects the right half");
        gErrors.clear();
        view.playhead = 200000.0;
        view.openMidiClipActionForTest ({ 1, 0 }, 8);
        test::check (midi.size() == 1 && gErrors.size() == 1 && gErrors[0].contains ("not inside that clip"), "with the playhead elsewhere it says so");
        view.openMidiClipActionForTest ({ 1, 0 }, 9);
        test::check (midi.size() == 2 && midi[1].start == 96000 && midi[1].notes.size() == 1 && selection() == std::vector<ClipRef> { { 1, 1, true } } && undoOne (depth), "Duplicate puts a copy after it and selects it");
        selectMidi();
        view.openMidiClipActionForTest ({ 1, 0 }, 10);
        test::check (w->editor.clipboardCount() == 1 && w->editor.clipboardTrack() == 1 && midi.size() == 1 && w->editor.undoDepthForTest() == depth && view.selectedCount() == 1, "Copy takes it to the clipboard and changes nothing");
        w->editor.clearClipboard();
        view.openMidiClipActionForTest ({ 1, 0 }, 11);
        test::check (midi.empty() && w->editor.clipboardCount() == 1 && view.selectedCount() == 0, "Cut takes it to the clipboard, away from the track and out of the selection");
        test::check (undoOne (depth) && midi.size() == 1, "in one undo step");

        // Cmd+D
        const juce::KeyPress cmdD ('d', juce::ModifierKeys::commandModifier, 0);
        selectMidi();
        w->keyPressed (cmdD);
        test::check (midi.size() == 2 && midi[1].start == 96000 && selection() == std::vector<ClipRef> { { 1, 1, true } } && undoOne (depth), "Cmd+D duplicates one MIDI clip and selects the copy");
        const std::vector<ClipRef> mixed { { 0, 0, false }, { 1, 0, true } };
        view.selectedClips = mixed;
        w->keyPressed (cmdD);
        test::check (audio.size() == 2 && midi.size() == 2 && audio[1].start == audioLength && midi[1].start == 96000 && selection() == std::vector<ClipRef> { { 0, 1, false }, { 1, 1, true } },
                     "Cmd+D on an audio and a MIDI clip duplicates both and selects the copies");
        test::check (undoOne (depth) && audio.size() == 1 && midi.size() == 1, "in one undo step");
        for (const int frozen : { 0, 1 })
        {
            view.selectedClips = mixed;
            gErrors.clear();
            w->session.tracks[(size_t) frozen]->frozen = true;
            w->keyPressed (cmdD);
            w->session.tracks[(size_t) frozen]->frozen = false;
            test::check (audio.size() == 1 && midi.size() == 1 && gErrors.size() == 1 && gErrors[0].contains ("frozen") && w->editor.undoDepthForTest() == depth,
                         test::fmt ("with the %s clip's track frozen nothing is duplicated, and one message says why", frozen == 0 ? "audio" : "MIDI"));
        }
    }
}

void section82()
{
    // [82] What only the server could do is in the window's menus: each choice through the menu's own action, one undo step each.
    std::printf ("[82] The menus of the track, the clip, the marker, the lane, the plugin, the piano roll and Lib: solo isolate and safe, mute point, width, playlists, copied plugins, conform, stretch, silence, ripple, effects, beat lock, insert point, scenes, strum, parallel tracks\n");
    {
        juce::String error;
        const auto settingsFile = takesFolder().getChildFile ("settings.xml");
        settingsFile.getParentDirectory().createDirectory();
        auto w = makeWindow (true, settingsFile);
        auto& view = w->arrange;
        view.headlessDialogs = true;
        w->addTracks ({ makeWav ("menu-a.wav").getFullPathName(), makeWav ("menu-b.wav").getFullPathName() });
        w->editor.addPlugin (0, "Test Gain", -1, error);
        w->session.projectFile = takesFolder().getChildFile ("menus").getChildFile ("menus.olympus");
        w->session.projectFile.getParentDirectory().createDirectory();
        w->refreshNow();
        const auto track = [&w] (int i) -> Track& { return *w->session.tracks[(size_t) i]; };
        // the ids a menu offers that can be chosen, its submenus included
        const std::function<bool (const juce::PopupMenu&, int, bool)> offers = [&offers] (const juce::PopupMenu& menu, int id, bool ticked)
        {
            for (juce::PopupMenu::MenuItemIterator it (menu, true); it.next();)
                if (it.getItem().itemID == id) return it.getItem().isEnabled && it.getItem().isTicked == ticked;
            return false;
        };
        const auto undone = [&w] (const char* label)
        {
            const bool named = w->editor.undoLabel() == label;
            if (! named) std::printf ("      (the step is '%s')\n", w->editor.undoLabel().toRawUTF8());
            w->undoEdit();
            return named;
        };
        gErrors.clear();

        // the track's switches and width
        test::check (offers (view.trackNameMenuItems (0), ArrangeView::menuSoloIsolate, false) && offers (view.trackNameMenuItems (0), ArrangeView::menuSoloSafe, false)
                         && offers (view.trackNameMenuItems (0), ArrangeView::menuMutePreSends, true) && offers (view.trackNameMenuItems (0), ArrangeView::menuWidthFirst, true),
                     "the track's menu shows the switches and the width as they are");
        view.trackMenuAction (0, ArrangeView::menuSoloIsolate);
        test::check (track (0).soloIsolate && offers (view.trackNameMenuItems (0), ArrangeView::menuSoloIsolate, true), "solo isolate goes on and is ticked");
        w->undoEdit();
        test::check (! track (0).soloIsolate, "one undo takes it back");
        view.trackMenuAction (0, ArrangeView::menuSoloSafe);
        test::check (track (0).soloSafe, "solo safe goes on");
        w->undoEdit();
        view.trackMenuAction (0, ArrangeView::menuMutePreSends);
        test::check (! track (0).soloSafe && ! track (0).mutePreSends, "the mute point moves");
        w->undoEdit();
        view.trackMenuAction (0, ArrangeView::menuWidthFirst + 4);
        test::check (track (0).mutePreSends && juce::exactlyEqual (track (0).width, 0.0f), "Mono is a width of 0");
        view.trackMenuAction (0, ArrangeView::menuWidthOther);
        view.finishOpenDialogForTest (true, "35%");
        test::check (std::abs (track (0).width - 0.35f) < 1e-6f && offers (view.trackNameMenuItems (0), ArrangeView::menuWidthOther, true), "Other takes a number of per cent, and is ticked for it");
        view.trackMenuAction (0, ArrangeView::menuWidthOther);
        view.finishOpenDialogForTest (true, "wide");
        test::check (std::abs (track (0).width - 0.35f) < 1e-6f && gErrors.size() == 1, "a word is refused, and told");
        w->undoEdit();
        w->undoEdit();
        test::check (juce::exactlyEqual (track (0).width, 1.0f), "each width is one undo step");

        // playlists
        const auto clipsBefore = track (0).clips.size();
        view.selected = { 0, 0 };
        view.trackMenuAction (0, ArrangeView::menuPlaylistNew);
        test::check (track (0).playlists.size() == 2 && track (0).activePlaylist == 1 && track (0).clips.empty() && view.selectedCount() == 0, "a new playlist is empty and plays, and the selection lets go");
        view.trackMenuAction (0, ArrangeView::menuPlaylistRename);
        view.finishOpenDialogForTest (true, "second");
        test::check (track (0).playlistNames()[1] == "second", "the playing one is renamed");
        view.trackMenuAction (0, ArrangeView::menuPlaylistFirst);
        test::check (track (0).activePlaylist == 0 && track (0).clips.size() == clipsBefore && offers (view.trackNameMenuItems (0), ArrangeView::menuPlaylistFirst, true)
                         && offers (view.trackNameMenuItems (0), ArrangeView::menuPlaylistDeleteFirst + 1, false), "the first plays again, with its clips");
        view.trackMenuAction (0, ArrangeView::menuPlaylistDeleteFirst + 1);
        test::check (track (0).playlists.size() == 1 && undone ("Delete playlist") && track (0).playlists.size() == 2, "the other is deleted, and undo brings it back");
        view.trackMenuAction (0, ArrangeView::menuPlaylistCopy);
        test::check (track (0).playlists.size() == 3 && track (0).clips.size() == clipsBefore && undone ("New playlist"), "a copy starts with the playing clips");

        // the chain of one track on another, and the insert point
        w->openEditor (0, 0);
        view.trackMenuAction (0, ArrangeView::menuCopyChainFirst + 1);
        test::check (track (1).chain.size() == 1 && w->openEditors() == 0 && undone ("Copy chain") && track (1).chain.empty(), "the plugins are copied to the other track");
        w->choosePoint (0, 0, true);
        test::check (track (0).chain[0]->postFader && undone ("Plugin post-fader") && ! track (0).chain[0]->postFader, "a plugin goes after the fader, and back");

        // the clip: stretch, pitch, effects, silence, ripple
        gErrors.clear();
        const auto clip = [&track] (int i = 0) -> Clip& { return track (0).clips[(size_t) i]; };
        const auto length = clip().length;
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipStretch);
        view.finishOpenDialogForTest (true, "150");
        test::check (std::abs ((double) clip().length / (double) length - 1.5) < 0.001 && offers (view.clipMenuForTest ({ 0, 0 }), ArrangeView::clipUnstretch, false), "150% is half as long again");
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipPitch);
        view.finishOpenDialogForTest (true, "-3");
        test::check (clip().pitch == -3.0 && clip().stretch == 1.5, "a pitch keeps the length");
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipPitch);
        view.finishOpenDialogForTest (true, "30");
        test::check (clip().pitch == -3.0 && gErrors.size() == 1, "a pitch out of range is refused, and told");
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipFastStretch);
        test::check (clip().stretchFast, "Fast is a switch");
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipUnstretch);
        test::check (! clip().isStretched() && clip().length == length, "and the original comes back at its length");
        for (int i = 0; i < 4; ++i) w->undoEdit();
        test::check (! clip().isStretched() && clip().length == length, "each was one undo step");

        gErrors.clear();
        dynamic_cast<juce::AudioProcessor*> (track (0).chain[0]->instance.get())->getParameters()[0]->setValueNotifyingHost (0.25f);
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipEffectsFromTrack);
        {
            const juce::ScopedLock sl (w->session.lock);
            test::check (clip().fx.size() == 1 && clip().fx[0].plugin == "Test Gain" && clip().fx[0].state == w->session.stateOf (*track (0).chain[0]) && clip().file.existsAsFile(), "the track's plugin is rendered on the clip, with its settings");
        }
        view.addClipEffect ({ 0, 0 }, "Test Gain");
        test::check (clip().fx.size() == 2 && offers (view.clipMenuForTest ({ 0, 0 }), ArrangeView::clipEffectRemoveFirst + 1, false), "a second goes after it");
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipEffectRemoveFirst);
        test::check (clip().fx.size() == 1, "one is taken out");
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipEffectsRestore);
        test::check (clip().fx.empty() && gErrors.empty(), "and the original comes back");
        for (int i = 0; i < 4; ++i) w->undoEdit();
        w->editor.setPluginWet (0, 0, 0.5f, error);
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipEffectsFromTrack);
        test::check (clip().fx.empty() && gErrors.size() == 1 && gErrors.back().contains ("50%"), "a plugin mixed at half is refused, and told why");
        w->undoEdit();

        // a render that takes long: the window shows it and holds the edits
        bool shown = false, held = false;
        w->editor.runSlow ([&] { juce::Thread::sleep (400); });
        const auto startBefore = clip().start;
        juce::Timer::callAfterDelay (150, [&]
        {
            shown = w->loadingOverlay.isVisible();
            held = w->closingTakeForChecks();
            view.selected = { 0, 0 };
            view.keyPressed (juce::KeyPress (juce::KeyPress::rightKey));   // the view keeps the focus under the overlay
            held = held && clip().start == startBefore && w->pianoRoll.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        });
        w->editor.runSlow ([] { juce::Thread::sleep (400); });
        test::check (shown && held && ! w->loadingOverlay.isVisible() && ! w->closingTakeForChecks(), "a slow render pumps the window under a message, and lets go after");

        // ripple: a second clip on this track, and the other track's
        gErrors.clear();
        w->editor.addClip (0, makeWav ("menu-a.wav"), length * 2, 0, length, error);
        w->editor.moveClip (1, 0, length * 3, error);
        w->refreshNow();
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipRippleDelete);
        test::check (track (0).clips.size() == 1 && clip().start == length && track (1).clips[0].start == length * 3, "ripple delete closes the gap on this track only");
        w->undoEdit();
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipRippleDeleteAll);
        test::check (track (0).clips.size() == 1 && clip().start == length && track (1).clips[0].start == length * 2, "or on every track");
        w->undoEdit();
        view.playhead = 1000.0;
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipRippleMove);
        test::check (clip().start == 1000 && clip (1).start == length * 2 + 1000 && track (1).clips[0].start == length * 3, "ripple move takes what follows along");
        w->undoEdit();
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipRippleMoveAll);
        test::check (clip().start == 1000 && track (1).clips[0].start == length * 3 + 1000, "on every track too");
        w->undoEdit();
        test::check (gErrors.empty(), "nothing was refused");

        // silence and conform on a track with four hits
        const int hits = w->editor.addEmptyTrack ("hits");
        {
            auto audio = std::make_shared<juce::AudioBuffer<float>> (2, 96000);
            audio->clear();
            for (int h = 0; h < 4; ++h)
                for (int i = 0; i < 4800; ++i)
                    for (int ch = 0; ch < 2; ++ch)
                        audio->setSample (ch, h * 24000 + 1200 * (h % 2) + i, 0.8f * std::exp (-(float) i / 900.0f) * std::sin ((float) i * 0.13f));
            Clip c;
            c.name = "hits";
            c.audio = audio;
            c.length = 96000;
            {
                const juce::ScopedLock sl (w->session.lock);
                w->session.tracks[(size_t) hits]->clips.push_back (c);
            }
            w->editor.renameTrack (hits, "four hits", error);   // an edit: the view reads the clip
        }
        w->refreshNow();
        view.openClipActionForTest ({ hits, 0 }, ArrangeView::clipStripSilence);
        view.finishOpenDialogForTest (true, "-45");
        test::check (track (hits).clips.size() == 4, test::fmt ("silence is stripped: %d clips", (int) track (hits).clips.size()));
        w->undoEdit();
        test::check (track (hits).clips.size() == 1, "in one undo step");
        view.trackMenuAction (hits, ArrangeView::menuConformFirst + 2);
        test::check (! track (hits).clips[0].warp.empty() && undone ("Conform to tempo") && track (hits).clips[0].warp.empty(), "the late hits are warped onto the beats, in one step");

        // the marker, the lane, the notes
        w->editor.addMarker ("here", 48000);
        w->refreshNow();
        view.openMarkerActionForTest (0, ArrangeView::markerLock);
        test::check (w->session.markers[0].beatLocked && offers (view.markerMenuItems (w->session.markers[0]), ArrangeView::markerLock, true) && undone ("Lock marker to beats"), "a marker is locked to its beat");
        w->editor.addAutomationPoint (0, "volume", 0, -6.0f, AutoCurveType::Linear, error);
        w->refreshNow();
        view.deleteShownAutomationLane (0);
        test::check (track (0).automation.empty() && undone ("Delete automation lane") && track (0).automation.size() == 1, "the lane shown is deleted with its points, and undo brings it back");
        press (w->addMidiButton);
        const int midi = (int) w->session.tracks.size() - 1;
        view.openLaneActionForTest (midi, 0, 2);
        for (const int pitch : { 60, 64, 67 }) w->editor.addMidiNote (midi, 0, 0.0, 2.0, pitch, 100, error);
        w->refreshNow();
        view.onOpenMidiClip ({ midi, 0 });
        const auto startOf = [&] (int pitch)
        {
            for (const auto& n : track (midi).midiClips[0].notes) if (n.pitch == pitch) return n.startBeat;
            return -1.0;
        };
        w->pianoRoll.runToolsActionForTest (14);
        test::check (startOf (60) == 0.0 && startOf (64) == 1.0 / 16.0 && startOf (67) == 2.0 / 16.0, "a down stroke starts at the low note");
        w->undoEdit();
        w->pianoRoll.runToolsActionForTest (15);
        test::check (startOf (67) == 0.0 && startOf (60) == 2.0 / 16.0, "an up stroke at the high one");

        // scenes and the parallel switch
        w->editor.setTrackGain (0, -4.0f, error);
        test::check (w->saveSceneNamed ("verse"), "the mix is saved as a scene");
        w->editor.setTrackGain (0, -12.0f, error);
        test::check (w->recallSceneNamed ("verse") && juce::exactlyEqual (track (0).gainDb, -4.0f) && undone ("Recall scene") && juce::exactlyEqual (track (0).gainDb, -12.0f), "and recalled in one step");
        w->askReplace = [] (const juce::String&) { return false; };
        test::check (! w->saveSceneNamed ("Verse") && w->session.scenes.size() == 1, "over a scene of that name it asks, and No keeps the old one");
        w->renameSceneAsked ("verse");
        view.finishOpenDialogForTest (true, "chorus");
        test::check (w->session.scenes[0]->name == "chorus" && w->deleteSceneNamed ("chorus") && w->session.scenes.empty(), "renamed, and deleted");
        w->setParallelTracks (true);
        test::check (w->session.parallelTracks() && Settings::load (settingsFile).parallelTracks, "parallel tracks go on at once and are kept");
        w->setParallelTracks (false);
        test::check (! w->session.parallelTracks() && ! Settings::load (settingsFile).parallelTracks, "and off");

        // a render refuses them all
        gErrors.clear();
        w->session.renderBusy = true;
        view.trackMenuAction (0, ArrangeView::menuSoloIsolate);
        view.openClipActionForTest ({ 0, 0 }, ArrangeView::clipRippleDelete);
        w->choosePoint (0, 0, true);
        w->copyChain (0, 1);
        w->setParallelTracks (true);
        const bool saved = w->saveSceneNamed ("busy");
        w->session.renderBusy = false;
        test::check (! saved && gErrors.size() == 6 && ! track (0).soloIsolate && ! w->session.parallelTracks(), "a render refuses each of them, with a message");
    }
}

// PLUGINS > Sounds I have: what the user types is what the MCP server answers with, in the one settings file.
void section84()
{
    std::printf ("[84] Sounds I have: the dialog keeps what the user has of a plugin, reads what the server wrote, and refuses what makes no sense\n");
    const auto dir = tempFolder().getChildFile ("sounds");
    dir.deleteRecursively();
    const auto settings = dir.getChildFile ("settings.xml");
    auto w = makeWindow (true, settings);
    MainComponent::SoundsDialog shown;
    std::function<void (MainComponent::SoundsDialog&)> type;
    bool ok = true;
    w->chooseSounds = [&] (const juce::String&, MainComponent::SoundsDialog& d) { shown = d; type (d); return ok; };

    type = [] (auto& d) { d.have = "Jazz, Studio;  Jazz"; d.missing = "Upright"; };
    w->openSoundsDialog ("Test Gain");
    test::check (shown.have.isEmpty() && shown.licensed && ! shown.complete, "a plugin nobody described starts empty");
    auto disk = Settings::load (settings);
    test::check (disk.libraries.size() == 1 && disk.libraries[0].have.size() == 2 && disk.libraries[0].missing.size() == 1, "what is typed is in the settings file, each sound once");

    olympus::Session other;
    test::addTestPlugins (other.catalog);
    olympus::McpServer server (other);
    server.setSettingsFile (settings);
    const auto call = [&] (const char* tool, const char* args)
    {
        juce::var request;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":\"" + juce::String (tool) + "\",\"arguments\":" + args + "}}", request);
        return juce::JSON::parse (server.handle (request)["result"]["content"][0]["text"].toString());
    };
    test::check (call ("list_library", "{\"plugin\":\"Test Gain\",\"sounds\":[\"upright\"]}")["sounds"][0]["owned"].toString() == "missing", "and the server answers with it");

    // the server adds a sound while the dialog is open: the user's change does not take it away
    type = [&] (auto& d) { call ("set_library", "{\"plugin\":\"Test Gain\",\"have\":[\"Rock\"]}"); d.have = "Studio"; d.complete = true; d.licensed = false; };
    w->openSoundsDialog ("Test Gain");
    disk = Settings::load (settings);
    test::check (shown.have == "Jazz, Studio" && disk.libraries[0].have.joinIntoString (",") == "Studio,Rock" && disk.libraries[0].complete, "a name taken out is gone, the server's new one stays: " + disk.libraries[0].have.joinIntoString (","));
    test::check (disk.unlicensedPlugins.contains ("Test Gain") && w->session.catalog.isUnlicensed ("Test Gain"), "Not licensed is kept, and the session knows it");

    // OK without an edit writes nothing over what the server did meanwhile
    type = [&] (auto&) { call ("set_library", "{\"plugin\":\"Test Gain\",\"missing\":[\"Studio\"],\"complete\":false,\"licensed\":true}"); };
    w->openSoundsDialog ("Test Gain");
    disk = Settings::load (settings);
    test::check (disk.libraries[0].have.joinIntoString (",") == "Rock" && disk.libraries[0].missing.contains ("Studio") && ! disk.libraries[0].complete && disk.unlicensedPlugins.isEmpty(), "OK without an edit leaves what the server wrote while the dialog was open");
    call ("set_library", "{\"plugin\":\"Test Gain\",\"clear\":true,\"have\":[\"Jazz\"],\"complete\":true}");
    type = [] (auto& d) { d.have = "Studio"; };
    w->openSoundsDialog ("Test Gain");
    disk = Settings::load (settings);
    test::check (disk.libraries[0].have.joinIntoString (",") == "Studio" && disk.libraries[0].complete, "when the only name is changed, that is still all the user has");

    const auto before = settings.loadFileAsString();
    const auto refused = [&] (const char* what) { const auto errors = gErrors.size(); w->openSoundsDialog ("Test Gain"); test::check (gErrors.size() == errors + 1 && settings.loadFileAsString() == before, what); };
    type = [] (auto& d) { d.have = {}; d.complete = true; };
    refused ("all I have, with nothing in it, is refused");
    type = [] (auto& d) { d.missing = "studio"; };
    refused ("a sound on both lists is refused");
    type = [] (auto& d) { for (int i = 0; i < library::kMaxSounds; ++i) d.missing << ", x" << i; };
    refused ("more sounds than are kept are refused, not dropped");
    ok = false;
    type = [] (auto& d) { d.have = "Other"; };
    w->openSoundsDialog ("Test Gain");
    test::check (settings.loadFileAsString() == before, "Cancel changes nothing");
}
