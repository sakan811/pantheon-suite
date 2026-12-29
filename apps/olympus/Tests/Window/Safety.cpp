// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Renders, unsaved changes, autosave, recovery and the output's limits.

#include "../WindowSupport.h"

void section19()
{
    std::printf ("[19] Safe start: a pedal left by a start that died skips the monitor chain or the last project (the files kept, a note says so); PLUGINS loads the chain; no pedal changes nothing. A plugin with no editor is said so\n");
    {
        const auto dir = tempFolder().getChildFile ("safe-start");
        dir.deleteRecursively();
        const auto settings = dir.getChildFile ("settings.xml");
        const auto monitorFile = Settings::monitorFile (settings);
        const auto monitorPedal = Settings::monitorPedalFile (settings);
        const auto projectPedal = Settings::projectPedalFile (settings);
        const auto project = dir.getChildFile ("song.olympus");
        const auto monitorNote = "Last start stopped loading the monitor chain";
        const auto projectNote = "Last start stopped opening the last project";

        {
            auto w = makeWindow (true, settings);
            test::check (w->addMonitorPlugin ("test gain") && monitorFile.existsAsFile(), "a monitor plugin is saved in monitor.xml");
        }
        const auto before = monitorFile.loadFileAsString();

        // the last start died while loading the chain: its pedal is still there
        monitorPedal.replaceWithText ("loading the monitor chain\n");
        {
            auto w = makeWindow (true, settings);
            test::check (! w->monitorChainLoaded() && w->monitorChainSkipped() && w->session.monitor.empty(), "a chain whose pedal is there is not loaded");
            test::check (! monitorPedal.existsAsFile(), "the pedal is removed at this start");
            test::check (noteMentions (*w, monitorNote, ui::Severity::warning), "and a note at the foot says so");
            test::check (monitorFile.loadFileAsString() == before, "monitor.xml is byte-identical");
            w->loadSkippedMonitorChain();
            test::check (w->monitorChainLoaded() && w->session.monitor.size() == 1 && ! w->monitorChainSkipped() && ! monitorPedal.existsAsFile(),
                         "PLUGINS > Load saved monitor chain reads it, and leaves no pedal behind");
            test::check (! noteMentions (*w, monitorNote, ui::Severity::warning), "and the note goes");
        }

        // no pedal: the chain loads as before, and no note
        {
            auto w = makeWindow (true, settings);
            test::check (w->monitorChainLoaded() && w->session.monitor.size() == 1 && ! w->monitorChainSkipped() && ! noteMentions (*w, monitorNote, ui::Severity::warning),
                         "without a pedal the chain loads as before, with no note");
        }
        test::check (! monitorPedal.existsAsFile(), "and no pedal is left");

        // the last project: a pedal means the start died opening it, so it is not opened again
        {
            auto w = makeWindow (true, settings);
            w->addTracks ({ makeWav ("safe.wav").getFullPathName() });
            test::check (w->saveTo (project), "a project to reopen is saved");
        }
        Settings saved = Settings::load (settings);
        saved.lastProject = project.getFullPathName();
        saved.save (settings);
        const auto projectBefore = project.loadFileAsString();
        projectPedal.replaceWithText ("opening the last project\n");
        {
            auto w = makeWindow (true, settings);
            w->openLastProjectAtStart();
            test::check (w->session.projectFile == juce::File() && w->session.tracks.empty() && ! projectPedal.existsAsFile(),
                         "a last project whose pedal is there is not opened again; the pedal is removed");
            test::check (noteMentions (*w, projectNote, ui::Severity::warning), "and a note says so");
            test::check (project.loadFileAsString() == projectBefore, "the project file is byte-identical");
        }
        {
            auto w = makeWindow (true, settings);
            w->openLastProjectAtStart();
            test::check (w->session.projectFile == project && ! w->session.tracks.empty() && ! projectPedal.existsAsFile(),
                         "without a pedal the last project opens as before");
        }

        // a plugin that says it has an editor and gives none: the window says so
        struct NoEditor : test::GainPlugin
        {
            NoEditor() : test::GainPlugin ("Silent Plugin", 0) {}
            bool hasEditor() const override { return true; }
        };
        auto w = makeWindow();
        w->session.catalog.addInternal (test::GainPlugin::description ("Silent Plugin"), [] (double, int) { return std::make_unique<NoEditor>(); });
        juce::String error;
        const int track = w->session.addEmptyTrack ("Ed");
        test::check (w->session.addPlugin (track, "Silent Plugin", -1, error), "a plugin with no editor is added: " + error);
        gErrors.clear();
        w->openEditor (track, 0);
        test::check (gErrors.size() == 1 && gErrors.back() == "Silent Plugin has no editor window", "a plugin that gives no editor is said so, not silent");
    }
}

void section20()
{
    std::printf ("[20] Render: a cancel is quiet and leaves no stem of its run; a success names the folder and the files and reveals it; mix only writes exactly mix.wav, the same bytes as the full mix; 16 and 24 bit; the choice is remembered\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("r-a.wav").getFullPathName(), makeWav ("r-b.wav").getFullPathName() });
        const auto home = tempFolder().getChildFile ("render-options");
        home.deleteRecursively();

        const auto cancelled = home.getChildFile ("cancelled");
        RenderResult cres;
        gErrors.clear();
        gNotes.clear();
        // the cancel comes from the progress callback, and only once a stem of this run is on disk: the test proves the files existed
        bool stemExisted = false;
        const auto cerr = w->renderTo (cancelled, [&] (float)
        {
            stemExisted = stemExisted || cancelled.findChildFiles (juce::File::findFiles, false, "*.wav").size() > 0;
            return ! stemExisted;
        }, false, {}, &cres);
        w->finishRender (cancelled, cres, cerr);
        test::check (stemExisted, "the cancel came after a stem was written: the files existed when it was asked");
        test::check (cres.stopped && cerr == "Stopped." && gErrors.empty() && gNotes.empty(), "a cancelled render is quiet: no message, no note");
        test::check (cancelled.findChildFiles (juce::File::findFiles, false, "*.wav").isEmpty(), "and the stems it had written are deleted");

        const auto full = home.getChildFile ("full");
        juce::File shown;
        w->reveal = [&shown] (const juce::File& f) { shown = f; };
        RenderResult fres;
        const auto ferr = w->renderTo (full, {}, false, {}, &fres);
        w->finishRender (full, fres, ferr);
        test::check (ferr.isEmpty() && fres.stems.size() == 2 && ! fres.mixFile.isEmpty(), "the full render writes two stems and the mix");
        test::check (gNotes.size() == 1 && gNotes.back() == "Rendered 2 stems and mix.wav into " + full.getFullPathName(), "the success names the folder and the files: " + (gNotes.empty() ? juce::String() : gNotes.back()));
        test::check (shown == full, "and the folder is revealed");
        w->reveal = [] (const juce::File&) {};

        RenderOptions mixOnly;
        mixOnly.writeStems = false;
        const auto only = home.getChildFile ("mix-only");
        test::check (w->renderTo (only, {}, false, mixOnly).isEmpty(), "mix only renders");
        const auto written = only.findChildFiles (juce::File::findFiles, false, "*");
        test::check (written.size() == 1 && written[0].getFileName() == "mix.wav", "mix only writes exactly one file, mix.wav");
        test::check (bytesOf (only.getChildFile ("mix.wav")) == bytesOf (full.getChildFile ("mix.wav")) && bytesOf (full.getChildFile ("mix.wav")).getSize() > 1000,
                     "and its bytes are those of the full render's mix");

        RenderOptions nothing;
        nothing.writeStems = false;
        nothing.writeMix = false;
        test::check (! w->renderTo (home.getChildFile ("nothing"), {}, false, nothing).isEmpty(), "with neither stems nor mix it is refused");

        auto bitsOf = [] (const juce::File& f)
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::InputStream> in (f.createInputStream());
            std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (in.release(), true));
            return reader != nullptr ? (int) reader->bitsPerSample : 0;
        };
        for (int bits : { 16, 24 })
        {
            RenderOptions o;
            o.bits = bits;
            const auto folder = home.getChildFile ("bits-" + juce::String (bits));
            test::check (w->renderTo (folder, {}, false, o).isEmpty(), juce::String (bits) + "-bit renders");
            const auto files = folder.findChildFiles (juce::File::findFiles, false, "*.wav");
            bool all = files.size() == 3;
            for (auto& f : files) all = all && bitsOf (f) == bits;
            test::check (all, "every stem and the mix are " + juce::String (bits) + "-bit: " + juce::String (files.size()) + " files");
        }

        const auto settingsFile = tempFolder().getChildFile ("render-choice.xml");
        Settings chosen;
        chosen.renderBits = 24;
        chosen.renderStems = false;
        chosen.save (settingsFile);
        const auto back = Settings::load (settingsFile);
        test::check (back.renderBits == 24 && ! back.renderStems, "the render choice is remembered in settings.xml");
        const auto older = tempFolder().getChildFile ("render-older.xml");
        older.replaceWithText ("<OlympusSettings lastProject=\"\"/>");
        const auto old = Settings::load (older);
        test::check (old.renderBits == 32 && old.renderStems, "an older settings file has the defaults: 32-bit float, stems on");
    }
}

void section21()
{
    std::printf ("[21] A render holds the session's lock: the message thread does not wait for it (the arrangement shows its last model, the timer runs), and renderRunning is true while it runs\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("nb.wav").getFullPathName() });
        w->arrange.refresh();

        std::atomic<bool> held { false }, release { false };
        std::thread holder ([&]
        {
            w->session.renderBusy = true;                  // what a render does, then holds the lock for its whole run
            const juce::ScopedLock sl (w->session.lock);
            held = true;
            while (! release)
                std::this_thread::sleep_for (std::chrono::milliseconds (2));
            w->session.renderBusy = false;
        });
        while (! held)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        w->arrange.refresh();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);   // the window's timer runs meanwhile
        const double took = juce::Time::getMillisecondCounterHiRes() - t0;
        release = true;
        holder.join();
        test::check (took < 1000.0, test::fmt ("refresh and the timer return while the lock is held: %d ms", (int) took));

        bool sawBusy = false;
        w->renderTo (tempFolder().getChildFile ("nb-render"), [&] (float) { sawBusy = sawBusy || w->session.renderRunning(); return true; });
        test::check (sawBusy && ! w->session.renderRunning(), "renderRunning is true during the render and false after it");
    }
}

void section22()
{
    std::printf ("[22] A take that runs when the project is quit or NEW is placed first (a clip, the project dirty), then the question is asked\n");
    {
        auto w = makeWindow();
        juce::String error;
        w->session.addEmptyTrack ("Gtr");
        w->session.setTrackArm (0, true, error);
        w->setDeviceForTest (fakeDevice (48000.0, 0, 0));
        w->seek (0);
        test::check (w->startRecording(), "REC starts");
        juce::int64 fed = 0;
        feedDevice (*w, fed, 48000.0, 4800);
        gAsked.clear();
        gAnswer = false;
        bool quit = false;
        w->askToDiscard ("Quit and lose them?", [&] { quit = true; });
        test::check (! w->isRecording() && w->session.tracks[0]->clips.size() == 1 && w->session.dirty, "quit: the take is placed as a clip and the project is dirty");
        test::check (gAsked.size() == 1 && ! quit, "then it is asked, and Cancel keeps the window open");
        w->editor.undo();
        test::check (w->session.tracks[0]->clips.empty(), "the take is one undo step");

        auto n = makeWindow();
        juce::String err2;
        n->session.addEmptyTrack ("Gtr");
        n->session.setTrackArm (0, true, err2);
        n->setDeviceForTest (fakeDevice (48000.0, 0, 0));
        n->seek (0);
        test::check (n->startRecording(), "REC starts in a second window");
        feedDevice (*n, fed, 48000.0, 2400);
        gAnswer = true;   // Discard
        n->askToDiscard ("Start a new project and lose them?", [&] { n->newProject(); });
        test::check (! n->isRecording() && n->session.tracks.empty() && gAsked.size() == 2, "NEW: the take is stopped first, then the question is asked, and Discard starts the new project");
    }
}

void section23()
{
    std::printf ("[23] Quit, NEW and OPEN with changes ask Save, Don't save or Cancel: Save writes a project with a file; one without gets the Save As chooser and goes on only once it is written; a cancelled chooser cancels the whole action\n");
    {
        const auto folder = tempFolder().getChildFile ("save-cases");
        folder.deleteRecursively();
        folder.createDirectory();
        auto w = makeWindow (true, folder.getChildFile ("settings.xml"));
        w->addTracks ({ makeWav ("sv.wav").getFullPathName() });
        const auto named = folder.getChildFile ("named.olympus");
        test::check (w->saveTo (named) && ! w->session.dirty, "a project with a file");

        bool went = false;
        w->askUnsaved = [] (const juce::String&) { return MainComponent::Unsaved::save; };
        w->session.dirty = true;
        w->askToDiscard ("Quit?", [&] { went = true; });
        test::check (went && ! w->session.dirty && named.existsAsFile(), "Save writes the project with its file, then goes on");

        w->askUnsaved = [] (const juce::String&) { return MainComponent::Unsaved::cancel; };
        w->session.dirty = true;
        went = false;
        w->askToDiscard ("Quit?", [&] { went = true; });
        test::check (! went && w->session.dirty, "Cancel goes on with nothing, and the changes stay");

        w->askUnsaved = [] (const juce::String&) { return MainComponent::Unsaved::discard; };
        went = false;
        w->askToDiscard ("Quit?", [&] { went = true; });
        test::check (went, "Don't save goes on without writing");

        auto u = makeWindow (true, folder.getChildFile ("settings.xml"));
        u->addTracks ({ makeWav ("sv2.wav").getFullPathName() });
        const auto target = folder.getChildFile ("untitled-saved.olympus");
        gSaveTarget = target;
        u->askUnsaved = [] (const juce::String&) { return MainComponent::Unsaved::save; };
        went = false;
        u->askToDiscard ("Quit?", [&] { went = true; });
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);   // the action runs on the next message, after the chooser's callback (F2)
        test::check (went && target.existsAsFile() && u->session.projectFile == target && ! u->session.dirty,
                     "Save on a project with no file runs the Save As chooser, and goes on once the file is written");

        auto v = makeWindow (true, folder.getChildFile ("settings.xml"));
        v->addTracks ({ makeWav ("sv3.wav").getFullPathName() });
        gSaveTarget = juce::File();   // the chooser is cancelled
        v->askUnsaved = [] (const juce::String&) { return MainComponent::Unsaved::save; };
        went = false;
        v->askToDiscard ("Quit?", [&] { went = true; });
        test::check (! went && v->session.dirty && v->session.projectFile == juce::File(), "a cancelled chooser cancels the whole action");
        gSaveTarget = juce::File();
    }
}

void section24()
{
    std::printf ("[24] Autosave: autosaveNow writes beside the project without changing the session; a save deletes it; NEW deletes the untitled one; recovery offers a newer autosave, opens it with changes and its project file, and Ignore deletes it\n");
    {
        const auto folder = tempFolder().getChildFile ("autosave-case");
        folder.deleteRecursively();
        folder.createDirectory();
        const auto settings = folder.getChildFile ("settings.xml");
        auto w = makeWindow (true, settings);
        w->addTracks ({ makeWav ("au.wav").getFullPathName() });
        const auto song = folder.getChildFile ("song.olympus");
        const auto autosave = folder.getChildFile ("song.olympus.autosave");
        test::check (w->saveTo (song) && ! w->session.dirty, "the project is saved");
        song.setLastModificationTime (juce::Time::getCurrentTime() - juce::RelativeTime::seconds (60));
        w->checkExternalProjectChange();   // the window's timer sees the new time, as in the app: a save would ask about a file that others changed
        w->editor.setGrid (Grid::Half);
        const auto name = w->session.name;
        const auto file = w->session.projectFile;
        test::check (w->autosaveNow() && autosave.existsAsFile(), "autosaveNow writes song.olympus.autosave beside the project");
        test::check (w->session.dirty && w->session.projectFile == file && w->session.name == name, "and leaves the session as it was: dirty, its file, its name");
        Session copy;
        juce::String err;
        test::check (copy.load (autosave, err) && copy.tracks.size() == 1 && copy.grid == Grid::Half, "the autosave is a project: it loads with the changes");

        test::check (w->saveProject() && ! autosave.existsAsFile() && ! w->session.dirty, "a save deletes the autosave");

        auto u = makeWindow (true, settings);
        u->addTracks ({ makeWav ("au2.wav").getFullPathName() });
        const auto untitled = folder.getChildFile ("autosave-untitled.olympus");
        test::check (u->autosaveNow() && untitled.existsAsFile() && u->session.projectFile == juce::File() && u->session.dirty,
                     "an untitled session autosaves as autosave-untitled.olympus beside settings.xml");
        u->newProject();
        test::check (! untitled.existsAsFile(), "NEW deletes the untitled autosave");

        // recovery: the project is older than its autosave, so the next start offers it
        auto a = makeWindow (true, settings);
        a->addTracks ({ makeWav ("au3.wav").getFullPathName() });
        a->openProject (song);
        a->editor.setGrid (Grid::Quarter);
        song.setLastModificationTime (juce::Time::getCurrentTime() - juce::RelativeTime::seconds (60));
        a->editor.setGrid (Grid::Half);
        test::check (a->autosaveNow() && autosave.existsAsFile(), "a changed project has its autosave again");
        auto r = makeWindow (true, settings);
        r->openProject (song);
        gRecoverAnswer = true;
        test::check (r->offerRecovery() && r->session.dirty && r->session.projectFile == song && r->session.grid == Grid::Half,
                     "recovery opens the autosave with changes, and the project file it belongs to");
        test::check (r->session.tracks.size() == 1 && r->session.tracks[0]->name == "au", "the recovered session holds what the autosave held: its one track");

        auto ig = makeWindow (true, settings);
        ig->openProject (song);
        gRecoverAnswer = false;
        test::check (ig->offerRecovery() && ! autosave.existsAsFile() && ! ig->session.dirty, "Ignore deletes the autosave, and the project stays as it was");

        auto ut = makeWindow (true, settings);
        ut->addTracks ({ makeWav ("au4.wav").getFullPathName() });
        ut->session.dirty = true;
        ut->autosaveNow();
        auto ur = makeWindow (true, settings);
        gRecoverAnswer = true;
        test::check (ur->offerRecovery() && ur->session.projectFile == juce::File() && ur->session.dirty && ur->session.tracks.size() == 1,
                     "an untitled autosave is offered and opens as an untitled session with changes");
        gRecoverAnswer = false;
        ur->newProject();
    }
}

void section25()
{
    std::printf ("[25] While a render holds the session's lock, the window paints, updates its transport and runs its timer without waiting for it (a watchdog releases the lock after 3 s, so a regression fails and does not hang)\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("pl.wav").getFullPathName() });
        w->arrange.refresh();

        std::atomic<bool> held { false }, release { false }, done { false };
        std::thread holder ([&]
        {
            w->session.renderBusy = true;                  // what a render does, then holds the lock for its whole run
            const juce::ScopedLock sl (w->session.lock);
            held = true;
            while (! release)
                std::this_thread::sleep_for (std::chrono::milliseconds (2));
            w->session.renderBusy = false;
        });
        std::thread watchdog ([&]
        {
            const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds (3);
            while (! done && std::chrono::steady_clock::now() < limit)
                std::this_thread::sleep_for (std::chrono::milliseconds (5));
            release = true;
        });
        while (! held)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));

        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        const auto snap = w->createComponentSnapshot (w->getLocalBounds());   // paint of the whole window
        juce::MessageManager::getInstance()->runDispatchLoopUntil (200);     // the timer (which updates the transport) and the paints run meanwhile
        const double took = juce::Time::getMillisecondCounterHiRes() - t0;
        done = true;
        release = true;
        holder.join();
        watchdog.join();
        test::check (snap.isValid() && took < 1000.0,
                     test::fmt ("paint, updateTransport and the timer return while a render holds the lock: %d ms", (int) took));
    }
}

void section27()
{
    std::printf ("[27] Autosave, negative: an autosave older than its project is not offered; saving another project leaves this one's autosave; a failed open keeps the autosave\n");
    {
        const auto folder = tempFolder().getChildFile ("autosave-negative");
        folder.deleteRecursively();
        folder.createDirectory();
        const auto settings = folder.getChildFile ("settings.xml");
        const auto a = folder.getChildFile ("a.olympus"), b = folder.getChildFile ("b.olympus"), c = folder.getChildFile ("c.olympus");

        auto w = makeWindow (true, settings);
        w->addTracks ({ makeWav ("na.wav").getFullPathName() });
        test::check (w->saveTo (a), "project A is saved");
        w->editor.setGrid (Grid::Half);
        test::check (w->autosaveNow() && a.getSiblingFile ("a.olympus.autosave").existsAsFile(), "A has an autosave");
        a.getSiblingFile ("a.olympus.autosave").setLastModificationTime (juce::Time::getCurrentTime() - juce::RelativeTime::seconds (120));
        a.setLastModificationTime (juce::Time::getCurrentTime());
        auto r = makeWindow (true, settings);
        r->openProject (a);
        gRecoverAnswer = true;
        test::check (! r->offerRecovery() && ! r->session.dirty, "an autosave older than its project is not offered");
        test::check (a.getSiblingFile ("a.olympus.autosave").existsAsFile(), "and it is kept");

        auto wb = makeWindow (true, settings);
        wb->addTracks ({ makeWav ("nb2.wav").getFullPathName() });
        test::check (wb->saveTo (b), "project B is saved");
        wb->editor.setGrid (Grid::Half);
        test::check (wb->autosaveNow() && b.getSiblingFile ("b.olympus.autosave").existsAsFile(), "B has an autosave");
        auto wc = makeWindow (true, settings);
        wc->addTracks ({ makeWav ("nc.wav").getFullPathName() });
        test::check (wc->saveTo (c) && b.getSiblingFile ("b.olympus.autosave").existsAsFile(),
                     "saving another project (C) leaves B's autosave");

        wb->openProject (folder.getChildFile ("missing.olympus"));
        test::check (b.getSiblingFile ("b.olympus.autosave").existsAsFile() && wb->session.projectFile == b,
                     "a failed open keeps the autosave of the session that stays");
    }
}

void section28()
{
    std::printf ("[28] NEW, OPEN and Quit wait while a render runs: they are refused with the reason, and nothing proceeds\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("rb.wav").getFullPathName() });
        w->session.dirty = true;
        bool proceeded = false;
        gErrors.clear();
        w->session.renderBusy = true;
        w->askToDiscard ("Start a new project and lose them?", [&] { proceeded = true; });
        w->session.renderBusy = false;
        test::check (! proceeded && gErrors.size() == 1 && gErrors[0] == "A render is running: wait for it or cancel it first.",
                     "a NEW, OPEN or Quit while a render runs is refused with the reason");
    }
}

void section29()
{
    std::printf ("[29] Master section: the meter and the peak read-out follow the master; CLIP latches at 0 dBFS until clicked; a fader drag is one undo step\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeLevelWav ("master-6.wav", 0.5f).getFullPathName() });   // a peak of 0.5: -6.0 dBFS
        w->seek (0);
        if (! w->isPlaying()) w->togglePlay();
        masterBlock (*w, 0.0);
        test::check (std::abs (w->masterPeakDb() + 6.0f) < 0.3f && ! w->masterClipLatched(), "a signal at -6 dBFS reads about -6 dB on the master, and does not clip");

        w->editor.setMasterDb (12.0f);
        w->seek (0);
        if (! w->isPlaying()) w->togglePlay();
        masterBlock (*w, 100.0);
        test::check (w->masterClipLatched() && w->masterPeakDb() > 5.0f, "with the master at +12 dB the CLIP lamp latches");
        if (w->isPlaying()) w->togglePlay();
        masterBlock (*w, 200.0, 512);   // the signal has stopped
        test::check (w->masterClipLatched() && w->masterPeakDb() > 5.0f, "the lamp stays latched after the signal stops, and the read-out holds the peak");
        masterBlock (*w, 2500.0, 512);  // two seconds on: the hold has run out
        test::check (w->masterPeakDb() <= -99.9f && w->masterClipLatched(), "after two seconds the read-out falls back to the silence; the lamp is still lit");
        layoutCheck (*w, "the master section at the design size");
        press (w->masterClipLamp);
        test::check (! w->masterClipLatched(), "a click on CLIP clears the lamp");

        // the fader: one drag is one undo step, and undo puts back the gain the drag started from
        w->updateMaster (2600.0);
        test::check (std::abs (w->masterFader.getValue() - 12.0) < 0.01, "the fader shows the master's gain (+12 dB)");
        const float before = w->session.masterDb;
        w->masterFader.onDragStart();
        w->masterFader.setValue (-6.0, juce::sendNotificationSync);
        w->masterFader.setValue (-9.0, juce::sendNotificationSync);
        w->masterFader.onDragEnd();
        test::check (std::abs (w->session.masterDb + 9.0f) < 0.01f && w->editor.undoLabel() == "Master gain", "a drag sets the gain and is the step Master gain");
        test::check (w->editor.undo() && std::abs (w->session.masterDb - before) < 0.01f, "one undo restores the gain from before the drag");
        w->updateMaster (2700.0);
        test::check (std::abs (w->masterFader.getValue() - (double) before) < 0.01, "and the fader follows the restored gain");
    }
}

void section30()
{
    std::printf ("[30] Output ceiling: the device's output is held at full scale at +12 dB; the master's peak is read before it; the mix of a render keeps its samples over 1.0\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeLevelWav ("ceiling.wav", 0.5f).getFullPathName() });
        w->editor.setMasterDb (12.0f);
        w->seek (0);
        if (! w->isPlaying()) w->togglePlay();
        juce::AudioBuffer<float> through (2, 4800);
        w->renderAudioBlock (through);   // the transport's own path: no ceiling
        test::check (through.getMagnitude (0, 0, 4800) > 1.5f, "the transport's samples go over full scale at +12 dB (about 2.0)");
        const float devicePeak = playPeak (*w);   // the device's path: held
        test::check (devicePeak <= 1.0f && devicePeak > 0.999f, "the device's output is held at full scale");
        w->updateMaster (0.0);
        test::check (w->masterClipLatched() && w->masterPeakDb() > 5.0f, "the master's peak is read before the ceiling, so CLIP lights although the device is held");

        const auto folder = takesFolder().getChildFile ("ceiling-render");
        test::check (w->renderTo (folder).isEmpty(), "the render of the same session is written");
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (folder.getChildFile ("mix.wav")));
        juce::AudioBuffer<float> mix (2, reader != nullptr ? (int) reader->lengthInSamples : 0);
        if (reader != nullptr) reader->read (&mix, 0, mix.getNumSamples(), 0, true, true);
        const float mixPeak = juce::jmax (mix.getMagnitude (0, 0, mix.getNumSamples()), mix.getMagnitude (1, 0, mix.getNumSamples()));
        test::check (mixPeak > 1.5f, "mix.wav keeps its samples over full scale: the ceiling is the device's alone");
    }
}

void section31()
{
    std::printf ("[31] Disk problems of a take: the frames the disk could not take, and a file whose writes failed, are reported when the take stops; a clean take says nothing\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("disk.wav").getFullPathName() });
        juce::String error;
        w->setDeviceForTest (fakeDevice());   // 48 kHz
        test::check (w->session.setTrackArm (0, true, error) && w->session.setTrackInput (0, 0, -1, error), "the track is armed on input 1");
        juce::int64 fed = 0;
        gErrors.clear();
        test::check (w->startRecording(), "REC starts a take");
        feedDevice (*w, fed, 48000.0, 4800);
        w->recorderForChecks().lostForTest (0, 480);   // the disk refused 480 frames (10 ms)
        w->stopRecording();
        test::check (gErrors.size() == 1 && gErrors[0].contains ("480 samples (10 ms) of the take were lost because the disk could not keep up: the take is shorter by that much and what follows the loss sits that much early."),
                     "a take the disk could not keep up with says how much is lost");

        gErrors.clear();
        test::check (w->startRecording(), "a second take starts");
        feedDevice (*w, fed, 48000.0, 1024);
        w->recorderForChecks().failedForTest (0);      // its file's writes failed
        w->stopRecording();
        test::check (gErrors.size() == 1 && gErrors[0].startsWith ("The take could not be written: ") && gErrors[0].contains ("-take-"),
                     "a take whose file could not be written is said, with its file");

        gErrors.clear();
        test::check (w->startRecording(), "a third take starts");
        feedDevice (*w, fed, 48000.0, 1024);
        w->stopRecording();
        test::check (gErrors.empty(), "a clean take says nothing");

        // The disk itself stops: the takes go on into memory for about six seconds, what comes after is lost, counted and shown.
        auto& rec = w->recorderForChecks();
        gErrors.clear();
        test::check (w->startRecording(), "a take starts");
        rec.stallDiskForTest (true);
        for (int i = 0; i < 11; ++i)
            feedDevice (*w, fed, 48000.0, 24000);   // 5.5 s
        test::check (rec.samplesDropped() == 0 && rec.ringFillPercent() > 85.0, test::fmt ("the disk stalls for 5.5 s: nothing is lost, and the buffer is %.0f %% full", rec.ringFillPercent()));
        for (int i = 0; i < 5; ++i)
            feedDevice (*w, fed, 48000.0, 24000);   // 8 s in all
        const auto lost = rec.samplesDropped();
        test::check (std::abs ((double) lost / 48000.0 - 2.0) < 0.1, test::fmt ("8 s: what is over about six seconds is lost (%.2f s)", (double) lost / 48000.0));
        rec.stallDiskForTest (false);
        w->stopRecording();
        const auto& take = w->session.tracks[0]->clips.back();
        test::check (gErrors.size() == 1 && gErrors[0].contains (juce::String (lost) + " samples") && gErrors[0].contains ("the disk could not keep up"), "... and the window says how many samples");
        test::check (take.offset + take.length == 8 * 48000 - lost, "... and the take on the track holds every other one");
    }
}

void section32()
{
    std::printf ("[32] The empty scan: with no plugin found the foot says where to look, unless the scan is suite-only (then it says nothing about the scan)\n");
    {
        auto none = makeWindow (false);
        test::check (noteMentions (*none, "PLUGINS > Look in a folder", ui::Severity::warning), "no plugin found: the note says where to look");
        none->session.catalog.setSuiteOnly (true);
        test::check (! noteMentions (*none, "No plugin found", ui::Severity::warning), "suite only, with none of the suite found: no note about the scan");
        auto found = makeWindow (true);
        test::check (! noteMentions (*found, "No plugin found", ui::Severity::warning), "with plugins found there is no note");
        // a scan queued or running (the start's scan, before the first one finished) says nothing about the plugins yet
        auto busy = makeWindow (false);
        busy->setScanStateForChecks (true, false);
        test::check (! noteMentions (*busy, "No plugin found", ui::Severity::warning), "a scan queued at the start: no note yet");
        busy->setScanStateForChecks (false, true);
        test::check (! noteMentions (*busy, "No plugin found", ui::Severity::warning), "a scan running: no note yet");
        busy->setScanStateForChecks (false, false);
        test::check (noteMentions (*busy, "PLUGINS > Look in a folder", ui::Severity::warning), "the scan finished with none: the note says where to look");
    }
}

void section33()
{
    std::printf ("[33] The device's output, the master's load and the CLIP latch: NaN is 0 and an infinity the rail; a master above +12 dB is set to +12 dB with a warning and the fader is set once; its tooltip shows the value; OPEN clears CLIP; two takes that lose samples name their tracks\n");
    {
        // a float clip with a NaN, +inf and -inf: the device's output has none of them and the NaN is 0
        const auto file = tempFolder().getChildFile ("nonfinite.wav");
        file.deleteFile();
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}
                                                           .withSampleRate (48000.0)
                                                           .withNumChannels (2)
                                                           .withBitsPerSample (32)
                                                           .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
            juce::AudioBuffer<float> b (2, 4800);
            b.clear();
            for (int ch = 0; ch < 2; ++ch)
            {
                b.setSample (ch, 100, std::numeric_limits<float>::quiet_NaN());
                b.setSample (ch, 200, std::numeric_limits<float>::infinity());
                b.setSample (ch, 300, -std::numeric_limits<float>::infinity());
            }
            writer->writeFromAudioSampleBuffer (b, 0, 4800);
        }
        auto w = makeWindow();
        w->addTracks ({ file.getFullPathName() });
        w->seek (0);
        if (! w->isPlaying()) w->togglePlay();
        std::vector<std::vector<float>> in (4, std::vector<float> (1000, 0.0f));
        std::vector<std::vector<float>> out (2, std::vector<float> (1000, 0.0f));
        const float* inPtr[4] = { in[0].data(), in[1].data(), in[2].data(), in[3].data() };
        float* outPtr[2] = { out[0].data(), out[1].data() };
        w->io.deviceBlock (inPtr, 4, outPtr, 2, 1000);
        bool clean = true;
        for (auto& channel : out)
            for (float v : channel)
                clean = clean && std::isfinite (v) && v >= -1.0f && v <= 1.0f;
        test::check (clean, "the device's output has no NaN and no value outside [-1, 1] when the clip holds a NaN and infinities");
        // the clip's frames come out 64 samples later than the file's (the transport's own offset), so the rails are found, then the NaN is
        // 100 samples before the +inf and the -inf 100 after it: a NaN that the old clip turned into +1.0 would show here
        int plus = -1;
        for (int i = 0; i < 1000 && plus < 0; ++i)
            if (out[0][(size_t) i] == 1.0f) plus = i;
        const bool rails = plus >= 100 && plus + 100 < 1000 && out[0][(size_t) (plus + 100)] == -1.0f && out[1][(size_t) plus] == 1.0f;
        test::check (rails, "+inf and -inf are the rails: +1 at one sample, -1 a hundred samples later");
        test::check (rails && out[0][(size_t) (plus - 100)] == 0.0f && out[1][(size_t) (plus - 100)] == 0.0f, "the NaN sample is 0");

        // two takes that lose samples: the message names the largest loss and the other track
        auto disk = makeWindow();
        disk->addTracks ({ makeWav ("lossA.wav").getFullPathName(), makeWav ("lossB.wav").getFullPathName() });
        juce::String error;
        disk->setDeviceForTest (fakeDevice());
        test::check (disk->session.setTrackArm (0, true, error) && disk->session.setTrackInput (0, 0, -1, error)
                         && disk->session.setTrackArm (1, true, error) && disk->session.setTrackInput (1, 0, -1, error), "both tracks are armed");
        juce::int64 fed = 0;
        gErrors.clear();
        test::check (disk->startRecording(), "REC starts a take on two tracks");
        feedDevice (*disk, fed, 48000.0, 4800);
        disk->recorderForChecks().lostForTest (0, 480);
        disk->recorderForChecks().lostForTest (1, 240);
        disk->stopRecording();
        const auto expected = "480 samples (10 ms) of the take on track '" + disk->session.tracks[0]->name + "' (the largest loss; the takes on "
                              + disk->session.tracks[1]->name + " lost some too) were lost";
        test::check (gErrors.size() == 1 && gErrors[0].contains (expected), "two takes that lost samples: the largest is named, and the other track too");

        // a project with +18 dB opens at +12 dB with a warning; the fader shows 12 and is not set again on the next tick
        const auto project = tempFolder().getChildFile ("master18.olympus");
        {
            Session saved;
            saved.masterDb = 18.0f;
            juce::String saveError;
            test::check (saved.save (project, saveError), "a project with +18 dB is saved: " + saveError);
        }
        auto m = makeWindow();
        m->openProject (project);
        test::check (std::abs (m->session.masterDb - 12.0f) < 0.01f, "the project opens at +12 dB");
        test::check (m->session.warnings.joinIntoString ("\n").contains ("The master gain was above +12 dB and is set to +12 dB."), "and a warning says so");
        m->updateMaster (2600.0);
        test::check (std::abs (m->masterFader.getValue() - 12.0) < 0.01, "the fader shows +12");
        test::check (m->masterFader.getTooltip() == "Master gain +12.0 dB (double-click for 0 dB)", "the fader's tooltip shows +12.0 dB");
        m->masterFader.setValue (11.97, juce::dontSendNotification);   // within 0.05 dB of the session: the next tick leaves it alone
        m->updateMaster (2700.0);
        test::check (std::abs (m->masterFader.getValue() - 11.97) < 1.0e-6, "a tick within 0.05 dB of the session does not set the fader again");
        m->masterFader.setValue (3.0, juce::sendNotificationSync);
        test::check (m->masterFader.getTooltip() == "Master gain +3.0 dB (double-click for 0 dB)", "a change of the fader updates its tooltip");

        // CLIP latches on a sample at full scale and OPEN clears it, as NEW does
        m->session.masterPeakL = 1.0f;
        m->updateMaster (2800.0);
        test::check (m->masterClipLatched(), "a sample at full scale latches CLIP");
        m->openProject (project);
        test::check (! m->masterClipLatched(), "OPEN of a project clears the CLIP latch");
    }
}

void section74()
{
    // [74] OPEN of a project with a newer autosave offers it; "no" opens the project and keeps the autosave until a save.
    std::printf ("[74] OPEN offers the project's newer autosave: yes opens it with changes, no opens the project and keeps the autosave through NEW, another OPEN and Quit, until a save; an older one, an untitled one and discarded work are not offered\n");
    {
        const auto folder = tempFolder().getChildFile ("autosave-open");
        folder.deleteRecursively();
        folder.createDirectory();
        const auto settings = folder.getChildFile ("settings.xml");
        const auto song = folder.getChildFile ("song.olympus"), other = folder.getChildFile ("other.olympus");
        const auto autosave = folder.getChildFile ("song.olympus.autosave"), untitled = folder.getChildFile ("autosave-untitled.olympus");
        juce::StringArray asked;
        const auto window = [&]
        {
            auto made = makeWindow (true, settings);
            made->askRecover = [&asked] (const juce::String& m) { asked.add (m); return gRecoverAnswer; };
            return made;
        };
        const auto old = [] (const juce::File& f, int seconds) { f.setLastModificationTime (juce::Time::getCurrentTime() - juce::RelativeTime::seconds (seconds)); };
        {
            auto w = window();
            w->addTracks ({ makeWav ("ao.wav").getFullPathName() });
            test::check (w->saveTo (other) && w->saveTo (song), "(two projects)");
            w->editor.setGrid (Grid::Half);
            test::check (w->autosaveNow() && autosave.existsAsFile(), "(a crash leaves song's autosave)");
        }
        old (song, 60);
        gRecoverAnswer = false;
        auto w = window();
        w->openProjectRequested (song);
        test::check (asked.size() == 1 && asked[0].contains ("song.olympus") && w->session.projectFile == song && ! w->session.dirty && w->session.grid != Grid::Half && autosave.existsAsFile(),
                     "OPEN asks; no opens the project as it was saved and keeps the autosave");
        w->openProjectRequested (other);
        test::check (asked.size() == 1 && w->session.projectFile == other && autosave.existsAsFile(), "opening another project asks nothing and leaves it");
        w->openProjectRequested (song);
        test::check (asked.size() == 2 && autosave.existsAsFile(), "the next OPEN offers it again");
        w->newProject();
        test::check (autosave.existsAsFile(), "NEW leaves it");
        w->openProjectRequested (song);
        w->dropAutosave();
        test::check (asked.size() == 3 && autosave.existsAsFile(), "Quit leaves it");
        test::check (w->saveTo (folder.getChildFile ("copy.olympus")) && autosave.existsAsFile(), "a Save As under another name leaves it");
        gRecoverAnswer = true;
        w->openProjectRequested (song);
        test::check (asked.size() == 4 && w->session.dirty && w->session.projectFile == song && w->session.grid == Grid::Half, "yes opens the autosave with changes, as the project's");
        gAnswer = true;
        w->openProjectRequested (song);
        test::check (asked.size() == 4 && ! autosave.existsAsFile() && ! w->session.dirty && w->session.grid != Grid::Half, "Don't save on the recovered work, then OPEN of the same project: what was discarded is not offered again");

        gRecoverAnswer = false;
        w->editor.setGrid (Grid::Half);
        w->autosaveNow();
        w->newProject();
        test::check (! autosave.existsAsFile(), "a session's own autosave still goes with NEW");
        song.copyFileTo (autosave);
        old (song, 60);
        old (autosave, 120);
        untitled.replaceWithData ("x", 1);
        w->openProjectRequested (song);
        test::check (asked.size() == 4 && autosave.existsAsFile(), "an older autosave, and an untitled session's, are not offered by OPEN");
        untitled.deleteFile();
        w->openProjectRequested (other);
        song.copyFileTo (autosave);
        old (autosave, 0);
        w->openProjectRequested (song);
        test::check (asked.size() == 5 && w->saveProject() && ! autosave.existsAsFile(), "a save of the project deletes the autosave that was declined");

        // "Open it", but the file cannot be read: told, and the file is not thrown away
        w->openProjectRequested (other);
        autosave.replaceWithText ("<OLYMPUS half of a file");
        old (song, 60);
        gRecoverAnswer = true;
        gErrors.clear();
        w->openProjectRequested (song);
        const bool told = asked.size() == 6 && gErrors.size() == 1 && w->session.projectFile == song;
        w->newProject();
        test::check (told && autosave.existsAsFile(), test::fmt ("an autosave that cannot be read is told and kept (asked %d, errors %d, same project %d, file %d)", asked.size(), (int) gErrors.size(), told ? 1 : 0, autosave.existsAsFile() ? 1 : 0));
        autosave.deleteFile();
        gRecoverAnswer = false;
    }
}

void section75()
{
    // [75] LIB clears the recent projects, for the server too.
    std::printf ("[75] LIB: Clear the recent projects empties the list in the shared settings file, so the server's list_recent is empty too; the template folder stays\n");
    {
        const auto folder = tempFolder().getChildFile ("recent-clear");
        folder.createDirectory();
        const auto settings = folder.getChildFile ("settings.xml");
        auto w = makeWindow (true, settings);
        const auto clearItem = [&w]
        {
            const auto menu = w->buildLibraryMenu();
            juce::PopupMenu::MenuItemIterator it (menu);
            while (it.next())
                if (it.getItem().text == "Clear the recent projects") return it.getItem().isEnabled ? 1 : 0;
            return -1;
        };
        test::check (clearItem() == 0, "with no recent project the item is there, disabled");
        w->session.addMidiTrack ("Keys");
        w->saveTo (folder.getChildFile ("one.olympus"));
        w->settings.saveShared (settings, [&folder] (Settings& s) { s.templateFolder = folder.getFullPathName(); });
        olympus::Session s;
        olympus::McpServer server (s);
        server.setSettingsFile (settings);
        const auto count = [&server]
        {
            const auto r = server.handle (juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":\"list_recent\",\"arguments\":{}}}"));
            return (int) juce::JSON::parse (r["result"]["content"][0]["text"].toString())["count"];
        };
        test::check (clearItem() == 1 && count() == 1, "one project, in the window and in the server");
        w->clearRecentProjects();
        test::check (clearItem() == 0 && count() == 0 && Settings::load (settings).recentProjects.isEmpty() && Settings::load (settings).templateFolder == folder.getFullPathName(), "cleared in both, and the template folder stays");
        w->saveTo (folder.getChildFile ("two.olympus"));
        test::check (count() == 1, "the next save starts a new list");
    }
}

void section76()
{
    // [76] The tempo field, the time signature box and the marker menu during a render.
    std::printf ("[76] During a render the tempo field, the time signature box and the marker menu refuse with a message and show what the project has; a field that only loses the focus says nothing\n");
    {
        auto w = makeCleanWindow();
        auto& view = w->arrange;
        w->addTracks ({ makeWav ("busy.wav").getFullPathName() });
        w->editor.addMarker ("Verse", 0);
        w->refreshNow();
        const int depth = w->editor.undoDepthForTest(), signature = w->signatureBox.getSelectedItemIndex();
        const auto refused = [&] { const bool one = gErrors.size() == 1 && gErrors[0].contains ("render is running"); gErrors.clear(); return one; };
        view.openMarkerActionForTest (0, 1);
        gErrors.clear();
        w->session.renderBusy = true;
        view.finishOpenDialogForTest (true, "Late");
        test::check (refused(), "a marker's name typed before the render began");
        w->bpmField.setText ("90", juce::dontSendNotification);
        w->bpmField.onReturnKey();
        test::check (gErrors.size() == 1 && refused() && w->bpmField.getText() == "120", "the tempo field, which goes back to 120");
        w->bpmField.onFocusLost();
        test::check (gErrors.empty(), "leaving the field with nothing typed is no refusal");
        w->signatureBox.setSelectedItemIndex (signature == 1 ? 2 : 1, juce::sendNotificationSync);
        test::check (refused() && w->signatureBox.getSelectedItemIndex() == signature, "the time signature box, which goes back");
        const int gridWas = w->gridBox.getSelectedItemIndex();
        w->gridBox.setSelectedItemIndex (gridWas == 1 ? 2 : 1, juce::sendNotificationSync);
        test::check (refused() && w->gridBox.getSelectedItemIndex() == gridWas, "the grid box, which goes back");
        const bool snapWas = w->session.snapOn;
        w->snapButton.onClick();
        test::check (refused() && w->session.snapOn == snapWas, "the Snap button");
        const int markerY = ArrangeView::kRulerHeight + ArrangeView::kLoopHeight + ArrangeView::kPunchHeight + ArrangeView::kMarkerHeight / 2;
        view.mouseDown (mouseAtComp (view, { ArrangeView::kHeaderWidth + 5, markerY }, juce::ModifierKeys::rightButtonModifier));
        test::check (refused() && ! w->isDialogOpen(), "the marker's menu, which does not open");
        view.openMarkerActionForTest (0, 1);
        test::check (refused() && ! view.hasOpenDialog(), "its Rename");
        view.openMarkerActionForTest (0, 2);
        test::check (refused(), "and its Delete");
        w->session.renderBusy = false;
        test::check (w->session.markers.size() == 1 && w->session.markers[0].name == "Verse" && w->session.tempo.points[0].bpm == 120.0 && w->editor.undoDepthForTest() == depth, "nothing changed");
        w->bpmField.setText ("90", juce::dontSendNotification);
        w->bpmField.onReturnKey();
        view.openMarkerActionForTest (0, 2);
        test::check (gErrors.empty() && w->session.tempo.points[0].bpm == 90.0 && w->session.markers.empty(), "after it they work");
    }
}

void section78()
{
    // [78] A snapshot whose file stays, and more snapshots than the menu has places.
    std::printf ("[78] A snapshot whose file cannot be deleted stays in the LIB menu, with an error; more than 20 on disk are counted there\n");
    {
        auto w = makeCleanWindow();
        const auto folder = tempFolder().getChildFile ("many-snapshots");
        folder.createDirectory();
        w->saveTo (folder.getChildFile ("song.olympus"));
        w->saveSnapshotNamed ("Stuck");
        const auto dir = folder.getChildFile ("song.snapshots");
        gErrors.clear();
        dir.setReadOnly (true);
        if (dir.getChildFile ("probe").create().failed())   // root writes all the same
            test::check (! w->deleteSnapshotNamed ("Stuck") && gErrors.size() == 1 && gErrors[0].contains ("Cannot delete") && w->snapshotList().size() == 1, "the file cannot be deleted: an error, and the snapshot stays");
        dir.setReadOnly (false);
        gErrors.clear();
        test::check (w->deleteSnapshotNamed ("Stuck") && gErrors.empty() && w->snapshotList().size() == 0, "with the folder writable it goes");
        for (int i = 0; i < snapshots::kMaxSnapshots; ++i)
            w->saveSnapshotNamed ("S" + juce::String (i));
        const auto file = dir.getChildFile ("s0.snapshot.xml");
        for (int i = 0; i < 3; ++i)
            if (auto xml = juce::parseXML (file))
            {
                xml->setAttribute ("snapshotName", "More" + juce::String (i));
                xml->writeTo (dir.getChildFile ("more" + juce::String (i) + ".snapshot.xml"));
            }
        int said = 0;
        const auto menu = w->buildLibraryMenu();
        for (juce::PopupMenu::MenuItemIterator it (menu, true); it.next();)
            said += it.getItem().text.startsWith ("3 more on disk") && ! it.getItem().isEnabled ? 1 : 0;
        test::check (said == 2, test::fmt ("both snapshot menus say that 3 more are on disk (%d)", said));
    }
}

void section77()
{
    // [77] The arrangement's edits during a render, with the lock held as a render holds it: one that waited for it would stand still until the watchdog lets it go.
    std::printf ("[77] During a render the arrangement's keys, menus, drags and track controls refuse with a message and never wait for the lock; seeking, selecting and scrolling work\n");
    {
        auto w = makeCleanWindow();
        auto& view = w->arrange;
        w->setSize (1280, 800);
        w->addTracks ({ makeWav ("held.wav").getFullPathName() });
        juce::String err;
        const int keys = w->editor.addMidiTrack ("Keys");
        w->editor.addMidiClip (keys, 0, 96000, "Midi", err);
        w->editor.addMarker ("Verse", 48000);
        w->editor.setTrackShowAutomation (0, true, err);
        w->refreshNow();
        view.clearSelection();
        view.selected = { 0, 0, false };
        view.copySelected();
        const int depth = w->editor.undoDepthForTest();
        gErrors.clear();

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

        const auto refuses = [&] (const char* what, const std::function<void()>& act)
        {
            gErrors.clear();
            act();
            test::check (! late && gErrors.size() == 1 && gErrors[0].contains ("render is running"), std::string (what) + test::fmt (" (%d messages)", (int) gErrors.size()));
        };
        const auto passes = [&] (const char* what, const std::function<bool()>& act)
        {
            gErrors.clear();
            const bool ok = act();
            test::check (! late && ok && gErrors.empty(), what);
        };
        const auto drag = [&] (juce::Point<int> from, juce::Point<int> to)
        {
            view.mouseDown (mouseAtComp (view, from));
            view.mouseDrag (mouseAtComp (view, to));
            view.mouseDrag (mouseAtComp (view, to.translated (10, 0)));
            view.mouseUp (mouseAtComp (view, to));
        };
        view.clearSelection();
        view.selected = { 0, 0, false };
        refuses ("M", [&] { w->keyPressed (juce::KeyPress ('m')); });
        refuses ("S", [&] { w->keyPressed (juce::KeyPress ('s')); });
        refuses ("Delete", [&] { view.deleteSelected(); });
        refuses ("Duplicate", [&] { view.duplicateSelected(); });
        refuses ("Copy", [&] { view.copySelected(); });
        refuses ("Cut", [&] { view.cutSelected(); });
        refuses ("Paste", [&] { view.pasteAtPlayhead(); });
        view.selectedMidi = { keys, 0 };
        view.selected = {};
        refuses ("S on a MIDI clip", [&] { view.splitAtPlayhead(); });
        refuses ("Duplicate of a MIDI clip", [&] { view.duplicateSelected(); });
        view.selectedMidi = {};
        view.selected = { 0, 0, false };
        refuses ("a nudge", [&] { view.keyPressed (juce::KeyPress (juce::KeyPress::rightKey)); });
        for (const int action : { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 14, 15, 16 })
            refuses (("the clip menu's item " + std::to_string (action)).c_str(), [&] { view.clipMenuAction ({ 0, 0, false }, action); });
        for (const int action : { 2, 3, 5, 7, 8, 9, 10, 11 })
            refuses (("the MIDI clip menu's item " + std::to_string (action)).c_str(), [&] { view.openMidiClipActionForTest ({ keys, 0 }, action); });
        for (const int action : { 1, 2, 3, 4 })
            refuses (("the lane menu's item " + std::to_string (action)).c_str(), [&] { view.laneMenuAction (0, 0, action); });
        refuses ("Polarity in the track's menu", [&] { view.trackMenuAction (0, ArrangeView::menuPolarity); });
        refuses ("removing a track", [&] { w->removeTrack (0); });
        refuses ("moving a track", [&] { w->moveTrack (0, 1); });
        refuses ("the input menu", [&] { w->showInputMenu (0); });

        const int x = ArrangeView::kHeaderWidth, loopY = ArrangeView::kRulerHeight + 5, markerY = ArrangeView::kRulerHeight + ArrangeView::kLoopHeight + ArrangeView::kPunchHeight + ArrangeView::kMarkerHeight / 2;
        const auto clip = view.clipBounds ({ 0, 0, false }).getCentre(), midi = view.midiClipBounds ({ keys, 0 }).getCentre();
        refuses ("a drag of the loop says it once", [&] { drag ({ x + 20, loopY }, { x + 120, loopY }); });
        refuses ("a drag of the punch", [&] { drag ({ x + 20, ArrangeView::kRulerHeight + ArrangeView::kLoopHeight + 3 }, { x + 120, ArrangeView::kRulerHeight + ArrangeView::kLoopHeight + 3 }); });
        refuses ("a drag of a marker", [&] { drag ({ x + 80 + 3, markerY }, { x + 160, markerY }); });
        refuses ("a drag of a clip", [&] { drag (clip, clip.translated (40, 0)); });
        refuses ("a drag of a MIDI clip", [&] { drag (midi, midi.translated (40, 0)); });
        refuses ("a click in the automation lane", [&] { const auto r = view.autoLaneBounds (0).getCentre(); drag (r, r); });
        refuses ("the LOOP label", [&] { drag ({ 10, loopY }, { 10, loopY }); });
        passes ("a click on a clip selects it", [&] { view.mouseDown (mouseAtComp (view, midi)); view.mouseUp (mouseAtComp (view, midi)); return view.selectedMidi.track == keys && ! view.selected.valid(); });
        passes ("the ruler seeks", [&] { drag ({ x + 40, 5 }, { x + 60, 5 }); return view.playhead > 0.0; });
        passes ("Alt-click in an empty lane seeks to the grid", [&] { const auto at = view.playhead; view.mouseDown (mouseAtComp (view, midi.withX (x + 700), juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier)); return view.playhead > at; });

        juce::Slider* fader = nullptr;
        int switches = 0;
        for (auto* child : view.trackHeaderForTest (0)->getChildren())
        {
            if (auto* f = dynamic_cast<juce::Slider*> (child); f != nullptr && f->getSliderStyle() == juce::Slider::LinearHorizontal) fader = f;
            auto* b = dynamic_cast<juce::Button*> (child);
            if (b == nullptr || ! b->isVisible()) continue;
            const bool was = b->getToggleState();
            ++switches;
            refuses (("the header's " + b->getButtonText().toStdString()).c_str(), [&] { if (b->getClickingTogglesState()) b->setToggleState (! was, juce::dontSendNotification); b->onClick(); });
            test::check (b->getToggleState() == was, "(it shows what the track has)");
        }
        test::check (switches >= 9 && fader != nullptr, test::fmt ("(%d switches)", switches));
        refuses ("the header's fader, which goes back", [&]
        {
            auto& f = *fader;
            f.onDragStart();
            f.setValue (-20.0, juce::sendNotificationSync);
            f.setValue (-30.0, juce::sendNotificationSync);
            f.onDragEnd();
        });
        test::check (std::abs (fader->getValue()) < 0.01, "(it shows 0 dB)");
        fader->onDragStart();
        release = true;
        holder.join();
        fader->setValue (-20.0, juce::sendNotificationSync);
        fader->onDragEnd();
        test::check (std::abs (fader->getValue()) < 0.01 && std::abs (w->session.tracks[0]->gainDb) < 0.01f, "a press that was refused stays refused when the render ends before the release");
        test::check (w->editor.undoDepthForTest() == depth && w->session.markers.size() == 1 && w->session.tracks.size() == 2 && w->session.tracks[0]->clips.size() == 1 && w->session.tracks[(size_t) keys]->midiClips.size() == 1, "nothing changed");
        passes ("after it an edit works", [&] { view.addMarkerAtPlayhead(); return w->session.markers.size() == 2; });
    }
}
