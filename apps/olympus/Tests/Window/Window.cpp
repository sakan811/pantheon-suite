// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The window, chains, transport, keys, project, arrangement and the monitor chain.

#include "../../Source/UI/MainComponentShared.h"
#include "../WindowSupport.h"

void section0()
{
    std::printf ("[0] Track colours\n");
    test::check (olympus::gui::trackColour (0xff37e3c5u, 3) == colours::accent && olympus::gui::trackColour (0xff9f9680u, 0).getARGB() == olympus::gui::trackPalette()[11].argb,
                 "a colour saved before the light palette is painted as today's colour of the same menu entry");
    test::check (olympus::gui::trackColour (0xff123456u, 0).getARGB() == 0xff123456u, "a colour that was never in the menu is painted as it is");
}

void section1()
{
    std::printf ("[1] Window shape\n");
    test::check (ui::hasEditorAspect (MainComponent::kDesignWidth, MainComponent::kDesignHeight) && MainComponent::kDesignWidth % 8 == 0, "16:10, the design width a multiple of 8");
}

void section2()
{
    std::printf ("[2] Empty window\n");
    {
        auto w = makeWindow();
        test::check (w->windowTitle() == "Olympus - Untitled", "the title: " + w->windowTitle());
        test::check (noteMentions (*w, "No audio yet", ui::Severity::info), "it says what to do first");
        auto none = makeWindow (false);
        test::check (noteMentions (*none, "No plugin found", ui::Severity::warning), "with no plugin found it says where to look");
        for (auto& n : none->notes()) test::check ((int) n.text.size() <= ui::kMaxNoteChars, "a note fits its line: " + juce::String (n.text));
        test::check (w->arrange.getBounds().getHeight() > 300, "the arrangement fills the body");
        layoutCheck (*w, "the design size");
        w->setSize (1600, ui::editorHeightFor (1600));
        w->resized();
        layoutCheck (*w, "a wider window");
        w->setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
        w->resized();
    }
}

void section3()
{
    std::printf ("[3] Import and tracks\n");
    {
        auto w = makeWindow();
        const auto a = makeWav ("vocal.wav"), b = makeWav ("drums.wav");
        w->addTracks ({ a.getFullPathName(), b.getFullPathName() });
        test::check (w->session.tracks.size() == 2, "two files, two tracks");
        test::check (w->session.tracks[0]->name == "vocal" && w->session.tracks[0]->clips.size() == 1, "a track is named after its file, with one clip");
        test::check (w->session.tracks[0]->clips[0].start == 0 && w->session.tracks[0]->clips[0].length == 24000, "addTracks puts the clip at 0, the whole file");
        test::check (w->windowTitle().endsWith ("*"), "a change puts a star in the title");
        test::check (w->editor.undoLabel() == "Add clip", "the clip of an import is an undo step");

        // IMPORT AUDIO: at the playhead, a new track
        w->seek (12000);
        const auto c = makeWav ("third.wav");
        w->importFiles ({ c.getFullPathName() }, -1, w->position());
        test::check (w->session.tracks.size() == 3 && w->session.tracks[2]->clips[0].start == 12000, "IMPORT AUDIO: a new track, its clip at the playhead");

        // a file dropped on a lane: a clip on that track, at the drop; the arrangement takes the drop itself
        const auto d = makeWav ("dropped.wav");
        const int y = ArrangeView::kRulerHeight + ArrangeView::kLoopHeight + ArrangeView::kMarkerHeight + 10;
        const int clipsBefore = (int) w->session.tracks[0]->clips.size();
        w->arrange.filesDropped ({ d.getFullPathName() }, 600, y);
        test::check ((int) w->session.tracks[0]->clips.size() == clipsBefore + 1 && w->session.tracks.size() == 3, "a file dropped on a lane is a clip on that track");
        w->undoEdit();
        test::check ((int) w->session.tracks[0]->clips.size() == clipsBefore && w->session.tracks.size() == 3, "the clip's import is undone; the track stays");
        w->redoEdit();

        // a file that is not audio is told, and changes nothing
        gErrors.clear();
        const int before = (int) w->session.tracks.size();
        w->addTracks ({ tempFolder().getChildFile ("missing.wav").getFullPathName() });
        test::check (gErrors.size() == 1 && (int) w->session.tracks.size() == before, "a file that is not audio is told, not silently skipped, and leaves no empty track");

        // ADD TRACK: an empty track, undoable, preserving prior undo steps
        const int tracksNow = (int) w->session.tracks.size();
        press (w->addTrackButton);
        test::check ((int) w->session.tracks.size() == tracksNow + 1 && w->session.tracks.back()->clips.empty(), "ADD TRACK makes an empty track");
        test::check (w->editor.canUndo() && w->editor.undoLabel() == "Add track", "adding a track is an undo step");
        w->undoEdit();
        test::check ((int) w->session.tracks.size() == tracksNow && w->editor.canUndo() && w->editor.undoLabel() == "Add clip",
                     "undoing ADD TRACK removes the track and preserves prior undo steps");
        w->redoEdit();
        test::check ((int) w->session.tracks.size() == tracksNow + 1, "redoing ADD TRACK brings the empty track back");
        w->filesDropped ({ makeWav ("dropped2.wav").getFullPathName() }, 0, 0);
        test::check ((int) w->session.tracks.size() == tracksNow + 2, "a file dropped on the window becomes a track, at the playhead");
    }
}

void section4()
{
    std::printf ("[4] Chains and plugin windows\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("chain.wav").getFullPathName(), makeWav ("chain2.wav").getFullPathName() });
        juce::String error;
        w->editor.addPlugin (0, "test gain", -1, error);
        w->editor.addPlugin (0, "test delay", -1, error);
        w->refreshNow();
        test::check (w->session.tracks[0]->chain.size() == 2 && w->session.tracks[1]->chain.empty(), "a chain holds the plugins of its track");
        test::check (noteMentions (*w, "delay it by 64 samples", ui::Severity::info), "a latency is mentioned, with the alignment promise");

        w->openEditor (0, 0);
        test::check (w->openEditors() == 1, "a plugin opens its window");
        w->openEditor (0, 0);
        test::check (w->openEditors() == 1, "opening one that is open brings it to the front, not a second window");
        w->closeEditors();
        test::check (w->openEditors() == 0, "closing the windows");

        // removing a track closes its plugin windows first, and is undoable
        w->openEditor (0, 0);
        w->removeTrack (0);
        test::check (w->openEditors() == 0 && w->session.tracks.size() == 1, "removing a track closes its plugin windows first");
        test::check (w->editor.canUndo() && w->editor.undoLabel() == "Remove track", "removing a track is an undo step");
        w->undoEdit();
        test::check (w->session.tracks.size() == 2 && w->session.tracks[0]->chain.size() == 2,
                     "undoing removeTrack restores the track and its plugins");
    }
}

void section5()
{
    std::printf ("[5] Transport\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("transport.wav").getFullPathName() });
        w->refreshNow();

        // play and stop: the Space key, the button
        w->keyPressed (juce::KeyPress (juce::KeyPress::spaceKey));
        test::check (w->isPlaying() && w->playButton.getButtonText() == "Stop", "the space bar plays");
        w->keyPressed (juce::KeyPress (juce::KeyPress::spaceKey));
        test::check (! w->isPlaying(), "and stops");
        press (w->playButton);
        test::check (w->isPlaying(), "PLAY");
        press (w->playButton);
        test::check (! w->isPlaying(), "STOP");

        // Return: back to the start, or to the loop's start when the loop is on
        w->seek (5000);
        w->keyPressed (juce::KeyPress (juce::KeyPress::returnKey));
        test::check (w->position() == 0, "Return rewinds to the start");

        // the loop wraps: the callback's own block, cut at the loop's end and continued from its start
        w->editor.setLoop (1000, 2000, true);
        w->syncTransport();
        w->seek (1900);
        w->togglePlay();
        juce::AudioBuffer<float> block (2, 512);
        w->renderAudioBlock (block);
        test::check (w->position() == 1412 && w->isPlaying(), "the loop wraps: 100 samples to the end, then 412 from the loop's start: " + juce::String ((int) w->position()));
        w->togglePlay();
        w->keyPressed (juce::KeyPress (juce::KeyPress::returnKey));
        test::check (w->position() == 1000, "Return with the loop on goes to the loop's start");
        w->editor.setLoop (0, 0, false);
        w->syncTransport();

        // without a loop, playing stops at the end of the audio (the longest track and its latency)
        const auto end = w->session.length() + w->session.maxLatency();
        w->seek (end - 100);
        w->togglePlay();
        w->renderAudioBlock (block);
        test::check (! w->isPlaying() && w->position() == end, "without a loop, playing stops at the end of the audio");
        w->togglePlay();
        test::check (w->position() == 0 && w->isPlaying(), "and playing again starts from the beginning");
        w->togglePlay();

        // the seek while playing is safe (atomic): the callback reads the new position
        w->togglePlay();
        w->seek (3000);
        w->renderAudioBlock (block);
        test::check (w->position() == 3512, "a seek while playing moves the playhead");
        w->togglePlay();

        // the loop, the metronome, snap and the grid, through the controls; the loop and the metronome are undone
        press (w->loopButton);
        test::check (w->session.loopOn && w->session.loopEnd > w->session.loopStart, "LOOP turns on with a range");
        press (w->metronomeButton);
        test::check (w->session.metronomeOn && w->metronomeButton.getToggleState(), "the metronome is on");
        w->editor.undo();
        test::check (! w->session.metronomeOn && w->session.loopOn, "undo takes the metronome back");
        w->editor.undo();
        test::check (! w->session.loopOn, "and the loop");

        const auto label = w->editor.undoLabel();
        press (w->snapButton);
        test::check (! w->session.snapOn && ! w->snapButton.getToggleState(), "SNAP off");
        test::check (w->editor.undoLabel() == label, "snap is a view setting: not an undo step");
        press (w->snapButton);
        test::check (w->session.snapOn, "SNAP on again");

        w->gridBox.setSelectedItemIndex (3, juce::sendNotificationSync);
        test::check (w->session.grid == Grid::Eighth, "the grid, from its list: 1/8");
        test::check (w->editor.undoLabel() == label, "the grid is not an undo step either");

        // the time signature and the tempo: through the Editor, undoable
        w->signatureBox.setSelectedItemIndex (1, juce::sendNotificationSync);
        test::check (w->session.tempo.meters.front().numerator == 3 && w->session.tempo.meters.front().denominator == 4, "the time signature 3/4");
        w->editor.undo();
        test::check (w->session.tempo.meters.front().numerator == 4, "and undo brings back 4/4");

        gErrors.clear();
        w->bpmField.setText ("90");
        w->bpmField.onReturnKey();
        test::check (w->session.tempo.points.size() == 1 && std::abs (w->session.tempo.bpmAtBeat (0.0) - 90.0) < 1e-9, "a tempo typed in the field sets the project's tempo");
        w->editor.undo();
        test::check (std::abs (w->session.tempo.bpmAtBeat (0.0) - 120.0) < 1e-9, "and undo brings back 120");
        w->bpmField.setText ("900");
        w->bpmField.onReturnKey();
        test::check (! gErrors.empty() && gErrors.back().contains ("20 to 300") && std::abs (w->session.tempo.bpmAtBeat (0.0) - 120.0) < 1e-9, "an out-of-range tempo is refused, and told");

        // with tempo changes the field shows the tempo at the playhead and cannot set it
        juce::String tempoError;
        test::check (w->editor.setTempo (16.0, 140.0, tempoError), "a tempo change at beat 16");
        w->refreshNow();
        test::check (w->bpmField.isReadOnly() && w->bpmField.getText() == "120", "with tempo changes, the field shows the tempo at the playhead, read-only");
        w->editor.undo();
        w->refreshNow();
        test::check (! w->bpmField.isReadOnly(), "one tempo again: the field is editable");

        // undo and redo buttons
        w->editor.setMetronome (true);
        w->refreshNow();
        test::check (w->undoButton.isEnabled() && ! w->redoButton.isEnabled(), "undo is enabled, redo is not");
        press (w->undoButton);
        test::check (! w->session.metronomeOn && w->redoButton.isEnabled(), "UNDO takes the metronome back, REDO is enabled");
        press (w->redoButton);
        test::check (w->session.metronomeOn, "REDO brings it back");
        w->editor.setMetronome (false);

        // zoom
        const double zoom = w->arrange.zoom;
        press (w->zoomInButton);
        test::check (w->arrange.zoom > zoom, "zoom in");
        w->keyPressed (juce::KeyPress ('-'));
        test::check (std::abs (w->arrange.zoom - zoom) < 1e-6, "the - key zooms out again");
        w->keyPressed (juce::KeyPress ('+'));
        test::check (w->arrange.zoom > zoom, "the + key zooms in");
        w->keyPressed (juce::KeyPress ('-'));
        press (w->zoomFitButton);
        test::check (w->arrange.zoom > 0.0, "fit");
    }
}

void section6()
{
    std::printf ("[6] Keys\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("keys.wav", 48000).getFullPathName() });
        w->refreshNow();
        auto& arrange = w->arrange;
        const auto clipsOn0 = [&w] { return (int) w->session.tracks[0]->clips.size(); };

        // the clip keys go to the window: the arrangement does not take them again
        test::check (! arrange.keyPressed (juce::KeyPress ('s')) && ! arrange.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey))
                     && ! arrange.keyPressed (juce::KeyPress ('d', cmd(), 'd')), "the arrangement leaves S, Delete and Cmd+D to the window");

        w->seek (12000);
        w->keyPressed (juce::KeyPress ('s'));
        test::check (clipsOn0() == 2, "S splits at the playhead");
        w->keyPressed (juce::KeyPress ('z', cmd(), 'z'));
        test::check (clipsOn0() == 1, "Cmd+Z undoes the split");
        w->keyPressed (juce::KeyPress ('z', cmdShift(), 'Z'));
        test::check (clipsOn0() == 2, "Shift+Cmd+Z redoes it");
        w->keyPressed (juce::KeyPress ('z', cmd(), 'z'));

        arrange.selected = { 0, 0 };
        w->keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        test::check (clipsOn0() == 0, "Delete removes the selected clip");
        w->keyPressed (juce::KeyPress ('z', cmd(), 'z'));
        test::check (clipsOn0() == 1, "and Cmd+Z brings it back");

        arrange.selected = { 0, 0 };
        w->keyPressed (juce::KeyPress ('d', cmd(), 'd'));
        test::check (clipsOn0() == 2 && w->session.tracks[0]->clips.back().start == 48000, "Cmd+D duplicates the clip after its end");
        w->keyPressed (juce::KeyPress ('z', cmd(), 'z'));

        const auto markers = w->session.markers.size();
        w->seek (6000);
        w->keyPressed (juce::KeyPress ('m'));
        test::check (w->session.markers.size() == markers + 1 && w->session.markers.back().start == 6000, "M adds a marker at the playhead");

        const bool loopBefore = w->session.loopOn;
        w->keyPressed (juce::KeyPress ('l'));
        test::check (w->session.loopOn != loopBefore, "L switches the loop");
        w->keyPressed (juce::KeyPress ('l'));
        test::check (w->session.loopOn == loopBefore, "and back");
        test::check (! w->keyPressed (juce::KeyPress ('q')), "a key that means nothing is not taken");
    }
}

void section7()
{
    std::printf ("[7] Project and render\n");
    {
        auto w = makeWindow();
        const auto a = makeWav ("keys.wav");
        w->addTracks ({ a.getFullPathName() });
        juce::String error;
        w->session.addPlugin (0, "test gain", -1, error);
        w->editor.setTempo (0.0, 100.0, error);
        w->editor.addMarker ("Intro", 0);
        w->editor.setLoop (1000, 5000, true);
        w->refreshNow();
        const auto file = tempFolder().getChildFile ("song.olympus");
        test::check (w->saveTo (file) && ! w->session.dirty && w->windowTitle() == "Olympus - song", "save: the star goes: " + w->windowTitle());
        test::check (Settings::load (tempFolder().getChildFile ("settings.xml")).lastProject == file.getFullPathName(), "the last project is remembered");
        w->editor.setGrid (Grid::Half);
        w->keyPressed (juce::KeyPress ('s', cmd(), 's'));
        test::check (! w->session.dirty, "Cmd+S saves the project");

        gAsked.clear();
        gAnswer = false;
        w->session.dirty = true;
        w->askToDiscard ("Quit?", [] {});
        test::check (gAsked.size() == 1, "with unsaved changes it asks before going on");
        gAnswer = true;
        bool went = false;
        w->askToDiscard ("Quit?", [&] { went = true; });
        test::check (went, "and goes on when told to");
        w->session.dirty = false;
        went = false;
        w->askToDiscard ("Quit?", [&] { went = true; });
        test::check (went && gAsked.size() == 2, "with nothing unsaved it does not ask");

        // tempo, markers and loop come back with the project; the view is zoomed to fit
        auto other = makeWindow (false);
        other->openProject (file);
        test::check (other->session.tracks.size() == 1, "the project opens in another window");
        test::check (noteMentions (*other, "not installed here", ui::Severity::warning), "a plugin that is not installed is said");
        test::check (! gErrors.empty() && gErrors.back().contains ("not installed"), "and told in a message too");
        test::check (std::abs (other->session.tempo.bpmAtBeat (0.0) - 100.0) < 1e-9 && other->bpmField.getText() == "100", "the tempo comes back");
        test::check (other->session.markers.size() == 1 && other->session.markers[0].name == "Intro", "the markers come back");
        test::check (other->session.loopOn && other->session.loopEnd == 5000 && other->loopButton.getToggleState(), "the loop comes back");
        test::check (other->session.grid == Grid::Half, "the grid comes back");
        test::check (other->arrange.zoom != ArrangeView::kDefaultZoom, "after opening, the view is zoomed to fit");
        test::check (! other->editor.canUndo(), "opening clears the undo history");

        w->newProject();
        test::check (w->session.tracks.empty() && w->windowTitle() == "Olympus - Untitled" && ! w->editor.canUndo(), "NEW empties the session");
        w->openProject (file);
        const auto stems = tempFolder().getChildFile ("out");
        test::check (w->renderTo (stems).isEmpty() && stems.getChildFile ("01-keys.wav").existsAsFile() && stems.getChildFile ("mix.wav").existsAsFile(), "RENDER STEMS writes the stem and the mix");

        w->filesDropped ({ makeWav ("dropped.wav").getFullPathName() }, 0, 0);
        test::check (w->session.tracks.size() == 2, "a dropped file becomes a track");
    }
}

void section8()
{
    std::printf ("[8] Missing audio\n");
    {
        auto w = makeWindow();
        const auto a = makeWav ("gone.wav");
        w->addTracks ({ a.getFullPathName() });
        const auto file = tempFolder().getChildFile ("gone.olympus");
        w->saveTo (file);
        a.deleteFile();
        auto other = makeWindow();
        other->openProject (file);
        test::check (noteMentions (*other, "audio file is missing", ui::Severity::warning), "a missing audio file is said, and the track stays");
    }
}

void section9()
{
    std::printf ("[9] Arrange view\n");
    {
        olympus::Session session;
        test::addTestPlugins (session.catalog);
        olympus::Editor editor (session);
        juce::String error;
        const auto a = makeWav ("arrange-a.wav"), b = makeWav ("arrange-b.wav");
        test::check (session.addTrack (a, "Vocal", error) && session.addTrack (b, "Drums", error), "two tracks from two files");
        test::check (session.addClip (0, a, 30000, error) == 1, "a second clip on the first track, at 30000");
        session.addPlugin (0, "test gain", -1, error);

        ArrangeView view (session, editor);
        view.setSize (ArrangeView::kDesignWidth, ArrangeView::kDesignHeight);
        view.zoomToFit();
        view.refresh();
        const double rate = session.sampleRate;
        auto same = [] (ClipRef r, int t, int c) { return r.track == t && r.clip == c; };
        auto clipCount = [&session] (int t) { return (int) session.tracks[(size_t) t]->clips.size(); };

        // geometry: after zoomToFit everything is across the lanes, and clipAt and clipBounds agree with the model
        {
            bool fits = true, agrees = true, scaled = true;
            const double pps = view.zoom / rate;
            for (int t = 0; t < 2; ++t)
                for (int c = 0; c < clipCount (t); ++c)
                {
                    const auto r = view.clipBounds ({ t, c });
                    const auto& clip = session.tracks[(size_t) t]->clips[(size_t) c];
                    fits = fits && r.getRight() <= view.getWidth() && r.getX() >= ArrangeView::kHeaderWidth;
                    agrees = agrees && same (view.clipAt (r.getCentre()), t, c);
                    scaled = scaled && std::abs (r.getWidth() - (double) clip.length * pps) <= 1.5;
                }
            test::check (fits, "zoomToFit: every clip is across the lanes, inside the window");
            test::check (agrees, "clipAt of a clip's centre is that clip (clipBounds)");
            test::check (scaled, "a clip's width is its length at the zoom");
            test::check (! view.clipAt ({ 10, 10 }).valid() && view.clipBounds ({ 0, 9 }).isEmpty() && ! view.clipAt ({ 400, 2 }).valid(), "nothing in the header column, the ruler or past the last clip");
        }

        // a drag moves the clip, snapped to the grid (a quarter note, 24000 samples at 120 bpm); undo puts it back
        {
            const auto p = view.clipBounds ({ 0, 0 }).getCentre();
            view.mouseDown (mouseAt (view, p));
            view.mouseDrag (mouseAt (view, p + juce::Point<int> (400, 0)));
            view.mouseUp (mouseAt (view, p + juce::Point<int> (400, 0)));
            const auto moved = session.tracks[0]->clips[0].start;
            test::check (moved == 24000, "a drag moves the clip, snapped to the grid: " + juce::String (moved));
            test::check (editor.undo() && session.tracks[0]->clips[0].start == 0, "undo restores the clip's place");
            view.refresh();
        }

        // a drag of the right edge trims the clip (snap off so the new length is not moved to the grid)
        {
            editor.setSnap (false);
            const auto r = view.clipBounds ({ 1, 0 });
            const auto p = juce::Point<int> (r.getRight() - 2, r.getCentreY());
            view.mouseDown (mouseAt (view, p));
            view.mouseDrag (mouseAt (view, p + juce::Point<int> (-200, 0)));
            view.mouseUp (mouseAt (view, p + juce::Point<int> (-200, 0)));
            const auto length = session.tracks[1]->clips[0].length;
            test::check (length > 0 && length < 24000, "an edge drag trims the clip: " + juce::String (length));
            test::check (editor.undo() && session.tracks[1]->clips[0].length == 24000, "undo restores the length");
            editor.setSnap (true);
            view.refresh();
        }

        // split at the playhead gives two clips (the window calls this from S)
        {
            view.playhead = 12000;
            view.selected = { 0, 0 };
            view.splitAtPlayhead();
            const auto& t0 = session.tracks[0]->clips;
            test::check (t0.size() == 3 && t0[0].length == 12000 && t0[1].start == 12000 && t0[1].length == 12000, "split at the playhead gives two clips");
            test::check (editor.undo() && clipCount (0) == 2, "undo joins them again");
        }

        // delete and duplicate through the methods the window calls
        {
            view.selected = { 1, 0 };
            view.deleteSelected();
            test::check (clipCount (1) == 0, "deleteSelected removes the clip");
            test::check (editor.undo() && clipCount (1) == 1, "undo brings it back");
            view.selected = { 0, 0 };
            view.duplicateSelected();
            test::check (clipCount (0) == 3 && session.tracks[0]->clips.back().start == 24000, "duplicateSelected: the copy starts where the original ends");
            editor.undo();
            const int onOne = clipCount (1);
            session.tracks[1]->frozen = true;
            view.selectedClips = { ClipRef { 0, 0 }, ClipRef { 1, 0 } };
            view.duplicateSelected();
            session.tracks[1]->frozen = false;
            test::check (clipCount (0) == 2 && clipCount (1) == onOne, "duplicateSelected with a frozen track in the selection copies nothing");
            view.refresh();
        }

        // snapping: the nearest grid line, halfway going up
        test::check (editor.snap (12345) == 24000 && editor.snap (11000) == 0, "snap: the nearest quarter note");

        // painting, at several zooms, to an image
        {
            bool ok = true;
            for (double z : { 0.05, 80.0, 4000.0 })
            {
                view.zoom = z;
                view.refresh();
                auto img = view.createComponentSnapshot (view.getLocalBounds());
                ok = ok && ! img.isNull() && img.getWidth() == ArrangeView::kDesignWidth;
            }
            test::check (ok, "painting to an image does not crash, at the smallest, a normal and the largest zoom");
        }
    }
}

void section11()
{
    std::printf ("[11] Devices and the notes\n");
    {
        auto w = makeWindow();
        test::check (w->deviceSummary() == "no audio device", "with no device the top bar says so");
        w->setDeviceForTest (fakeDevice());
        test::check (w->deviceSummary() == "IN: Interface / OUT: Headphones / 48.0 kHz / 256 smp", "the top bar: " + w->deviceSummary());
        test::check (std::abs (w->roundTripMs() - 150.0 * 1000.0 / 48000.0) < 1e-9, "the round trip: input and output latency, in ms");
        test::check (w->deviceLabel.getText() == w->deviceSummary(), "the device label shows the summary");

        // the IN menu's entries: each active input, then each neighbouring pair of active inputs
        const auto all = MainComponent::inputChoices (fakeDevice());
        bool ok = all.size() == 7 && all[0].label == "In 1" && all[0].right == -1 && all[1].label == "In 1+2" && all[1].left == 0 && all[1].right == 1;
        ok = ok && all[2].label == "In 2" && all[3].label == "In 2+3" && all[5].label == "In 3+4" && all[5].left == 2 && all[5].right == 3 && all[6].label == "In 4";
        test::check (ok, "the IN menu: each input alone, then each pair of neighbours");
        auto gap = fakeDevice();
        gap.activeInputs.clearBit (1);
        test::check (MainComponent::inputChoices (gap).size() == 4 && MainComponent::inputChoices (MainComponent::DeviceState {}).empty(),
                     "an inactive input is not offered, and with no device the menu is empty");

        // the notes that fire for an armed track and the device
        juce::String error;
        w->addTracks ({ makeWav ("notes.wav").getFullPathName() });
        w->session.setTrackArm (0, true, error);
        w->setDeviceForTest (MainComponent::DeviceState {});
        w->refreshNow();
        test::check (noteMentions (*w, "no audio input is running", ui::Severity::warning), "an armed track with no device input is said");
        w->setDeviceForTest (fakeDevice (44100.0, 0, 0));
        test::check (noteMentions (*w, "Takes are recorded at 44.1 kHz", ui::Severity::info), "a take at another rate than the session's is said");
        w->setDeviceForTest (fakeDevice (48000.0, 1000, 1000));
        test::check (noteMentions (*w, "round trip is 42 ms", ui::Severity::warning), "a round trip above 30 ms says to lower the buffer size");
        w->setDeviceForTest (fakeDevice());
        test::check (! noteMentions (*w, "round trip", ui::Severity::warning) && ! noteMentions (*w, "no audio input", ui::Severity::warning),
                     "with a device and the same rate, neither note fires");

        // only a MIDI track armed: no audio input is asked for and no take is resampled, but with no device it is still said
        w->session.setTrackArm (0, false, error);
        const int keys = w->session.addMidiTrack ("Keys");
        w->session.setTrackArm (keys, true, error);
        auto noInputs = fakeDevice (44100.0, 0, 0);
        noInputs.inputs = 0;
        noInputs.activeInputs.clear();
        w->setDeviceForTest (noInputs);
        w->refreshNow();
        test::check (! noteMentions (*w, "no audio input", ui::Severity::warning) && ! noteMentions (*w, "Takes are recorded", ui::Severity::info),
                     "a MIDI track armed on a device with no inputs: no note about audio takes");
        w->setDeviceForTest (MainComponent::DeviceState {});
        w->refreshNow();
        test::check (noteMentions (*w, "no audio device is running", ui::Severity::warning) && ! noteMentions (*w, "no audio input", ui::Severity::warning),
                     "a MIDI track armed with no device is said, without asking for an input");

        // the device's settings come back from the settings file as they were saved
        const juce::String state = "<DEVICESETUP deviceType=\"Test\" audioInputDeviceName=\"Interface\" audioOutputDeviceName=\"Headphones\" audioDeviceRate=\"48000\" audioDeviceBufferSize=\"256\"/>";
        olympus::Settings saved;
        saved.audioDeviceState = state;
        const auto file = tempFolder().getChildFile ("device-settings.xml");
        saved.save (file);
        const auto back = olympus::Settings::load (file);
        const auto parsed = juce::parseXML (back.audioDeviceState);
        test::check (parsed != nullptr && parsed->hasTagName ("DEVICESETUP") && parsed->getStringAttribute ("audioInputDeviceName") == "Interface"
                         && parsed->getIntAttribute ("audioDeviceBufferSize") == 256, "the device's settings round-trip through the settings file");
    }
}

void section10()
{
    std::printf ("[10] Session: empty tracks\n");
    {
        olympus::Session session;
        const int index = session.addEmptyTrack ("Empty");
        test::check (index == 0 && session.tracks[0]->clips.empty() && session.tracks[0]->name == "Empty", "an empty track is a valid track");
        test::check (session.length() == 0, "and it has no length");
    }
}

void section14()
{
    std::printf ("[14] The monitor chain: the headphones' plugins, on the playback only\n");
    {
        const auto home = tempFolder().getChildFile ("monitor-home").getChildFile ("settings.xml");
        const auto monitorFile = Settings::monitorFile (home);
        auto w = makeWindow (true, home);
        juce::StringArray files;
        files.add (makeWav ("monitor-a.wav").getFullPathName());
        w->addTracks (files);
        w->editor.clearUndo();                                   // the import is the project's: the monitor's changes are checked from here
        w->saveTo (tempFolder().getChildFile ("monitor-start.olympus"));
        const float dry = playPeak (*w);
        test::check (dry > 0.1f && w->monitorButtons.isEmpty(), "a track plays, and the chain is empty: " + juce::String (dry));

        // ADD: a button on the strip; the output is the plugin's (a gain of 0 dB, so the same)
        test::check (w->addMonitorPlugin ("Test Gain") && w->monitorButtons.size() == 1 && w->monitorButtons[0]->getButtonText() == "Test Gain",
                     "ADD puts a button on the MONITOR strip");
        test::check (std::abs (playPeak (*w) - dry) < 1e-6f, "a plugin at 0 dB leaves the playback as it was");
        test::check (! w->editor.canUndo() && ! w->session.dirty, "adding a monitor plugin is not an undo step and does not dirty the project");
        test::check (bytesOf (monitorFile).getSize() > 0, "monitor.xml is written after the change");
        {
            const auto xml = juce::parseXML (monitorFile);
            test::check (xml != nullptr && xml->getNumChildElements() == 1 && xml->getChildByName ("Plugin") != nullptr, "and it holds the one plugin");
        }

        // the plugin's own window: a click on its button opens it; a change made in the window is saved when it closes
        press (*w->monitorButtons[0]);
        test::check (w->openEditors() == 1, "a click on the button opens the plugin's window");
        w->session.monitor[0]->instance->setCurrentProgram (1);   // a +6 dB boost, changed in its own window
        test::check (! gClosers.empty(), "the window has a closed callback to tell the window it closed");
        gClosers.back()();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
        test::check (w->openEditors() == 0, "closing the window");
        const float boosted = playPeak (*w);
        test::check (std::abs (boosted / dry - 1.9953f) < 0.01f, "the plugin's gain is in the playback: " + juce::String (boosted / dry));

        // the CORRECTION lamp: bypassed, the headphones hear the uncorrected mix
        press (w->monitorBypassButton);
        test::check (w->session.monitorBypass && ! w->monitorBypassButton.getToggleState() && w->monitorBypassButton.getButtonText() == "Bypass",
                     "the lamp bypasses the chain: BYPASS");
        playPeak (*w);                                            // the tail before the jump to 0 still crosses over from the chain
        test::check (std::abs (playPeak (*w) - dry) < 1e-6f, "bypassed, the output is the unprocessed mix");
        test::check (! w->editor.canUndo() && ! w->session.dirty, "the bypass is not an undo step either");
        press (w->monitorBypassButton);
        test::check (! w->session.monitorBypass && std::abs (playPeak (*w) - boosted) < 1e-6f, "and CORRECTION on again brings the plugin back");

        // switched while stopped: nothing of the chain is heard at the next Play
        {
            w->togglePlay();
            juce::int64 rest = 0;
            feedDevice (*w, rest, 48000.0, 8000);
            press (w->monitorBypassButton);
            const float stoppedOff = playPeak (*w);
            test::check (w->session.monitorBypass && std::abs (stoppedOff - dry) < 1e-6f, "switched off while stopped, the first note is the unprocessed mix: " + juce::String (stoppedOff / dry));
            press (w->monitorBypassButton);
        }

        // MOVE and bypass one plugin, saved at once
        test::check (w->addMonitorPlugin ("Test Delay") && w->monitorButtons.size() == 2, "a second plugin, after the first");
        w->moveMonitorPlugin (1, 0);
        test::check (w->monitorButtons[0]->getButtonText() == "Test Delay" && w->session.monitor[0]->plugin == "Test Delay", "move: the delay is first");
        w->setMonitorPluginBypass (0, true);
        test::check (w->session.monitor[0]->bypass && ! w->monitorButtons[0]->getToggleState(), "a bypassed plugin is dark on the strip");
        {
            const auto xml = juce::parseXML (monitorFile);
            test::check (xml != nullptr && xml->getChildByName ("Plugin") != nullptr && xml->getChildByName ("Plugin")->getStringAttribute ("plugin") == "Test Delay"
                         && xml->getChildByName ("Plugin")->getBoolAttribute ("bypass"), "monitor.xml has the order and the bypass after each change");
        }

        // the state of the chain as a second window reads it back from the same settings
        const auto boostedState = w->session.stateOf (*w->session.monitor[1]);
        w->openEditor (-1, 1);   // a window left open at the end: it is closed with the window, and its state saved
        w->session.monitor[1]->instance->setCurrentProgram (1);
        w.reset();   // the window goes: its plugins' windows close and the chain is saved
        auto back = makeWindow (true, home);
        test::check (back->session.monitor.size() == 2 && back->monitorChainLoaded(), "a second window reads the chain from monitor.xml");
        test::check (back->session.monitor[0]->plugin == "Test Delay" && back->session.monitor[0]->bypass && back->session.monitor[1]->plugin == "Test Gain",
                     "with its order and bypass");
        test::check (back->session.stateOf (*back->session.monitor[1]) == boostedState, "the boosted state of a plugin is read back");
        test::check (! back->session.monitorBypass, "and the chain is on");
        juce::StringArray clip;
        clip.add (makeWav ("monitor-a.wav").getFullPathName());
        back->addTracks (clip);
        test::check (std::abs (playPeak (*back) - boosted) < 0.01f * boosted, "its playback is the same as the window that saved it");

        // NEW and OPEN keep the chain, and the plugin window that is open stays open
        back->openEditor (-1, 0);
        const auto project = tempFolder().getChildFile ("monitor-keep.olympus");
        test::check (back->saveTo (project), "a project is saved");
        back->newProject();
        test::check (back->session.tracks.empty() && back->session.monitor.size() == 2 && back->monitorButtons.size() == 2, "NEW keeps the monitor chain");
        test::check (back->openEditors() == 1, "and the monitor window stays open across NEW");
        back->openProject (project);
        test::check (back->session.monitor.size() == 2 && back->session.monitor[0]->plugin == "Test Delay" && back->openEditors() == 1,
                     "OPEN keeps the monitor chain and its window");
        test::check (! back->editor.canUndo(), "and clears no undo step of its own");

        // a track's window closes with its track; the monitor's does not
        back->removeMonitorPlugin (0);
        test::check (back->session.monitor.size() == 1 && back->monitorButtons.size() == 1 && back->openEditors() == 0,
                     "REMOVE takes the plugin off the strip and closes its window");
        test::check (bytesOf (monitorFile).getSize() > 0 && juce::parseXML (monitorFile)->getNumChildElements() == 1, "and monitor.xml is saved after the removal");

        // the notes: correction bypassed; a latency above 30 ms; a plugin that is not installed
        back->setMonitorBypassed (true);
        test::check (noteMentions (*back, "headphone correction is bypassed", ui::Severity::warning), "a note: the correction is bypassed");
        back->setMonitorBypassed (false);
        test::check (! noteMentions (*back, "headphone correction is bypassed", ui::Severity::warning), "and it goes when the correction is on");
        back->session.catalog.addInternal (test::GainPlugin::description ("Test Long"), [] (double, int) { return std::make_unique<test::GainPlugin> ("Test Long", 2000); });
        test::check (back->addMonitorPlugin ("Test Long"), "a plugin of 2000 samples of latency");
        test::check (noteMentions (*back, "linear-phase correction adds delay", ui::Severity::warning), "a note: a monitor latency above 30 ms");
        back->removeMonitorPlugin (1);
        test::check (! noteMentions (*back, "linear-phase", ui::Severity::warning), "and it goes with the latency");
        test::check (back->session.monitorLatency() == 0 && back->monitorLatencyMs() == 0.0, "the chain's latency is read out on the strip (0 with no delay)");
        back.reset();

        // a monitor plugin that is not installed: red, a note; and a file that is not one is kept as it is
        const auto gone = tempFolder().getChildFile ("monitor-gone").getChildFile ("settings.xml");
        {
            juce::XmlElement xml ("OlympusMonitor");
            xml.setAttribute ("version", 1);
            xml.setAttribute ("bypass", false);
            auto* plugin = xml.createNewChildElement ("Plugin");
            plugin->setAttribute ("plugin", "Gone Plugin");
            plugin->setAttribute ("bypass", false);
            plugin->setAttribute ("state", "");
            Settings::monitorFile (gone).getParentDirectory().createDirectory();
            xml.writeTo (Settings::monitorFile (gone));
        }
        auto missing = makeWindow (true, gone);
        test::check (missing->session.monitor.size() == 1 && missing->monitorButtons.size() == 1 && missing->monitorButtons[0]->missing,
                     "a plugin that is not installed is on the strip, in red");
        test::check (noteMentions (*missing, "not installed here", ui::Severity::warning), "and a note says so");
        test::check (missing->session.monitor[0]->savedState.getSize() == 0 && missing->session.monitor[0]->plugin == "Gone Plugin",
                     "its saved settings are kept");
        missing.reset();

        const auto newer = tempFolder().getChildFile ("monitor-newer").getChildFile ("settings.xml");
        {
            juce::XmlElement xml ("OlympusMonitor");
            xml.setAttribute ("version", 99);
            Settings::monitorFile (newer).getParentDirectory().createDirectory();
            xml.writeTo (Settings::monitorFile (newer));
        }
        const auto before = bytesOf (Settings::monitorFile (newer));
        auto other = makeWindow (true, newer);
        test::check (! other->monitorChainLoaded() && noteMentions (*other, "Monitor chain not read", ui::Severity::warning), "a monitor.xml from a newer Olympus is not read, and says so");
        test::check (! other->addMonitorPlugin ("Test Gain") && other->session.monitor.empty(), "and a change is refused, not saved over it");
        other.reset();
        test::check (bytesOf (Settings::monitorFile (newer)) == before, "the newer file is kept as it is");
    }
}

void section15()
{
    std::printf ("[15] The monitor chain and the render\n");
    {
        // the same project rendered with a monitor chain (a boosted plugin and a delay) and without: the stems and the mix are the same bytes
        const auto clipFile = makeWav ("monitor-render.wav");
        juce::StringArray files;
        files.add (clipFile.getFullPathName());
        const auto homeWith = tempFolder().getChildFile ("render-with").getChildFile ("settings.xml");
        const auto homeWithout = tempFolder().getChildFile ("render-without").getChildFile ("settings.xml");
        auto with = makeWindow (true, homeWith);
        auto without = makeWindow (true, homeWithout);
        with->addTracks (files);
        without->addTracks (files);
        with->addMonitorPlugin ("Test Gain");
        with->session.monitor[0]->instance->setCurrentProgram (1);
        with->addMonitorPlugin ("Test Delay");
        const auto folderWith = tempFolder().getChildFile ("stems-with"), folderWithout = tempFolder().getChildFile ("stems-without");
        folderWith.deleteRecursively();
        folderWithout.deleteRecursively();
        test::check (with->renderTo (folderWith).isEmpty() && without->renderTo (folderWithout).isEmpty(), "both windows render");
        int compared = 0;
        bool same = true;
        for (auto& f : folderWithout.findChildFiles (juce::File::findFiles, false, "*.wav"))
        {
            ++compared;
            same = same && bytesOf (folderWith.getChildFile (f.getFileName())) == bytesOf (f) && bytesOf (f).getSize() > 1000;
        }
        test::check (compared >= 2 && same, "the stems and the mix are the same bytes with and without the monitor chain: " + juce::String (compared) + " files");
    }
}

void section16()
{
    std::printf ("[16] The MONITOR strip and the header\n");
    {
        auto w = makeWindow();
        w->addMonitorPlugin ("Test Gain");
        w->addMonitorPlugin ("Test Delay");
        const auto area = w->monitorStrip;
        bool ok = area.getY() >= 110 && w->arrange.getY() >= area.getBottom();
        for (auto* b : { static_cast<juce::Component*> (&w->monitorAddButton), static_cast<juce::Component*> (&w->monitorBypassButton) })
            ok = ok && inside (*b, *w) && b->getBottom() <= w->arrange.getY() && ! b->getBounds().intersects (w->positionBox);
        for (auto* b : w->monitorButtons)
            ok = ok && inside (*b, *w) && b->getBottom() <= w->arrange.getY() && b->getBounds().getRight() < w->monitorAddButton.getX();
        test::check (ok, "the strip sits under the header and above the arrangement, the plugins left of '+', CORRECTION on the right");
        test::check (w->monitorButtons[0]->getBounds().getRight() <= w->monitorButtons[1]->getX(), "the plugin buttons do not overlap");
    }
    {
        // a box as the export's was laid out: the last field behind the buttons (a plain component: a dialog box needs a display)
        juce::Component box;
        juce::TextEditor field;
        juce::TextButton first ("Export"), second ("Cancel");
        box.setBounds (100, 100, 400, 300);
        for (auto* c : std::initializer_list<juce::Component*> { &field, &first, &second }) box.addAndMakeVisible (c);
        field.setBounds (40, 250, 320, 22);
        first.setBounds (100, 257, 80, 28);
        second.setBounds (200, 257, 80, 28);
        keepFieldsAboveButtons (box);
        test::check (first.getY() >= field.getBottom() + 10 && second.getY() == first.getY() && first.getX() == 100 && first.getHeight() == 28 && box.getHeight() - first.getBottom() == 15,
                     "a box whose last field lies behind its buttons grows by what is missing: buttons at " + first.getBounds().toString() + " in " + box.getLocalBounds().toString());
        const auto before = box.getBounds();
        keepFieldsAboveButtons (box);
        test::check (box.getBounds() == before, "a box with room is left as it is");
    }
}
