// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Imports, export ranges, the piano roll, moving tracks, tempos and the menus.

#include "../WindowSupport.h"

void section69()
{
    std::printf ("[69] Lib menu DAWproject import: the item, one undo step for the tracks, clips and markers, the note names what was left out, a non-zip refused with the project unchanged\n");
    {
        const auto root = tempFolder().getChildFile ("lib-import");
        root.deleteRecursively();
        root.createDirectory();
        const auto tone = makeWav ("lib-import-tone.wav", 48000);
        const auto build = [&] (const juce::String& name, const juce::String& xml) -> juce::File
        {
            const auto xmlFile = root.getChildFile (name + "-project.xml");
            xmlFile.replaceWithText (xml);
            juce::ZipFile::Builder b;
            b.addFile (xmlFile, 0, "project.xml");
            b.addFile (tone, 0, "audio/tone.wav");
            const auto out = root.getChildFile (name + ".dawproject");
            out.deleteFile();
            juce::FileOutputStream stream (out);
            b.writeToStream (stream, nullptr);
            return out;
        };
        const juce::String xml =
            "<Project version=\"1.0\"><Application name=\"Other\"/>"
            "<Transport><Tempo unit=\"bpm\" value=\"90\"/></Transport>"
            "<Structure>"
            "<Track contentType=\"audio\" id=\"t1\" name=\"Vocal\"><Channel role=\"regular\"><Devices><Vst3Plugin name=\"Eq\"/></Devices></Channel></Track>"
            "<Track contentType=\"notes\" id=\"t2\" name=\"Keys\"><Channel role=\"regular\"/></Track>"
            "</Structure>"
            "<Arrangement timeUnit=\"beats\"><Lanes timeUnit=\"beats\">"
            "<Lanes track=\"t1\"><Clips><Clip time=\"0\" duration=\"1\"><Audio><File path=\"audio/tone.wav\"/></Audio></Clip></Clips></Lanes>"
            "<Lanes track=\"t2\"><Clips><Clip time=\"0\" duration=\"4\"><Notes/></Clip></Clips></Lanes>"
            "</Lanes><Markers><Marker time=\"2\" name=\"Chorus\"/></Markers></Arrangement></Project>";
        const auto good = build ("session", xml);
        const auto notZip = root.getChildFile ("plain.dawproject");
        notZip.replaceWithText ("not a zip");

        auto w = makeWindow();
        const auto menuTexts = [] (juce::PopupMenu& m)
        {
            juce::StringArray texts;
            juce::PopupMenu::MenuItemIterator it (m, true);
            while (it.next()) texts.add (it.getItem().text);
            return texts;
        };
        auto menu = w->buildLibraryMenu();
        test::check (menuTexts (menu).contains ("Import DAWproject session..."), "the Lib menu has the item after the template section");

        // the chooser answers the file; the item's action runs the import
        juce::File chosen = good;
        w->chooseDawprojectFile = [&] (const juce::File&, std::function<void (const juce::StringArray&)> done) { done (juce::StringArray (chosen.getFullPathName())); };
        gErrors.clear();
        gNotes.clear();
        w->chooseAndImportDawproject();
        test::check (gErrors.empty() && w->session.tracks.size() == 2 && ! w->isDialogOpen(), "the import makes two tracks: the audio track and the MIDI track");
        test::check (w->session.tracks[0]->clips.size() == 1 && w->session.markers.size() == 1 && w->session.markers[0].name == "Chorus",
                     "the clip of Vocal and the marker Chorus are in the session");
        test::check (w->editor.undoLabel() == "Import session.dawproject", "the import is one undo step, named after the file");
        test::check (gNotes.size() == 1 && gNotes.back().startsWith ("Imported 2 tracks, 2 clips from session.dawproject; ") && gNotes.back().contains ("items not carried over")
                         && gNotes.back().contains ("plugins on 'Vocal'"),
                     "the note names the counts and what was left out: " + (gNotes.empty() ? juce::String ("<none>") : gNotes.back()));
        w->editor.undo();
        test::check (w->session.tracks.empty() && w->session.markers.empty(), "one undo takes the whole import out");

        // a file that is no DAWproject is refused, and the project is as it was
        w->addTracks ({ makeWav ("lib-import-keep.wav", 24000).getFullPathName() });
        const auto before = w->session.tracks.size();
        chosen = notZip;
        gErrors.clear();
        gNotes.clear();
        w->chooseAndImportDawproject();
        test::check (gErrors.size() == 1 && gErrors[0].contains ("not a DAWproject") && gNotes.empty(), "a file that is not a zip is refused, and told");
        test::check (w->session.tracks.size() == before && ! w->isDialogOpen() && w->session.markers.empty(), "the refused import changes nothing");

        // a recording refuses the import before any chooser
        w->chooseDawprojectFile = [] (const juce::File&, std::function<void (const juce::StringArray&)>) { gAsked.push_back ("chooser"); };
        gAsked.clear();
        gErrors.clear();
        w->session.renderBusy = true;
        w->chooseAndImportDawproject();
        w->session.renderBusy = false;
        test::check (gAsked.empty() && gErrors.size() == 1 && gErrors[0].contains ("A render is running"), "while a render runs the import is refused before the chooser");
    }
}

void section69b()
{
    std::printf ("[69b] Export range: the loop writes one file of the loop's length; each marker section writes a file named after its marker; refusals leave the folder empty\n");
    {
        const auto root = tempFolder().getChildFile ("export-ranges");
        root.deleteRecursively();
        root.createDirectory();
        const auto countFiles = [] (const juce::File& dir) { return dir.getNumberOfChildFiles (juce::File::findFiles); };
        const auto lengthOf = [] (const juce::File& f)
        {
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (f));
            return reader != nullptr ? (juce::int64) reader->lengthInSamples : (juce::int64) -1;
        };
        juce::File target;
        auto w = makeWindow();
        w->chooseRenderFolder = [&] (const juce::String&, const juce::File&, std::function<void (const juce::File&)> done) { done (target); };
        w->addTracks ({ makeWav ("range-src.wav", 48000).getFullPathName() });   // one second of audio

        // the loop: 12000 to 36000 samples is one file of 24000 samples
        w->editor.setLoop (12000, 36000, true);
        w->settings.exportRange = "loop";
        target = root.getChildFile ("loop");
        gErrors.clear();
        gNotes.clear();
        press (w->exportButton);
        test::check (gErrors.empty() && countFiles (target) == 1 && lengthOf (target.getChildFile ("loop.wav")) == 24000,
                     "the loop range writes exactly one loop.wav of the loop's 24000 samples");
        test::check (gNotes.size() == 1 && gNotes.back().startsWith ("Exported 1 file into ") && gNotes.back().contains ("loop.wav") && gNotes.back().contains ("LUFS"),
                     "the note names one file and its loudness: " + (gNotes.empty() ? juce::String ("<none>") : gNotes.back()));

        // the markers: three sections, the last to the end of the audio; a repeated name gets a number
        w->editor.addMarker ("Intro", 0, false);
        w->editor.addMarker ("Chorus", 16000, false);
        w->editor.addMarker ("Chorus", 32000, false);
        w->settings.exportRange = "markers";
        target = root.getChildFile ("markers");
        gErrors.clear();
        gNotes.clear();
        press (w->exportButton);
        test::check (gErrors.empty() && countFiles (target) == 3 && lengthOf (target.getChildFile ("Intro.wav")) == 16000 && lengthOf (target.getChildFile ("Chorus.wav")) == 16000
                         && lengthOf (target.getChildFile ("Chorus 2.wav")) == 16000,
                     "each marker section is a file named after its marker, the repeated name numbered");
        test::check (gNotes.size() == 1 && gNotes.back().startsWith ("Exported 3 files into ") && gNotes.back().contains ("Intro.wav"),
                     "the note names three files and the first one: " + (gNotes.empty() ? juce::String ("<none>") : gNotes.back()));

        // refusals: the loop off, and no markers; the folder stays empty
        w->editor.setLoop (12000, 36000, false);
        w->settings.exportRange = "loop";
        target = root.getChildFile ("loop-off");
        gErrors.clear();
        press (w->exportButton);
        test::check (gErrors.size() == 1 && gErrors[0].contains ("loop is off") && countFiles (target) == 0 && ! target.exists(),
                     "a loop that is off is refused with a message, and no folder is made");

        auto bare = makeWindow();
        bare->chooseRenderFolder = [&] (const juce::String&, const juce::File&, std::function<void (const juce::File&)> done) { done (root.getChildFile ("no-markers")); };
        bare->addTracks ({ makeWav ("range-bare.wav", 24000).getFullPathName() });
        bare->settings.exportRange = "markers";
        gErrors.clear();
        press (bare->exportButton);
        test::check (gErrors.size() == 1 && gErrors[0].contains ("There are no markers") && ! root.getChildFile ("no-markers").exists(),
                     "markers with none in the session are refused, and no folder is made");
        bare->settings.exportRange = "whole";
        w->settings.exportRange = "whole";
    }
}

void section69c()
{
    std::printf ("[69c] Cancel: with the cancel seam set, a LUFS measure is quiet and leaves no temporary folder; a cancelled profiled export writes no file and changes nothing\n");
    {
        const auto root = tempFolder().getChildFile ("cancel-check");
        root.deleteRecursively();
        root.createDirectory();
        const auto tempCount = [] { return juce::File::getSpecialLocation (juce::File::tempDirectory).findChildFiles (juce::File::findDirectories, false, "olympus-loudness-*").size(); };
        const auto countFiles = [] (const juce::File& dir) { return dir.getNumberOfChildFiles (juce::File::findFiles); };
        juce::File target;
        auto w = makeWindow();
        w->chooseRenderFolder = [&] (const juce::String&, const juce::File&, std::function<void (const juce::File&)> done) { done (target); };
        w->addTracks ({ makeWav ("cancel-src.wav", 48000).getFullPathName() });
        w->shouldCancelForTest = [] { return true; };

        const int tempBefore = tempCount();
        w->session.dirty = false;
        const bool undoBefore = w->editor.canUndo();
        gErrors.clear();
        gNotes.clear();
        press (w->loudnessButton);
        test::check (gErrors.empty() && gNotes.empty() && tempCount() == tempBefore && ! w->session.dirty && w->editor.canUndo() == undoBefore,
                     "a cancelled LUFS measure gives no note and no error, leaves no olympus-loudness folder, and changes nothing");

        w->settings.exportProfile = "streaming";
        w->settings.exportRange = "whole";   // the settings file is shared with the checks before: this export is the whole mix
        target = root.getChildFile ("cancelled");
        const auto tracksBefore = w->session.tracks.size();
        gErrors.clear();
        gNotes.clear();
        press (w->exportButton);
        test::check (gErrors.empty() && gNotes.empty() && countFiles (target) == 0 && ! target.exists(),
                     "a cancelled profiled export writes no file into its folder: errors " + juce::String (gErrors.size()) + ", notes " + juce::String (gNotes.size())
                         + ", files " + juce::String (countFiles (target)) + ", folder exists " + juce::String ((int) target.exists())
                         + (gErrors.empty() ? juce::String() : ", first error: " + gErrors[0]));
        test::check (w->session.tracks.size() == tracksBefore && ! w->session.dirty && w->session.tracks[0]->clips.size() == 1,
                     "a cancelled profiled export leaves the project unchanged");
        w->shouldCancelForTest = nullptr;

        // the Export dialog's rate, stems and saved profiles
        w->settings.exportProfile = "plain";
        w->settings.exportFormat = "wav";
        w->settings.exportMono = false;
        w->settings.exportLufs = 0.0;
        w->settings.exportRate = 44100;
        w->settings.exportStems = true;
        target = root.getChildFile ("rate-and-stems");
        press (w->exportButton);
        juce::WavAudioFormat wav;
        const auto openWav = [&wav] (const juce::File& f) { return std::unique_ptr<juce::AudioFormatReader> (wav.createReaderFor (f.createInputStream().release(), true)); };
        const auto mix = openWav (target.getChildFile ("mix.wav"));
        test::check (gErrors.empty() && mix != nullptr && mix->sampleRate == 44100.0 && countFiles (target.getChildFile ("stems")) == 1,
                     "Export at 44.1 kHz with the stems writes the mix at that rate and the stem in its folder");
        test::check (w->keepExportProfile ("For the car", 16) && w->settings.exportProfile == "For the car" && ! w->keepExportProfile ("streaming", 16) && ! gErrors.empty(),
                     "the dialog's choices are kept as a profile, which is then chosen; the name of a profile Olympus has is refused");
        gErrors.clear();
        w->settings.exportRate = 0;      // the profile has its own
        w->settings.exportStems = false;
        target = root.getChildFile ("by-profile");
        press (w->exportButton);
        const auto car = openWav (target.getChildFile ("mix.wav"));
        test::check (gErrors.empty() && car != nullptr && car->sampleRate == 44100.0 && car->bitsPerSample == 16 && countFiles (target.getChildFile ("stems")) == 1,
                     "an export by that profile has its bits, its rate and its stems");
        w->settings.exportProfile = "plain";
        w->settings.saveShared (tempFolder().getChildFile ("settings.xml"), [] (Settings& st) { st.exportProfiles.clear(); });
    }
}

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
