// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// DAWproject import, export ranges and a cancelled measure or export.

#include "../WindowSupport.h"

void section69()
{
    std::printf ("[69] Lib menu DAWproject import: the item, one undo step for the tracks, clips and markers, a warped clip rendered while the window answers, the note names what was left out, a non-zip refused with the project unchanged\n");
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

        // a clip with warp markers: its stretch is rendered while the window answers under its message, and the import still finds the project as it was
        const auto warped = build ("warped", xml.replace ("<Audio><File path=\"audio/tone.wav\"/></Audio>",
            "<Warps timeUnit=\"beats\" contentTimeUnit=\"seconds\"><Audio channels=\"2\" duration=\"1\" sampleRate=\"48000\"><File path=\"audio/tone.wav\"/></Audio><Warp time=\"0\" contentTime=\"0\"/><Warp time=\"3\" contentTime=\"1\"/></Warps>"));
        const auto runSlow = w->editor.runSlow;
        w->editor.runSlow = [&runSlow] (const std::function<void()>& job) { runSlow ([&job] { job(); juce::Thread::sleep (400); }); };
        bool shown = false;
        juce::Timer::callAfterDelay (150, [&] { shown = w->loadingOverlay.isVisible() && w->closingTakeForChecks(); });
        chosen = warped;
        gErrors.clear();
        gNotes.clear();
        w->chooseAndImportDawproject();
        w->editor.runSlow = runSlow;
        test::check (shown && gErrors.empty() && w->session.tracks.size() == 2 && w->session.tracks[0]->clips.size() == 1 && w->session.tracks[0]->clips[0].isStretched()
                         && std::abs (w->session.tracks[0]->clips[0].stretch - 2.0) < 1.0e-3 && ! w->loadingOverlay.isVisible(),
                     "a warped clip comes in stretched (1 s over 3 beats at 90 bpm), rendered with the window answering: " + (gErrors.empty() ? juce::String() : gErrors[0]));
        w->editor.undo();
        test::check (w->session.tracks.empty(), "one undo takes it out");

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
