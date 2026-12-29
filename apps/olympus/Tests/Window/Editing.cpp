// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The clipboard, navigation, sizes, the export button and selections.

#include "../WindowSupport.h"

void section34()
{
    std::printf ("[34] Clipboard and navigation keys: Cmd+C, Cmd+X and Cmd+V on the selected clip (the paste at the playhead, the new clip selected, one undo step); Home, End, comma and full stop move the playhead (no marker, one marker, three markers); removing a track clears the clipboard; a paste during a take is refused\n");
    {
        auto w = makeWindow();
        w->addTracks ({ makeWav ("clip34.wav", 48000).getFullPathName() });
        w->refreshNow();
        auto& arrange = w->arrange;
        const auto clipsOn0 = [&w] { return (int) w->session.tracks[0]->clips.size(); };

        arrange.selected = {};
        w->keyPressed (juce::KeyPress ('c', cmd(), 'c'));
        test::check (! w->editor.hasClipboard(), "Cmd+C with no clip selected copies nothing");
        arrange.selected = { 0, 0 };
        w->keyPressed (juce::KeyPress ('c', cmd(), 'c'));
        test::check (w->editor.hasClipboard() && clipsOn0() == 1, "Cmd+C copies the selected clip and leaves it in place");

        w->seek (12000);
        arrange.selected = { 0, 0 };
        w->keyPressed (juce::KeyPress ('v', cmd(), 'v'));
        test::check (clipsOn0() == 2 && w->session.tracks[0]->clips.back().start == 12000, "Cmd+V pastes at the playhead on the selected clip's track");
        test::check (arrange.selected.track == 0 && arrange.selected.clip == 1, "and the new clip is selected");
        w->keyPressed (juce::KeyPress ('z', cmd(), 'z'));
        test::check (clipsOn0() == 1, "one Cmd+Z takes the paste back");

        arrange.selected = { 0, 0 };
        w->keyPressed (juce::KeyPress ('x', cmd(), 'x'));
        test::check (clipsOn0() == 0 && ! arrange.selected.valid(), "Cmd+X cuts the selected clip and clears the selection");
        w->keyPressed (juce::KeyPress ('z', cmd(), 'z'));
        test::check (clipsOn0() == 1, "one Cmd+Z brings the cut clip back");

        // nothing selected: the paste goes to the clipboard's track, at the playhead
        arrange.selected = {};
        w->seek (24000);
        w->keyPressed (juce::KeyPress ('v', cmd(), 'v'));
        test::check (clipsOn0() == 2 && w->session.tracks[0]->clips.back().start == 24000 && arrange.selected.clip == 1,
                     "with no clip selected, Cmd+V pastes on the clipboard's track");
        w->keyPressed (juce::KeyPress ('z', cmd(), 'z'));

        // an empty clipboard: a paste changes nothing
        w->editor.clearClipboard();
        const auto label = w->editor.undoLabel();
        w->keyPressed (juce::KeyPress ('v', cmd(), 'v'));
        test::check (clipsOn0() == 1 && w->editor.undoLabel() == label, "Cmd+V with an empty clipboard changes nothing");

        // Home, End, comma and full stop: the markers before and after the playhead (none, one, three)
        auto nav = makeWindow();
        nav->addTracks ({ makeWav ("nav34.wav", 48000).getFullPathName() });
        nav->refreshNow();
        const auto pos = [&nav] { return nav->position(); };
        nav->seek (12000);
        nav->keyPressed (juce::KeyPress (juce::KeyPress::endKey));
        test::check (pos() == nav->session.length() && pos() == 48000, "End goes to the end of the audio");
        nav->keyPressed (juce::KeyPress (juce::KeyPress::homeKey));
        test::check (pos() == 0, "Home goes to 0");
        nav->seek (12000);
        nav->keyPressed (juce::KeyPress (','));
        nav->keyPressed (juce::KeyPress ('.'));
        test::check (pos() == 12000, "with no marker, comma and full stop do nothing");
        nav->editor.addMarker ("A", 4000);
        nav->seek (0);
        nav->keyPressed (juce::KeyPress ('.'));
        test::check (pos() == 4000, "with one marker, full stop goes to it from before it");
        nav->keyPressed (juce::KeyPress (','));
        test::check (pos() == 4000, "and comma does nothing with the playhead on the first marker");
        nav->editor.addMarker ("B", 20000);
        nav->editor.addMarker ("C", 36000);
        nav->seek (12000);
        nav->keyPressed (juce::KeyPress ('.'));
        test::check (pos() == 20000, "with three markers, full stop goes to the next one");
        nav->keyPressed (juce::KeyPress (','));
        test::check (pos() == 4000, "and comma to the previous one");
        nav->seek (36000);
        nav->keyPressed (juce::KeyPress ('.'));
        test::check (pos() == 36000, "at the last marker, full stop does nothing");

        // The tempo field's guard (keys typed there never jump or copy) is not checked here: a headless window has no peer, so the
        // field cannot take the keyboard focus. keyPressed reads it with hasKeyboardFocus (true), as the R key does.

        // a removed track would leave the clipboard pointing at the track that moved into its place: removing a track clears it
        {
            auto two = makeWindow();
            two->addTracks ({ makeWav ("rm34a.wav", 48000).getFullPathName(), makeWav ("rm34b.wav", 48000).getFullPathName() });
            two->refreshNow();
            juce::String err;
            test::check (two->session.tracks.size() == 2 && two->editor.copyClip ({ 1, 0 }, err), "two tracks, a clip of the second is copied");
            two->removeTrack (0);
            test::check (! two->editor.hasClipboard(), "removing a track clears the clipboard");
            two->arrange.selected = {};
            const auto before = two->session.tracks[0]->clips.size();
            gErrors.clear();
            two->keyPressed (juce::KeyPress ('v', cmd(), 'v'));
            test::check (two->session.tracks[0]->clips.size() == before, "and a paste with nothing selected adds nothing to the track that took its place");
            gErrors.clear();
        }

        // a paste while a take runs is refused with the reason, and the take is placed as usual when it stops
        auto rec = makeWindow();
        rec->addTracks ({ makeWav ("rec34.wav", 48000).getFullPathName() });
        juce::String recError;
        rec->setDeviceForTest (fakeDevice());
        test::check (rec->session.setTrackArm (0, true, recError) && rec->session.setTrackInput (0, 0, -1, recError), "a track is armed for a take");
        test::check (rec->editor.copyClip ({ 0, 0 }, recError), "a clip is copied before the take");
        rec->arrange.selected = { 0, 0 };
        juce::int64 fed = 0;
        gErrors.clear();
        test::check (rec->startRecording(), "REC starts a take");
        feedDevice (*rec, fed, 48000.0, 4800);
        const auto clipsBefore = rec->session.tracks[0]->clips.size();
        rec->keyPressed (juce::KeyPress ('v', cmd(), 'v'));
        test::check (rec->session.tracks[0]->clips.size() == clipsBefore && gErrors.size() == 1 && gErrors[0].contains ("Stop the recording before you paste."),
                     "a paste during a take is refused, and says so");
        rec->stopRecording();
    }
}

void section35()
{
    std::printf ("[35] UI, lifecycle, threading and advice safeguards (R2.1, R2.3, R2.4, R2.5, R2.6, R3.9, R3.10, R3.11)\n");
    {
        // R2.1: IMPORT AUDIO opens the chooser (dialogOpen = true while open, blocking concurrent askToDiscard), and finishing/cancelling resets it
        {
            auto w = makeWindow();
            std::function<void (const juce::StringArray&)> pendingImport;
            w->chooseImportFiles = [&] (const juce::File&, std::function<void (const juce::StringArray&)> done)
            {
                pendingImport = std::move (done);
            };
            w->seek (12000);
            press (w->importButton);
            test::check (w->isDialogOpen() && (bool) pendingImport, "IMPORT AUDIO opens the chooser and sets dialogOpen true");
            bool discardedWhileOpen = false;
            w->askToDiscard ("Start a new project and lose them?", [&] { discardedWhileOpen = true; });
            test::check (! discardedWhileOpen, "askToDiscard is refused while the import chooser is open");
            const auto importedFile = makeWav ("r21.wav", 24000);
            pendingImport ({ importedFile.getFullPathName() });
            pendingImport = nullptr;
            test::check (! w->isDialogOpen() && w->session.tracks.size() == 1 && w->session.tracks[0]->clips.size() == 1
                             && w->session.tracks[0]->clips[0].start == 12000,
                         "completing the import chooser resets dialogOpen and imports at the playhead");
            // cancelling the import chooser also resets dialogOpen and leaves askToDiscard working
            press (w->importButton);
            test::check (w->isDialogOpen() && (bool) pendingImport, "IMPORT AUDIO opens a second time");
            pendingImport ({});
            pendingImport = nullptr;
            test::check (! w->isDialogOpen(), "cancelling the import chooser resets dialogOpen to false");
            gAnswer = true;
            bool proceededAfterClose = false;
            w->askToDiscard ("Start a new project and lose them?", [&] { proceededAfterClose = true; });
            test::check (proceededAfterClose, "askToDiscard works normally after the import chooser closes");
        }

        // R2.3: audioDeviceAboutToStart called from a background thread while a take is recording marshals to the message thread
        {
            auto w = makeWindow();
            w->addTracks ({ makeWav ("r23.wav", 24000).getFullPathName() });
            juce::String err;
            w->setDeviceForTest (fakeDevice (48000.0, 100, 50));
            test::check (w->session.setTrackArm (0, true, err) && w->session.setTrackInput (0, 0, -1, err), "track 0 is armed for R2.3");
            gErrors.clear();
            test::check (w->startRecording(), "recording starts at 48 kHz");
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 4800);

            std::atomic<bool> stillRecordingOnWorker { false }, rateUnchangedOnWorker { false };
            std::thread worker ([&]
            {
                DummyAudioDevice dev (44100.0, 512);
                w->io.audioDeviceAboutToStart (&dev);
                stillRecordingOnWorker = w->isRecording();
                rateUnchangedOnWorker = (w->deviceRate == 48000.0 && w->session.sampleRate == 48000.0);
            });
            worker.join();
            test::check (stillRecordingOnWorker && rateUnchangedOnWorker,
                         "background audioDeviceAboutToStart defers stopping the take and adopting the new rate to the message thread");
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            test::check (! w->isRecording() && w->deviceRate == 44100.0 && w->session.sampleRate == 44100.0
                             && w->session.tracks[0]->clips.size() == 2 && ! gErrors.empty() && gErrors.back().contains ("changed while recording"),
                         "once the message loop runs, the take is stopped and placed and the new 44.1 kHz rate is adopted");
        }

        // R2.4: startRecording prepares the session and sets takeFrom / takeLatency / syncTransport before the recorder opens, and isPlaying() is true immediately
        {
            struct PrepareSpyPlugin : test::GainPlugin
            {
                std::function<void()> onPrepare;
                explicit PrepareSpyPlugin (std::function<void()> cb) : test::GainPlugin ("Test Spy", 32), onPrepare (std::move (cb)) {}
                void prepareToPlay (double rate, int block) override
                {
                    test::GainPlugin::prepareToPlay (rate, block);
                    if (onPrepare) onPrepare();
                }
            };

            auto w = makeWindow();
            bool recorderWasActiveDuringPrepare = true;
            int prepareCount = 0;
            w->session.catalog.addInternal (test::GainPlugin::description ("Test Spy"), [&] (double, int)
            {
                return std::make_unique<PrepareSpyPlugin> ([&]
                {
                    ++prepareCount;
                    recorderWasActiveDuringPrepare = w->isRecording();
                });
            });
            w->addTracks ({ makeWav ("r24.wav", 24000).getFullPathName() });
            juce::String err;
            test::check (w->session.setChain (0, { "Test Spy" }, err), "Test Spy added to track 0");
            w->setDeviceForTest (fakeDevice (48000.0, 100, 50));
            test::check (w->session.setTrackArm (0, true, err) && w->session.setTrackInput (0, 0, -1, err), "track 0 armed for R2.4");
            w->seek (4800);
            prepareCount = 0;
            recorderWasActiveDuringPrepare = true;
            test::check (w->startRecording() && w->isRecording() && w->isPlaying(), "startRecording starts both recording and playback");
            test::check (prepareCount > 0 && ! recorderWasActiveDuringPrepare,
                         "session.prepare(false) ran before beginRecording opened the recorder");
            juce::int64 fed = 0;
            feedDevice (*w, fed, 48000.0, 2400);
            w->stopRecording();
            // takeLatency = 100 + 50 + 32 + monitorLatency = 182 + session.monitorLatency() samples
            const juce::int64 expectedStart = 4800 - (182 + w->session.monitorLatency());
            test::check (w->session.tracks[0]->clips.size() == 2 && w->session.tracks[0]->clips[1].start == expectedStart,
                         test::fmt ("takeLatency was computed before recording began and placed the take at %d (expected %d)",
                                    (int) (w->session.tracks[0]->clips.size() == 2 ? w->session.tracks[0]->clips[1].start : -1), (int) expectedStart));
        }

        // R2.5: ArrangeView::askText sets dialogOpen, validates clip/marker identity on confirm, and cleans up safely on destruction
        {
            auto w = makeWindow();
            w->addTracks ({ makeWav ("r25a.wav", 24000).getFullPathName(), makeWav ("r25b.wav", 24000).getFullPathName() });
            w->refreshNow();

            // 1) Clip gain dialog sets dialogOpen, refuses NEW/OPEN/Quit while open, and applies when clip is unchanged
            w->arrange.openClipActionForTest ({ 0, 0 }, 6);
            test::check (w->isDialogOpen() && w->arrange.hasOpenDialog() && w->refuseWhileBusy(),
                         "opening Clip gain sets dialogOpen true and refuseWhileBusy returns true");
            w->arrange.finishOpenDialogForTest (true, "-6.0");
            test::check (! w->isDialogOpen() && ! w->arrange.hasOpenDialog() && std::abs (w->session.tracks[0]->clips[0].gainDb + 6.0f) < 0.01f,
                         "confirming Clip gain resets dialogOpen and updates the clip's gain");

            // 2) Stale clip: deleting/replacing the target clip while Rename clip is open ignores the callback instead of mutating the replacement clip
            w->arrange.openClipActionForTest ({ 0, 0 }, 7);
            test::check (w->isDialogOpen(), "Rename clip sets dialogOpen true");
            juce::String err;
            test::check (w->editor.deleteClip (0, 0, err) && w->editor.moveClipToTrack (1, 0, 0, 1200, err).valid(),
                         "clip 0 on track 0 is deleted and replaced by another clip while Rename clip is open");
            const auto replacementName = w->session.tracks[0]->clips[0].name;
            w->arrange.finishOpenDialogForTest (true, "Wrongly Renamed");
            test::check (! w->isDialogOpen() && w->session.tracks[0]->clips[0].name == replacementName,
                         "confirming Rename clip after the target clip was replaced does not rename the replacement clip");

            // 3) Stale marker: deleting a marker while Rename marker is open does not rename the marker that shifted into its index
            w->editor.addMarker ("Verse", 1000);
            w->editor.addMarker ("Chorus", 8000);
            w->arrange.openMarkerActionForTest (0, 1);
            test::check (w->isDialogOpen(), "Rename marker sets dialogOpen true");
            test::check (w->editor.removeMarker (0, err), "marker 0 is removed while Rename marker is open");
            w->arrange.finishOpenDialogForTest (true, "Stale Marker Name");
            test::check (! w->isDialogOpen() && w->session.markers.size() == 1 && w->session.markers[0].name == "Chorus",
                         "confirming Rename marker after marker 0 was removed leaves the shifted marker untouched");

            // 4) Destroying an ArrangeView while askText is open resets dialogOpen and does not use-after-free
            bool sharedDialogOpen = false;
            {
                ArrangeView tempArrange (w->session, w->editor);
                tempArrange.dialogOpen = &sharedDialogOpen;
                tempArrange.headlessDialogs = true;
                tempArrange.openMarkerActionForTest (0, 1);
                test::check (sharedDialogOpen && tempArrange.hasOpenDialog(), "tempArrange opened askText and set sharedDialogOpen");
            }
            test::check (! sharedDialogOpen, "destroying ArrangeView while askText is open resets dialogOpen cleanly");
        }

        // R2.6: adviceFor and w->notes() do not block or race on track/plugin state while a render holds session.lock and mutates plugins
        {
            auto w = makeWindow();
            w->addTracks ({ makeWav ("r26.wav", 24000).getFullPathName() });
            juce::String err;
            test::check (w->session.addPlugin (0, "Test Delay", -1, err), "Test Delay added to track 0");
            const auto cachedNotes = w->notes();
            test::check (! cachedNotes.empty(), "notes() populates notesCache when unlocked");

            std::atomic<bool> held { false }, stopWorker { false };
            std::thread worker ([&]
            {
                w->session.renderBusy = true;
                const juce::ScopedLock sl (w->session.lock);
                held = true;
                auto* gain = dynamic_cast<test::GainPlugin*> (w->session.tracks[0]->chain[0]->instance.get());
                int step = 0;
                while (! stopWorker)
                {
                    if (gain != nullptr) gain->changeLatency ((++step % 4) * 32);
                    std::this_thread::sleep_for (std::chrono::milliseconds (1));
                }
                w->session.renderBusy = false;
            });
            while (! held)
                std::this_thread::sleep_for (std::chrono::milliseconds (1));

            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            const auto duringRenderNotes = w->notes();
            const auto directAdvice = adviceFor (w->session);
            const auto snap = w->createComponentSnapshot (w->getLocalBounds());
            const double elapsedMs = juce::Time::getMillisecondCounterHiRes() - t0;
            stopWorker = true;
            worker.join();
            test::check (snap.isValid() && ! duringRenderNotes.empty() && ! directAdvice.empty() && elapsedMs < 500.0,
                         test::fmt ("notes(), adviceFor() and paint return immediately during render without racing: %d ms", (int) elapsedMs));
        }

        // R3.9: openProjectRequested refuses while busy and asks to discard unsaved changes before opening another project
        {
            const auto folder = tempFolder().getChildFile ("r39");
            folder.deleteRecursively();
            folder.createDirectory();
            const auto settings = folder.getChildFile ("settings.xml");
            const auto projA = folder.getChildFile ("a.olympus"), projB = folder.getChildFile ("b.olympus");
            {
                auto setup = makeWindow (true, settings);
                setup->addTracks ({ makeWav ("r39b.wav", 12000).getFullPathName() });
                test::check (setup->saveTo (projB), "project B saved for R3.9");
            }
            auto w = makeWindow (true, settings);
            w->addTracks ({ makeWav ("r39a.wav", 24000).getFullPathName() });
            test::check (w->saveTo (projA), "project A saved for R3.9");
            w->editor.setGrid (Grid::Half);   // dirty project A
            test::check (w->autosaveNow() && w->autosaveFile().existsAsFile(), "project A has an autosave");

            // Refused while a render is running
            gErrors.clear();
            gAsked.clear();
            w->session.renderBusy = true;
            w->openProjectRequested (projB);
            w->session.renderBusy = false;
            test::check (w->session.projectFile == projA && gAsked.empty() && gErrors.size() == 1,
                         "openProjectRequested refuses while a render runs");

            // Refused when the user cancels the unsaved prompt
            gAsked.clear();
            gAnswer = false;
            w->openProjectRequested (projB);
            test::check (w->session.projectFile == projA && gAsked.size() == 1 && w->autosaveFile().existsAsFile(),
                         "openProjectRequested prompts when dirty and keeps the current project and autosave on Cancel");

            // Discards, opens project B, and deletes project A's autosave when the user chooses Discard
            const auto oldAutosave = w->autosaveFile();
            gAnswer = true;
            w->openProjectRequested (projB);
            test::check (w->session.projectFile == projB && ! w->session.dirty && ! oldAutosave.existsAsFile(),
                         "openProjectRequested opens the new project and removes the discarded project's autosave on Discard");
        }

        // R3.10: an open monitor plugin editor across saveTo, newProject, openProject, and recoverFrom does not mark a clean project dirty on the timer
        {
            const auto folder = tempFolder().getChildFile ("r310");
            folder.deleteRecursively();
            folder.createDirectory();
            const auto settings = folder.getChildFile ("settings.xml");
            const auto proj = folder.getChildFile ("clean.olympus");

            auto w = makeWindow (true, settings);
            test::check (w->addMonitorPlugin ("Test Gain"), "monitor plugin added for R3.10");
            w->openEditor (-1, 0);
            test::check (w->openEditors() == 1, "monitor plugin editor is open");

            w->addTracks ({ makeWav ("r310.wav", 24000).getFullPathName() });
            juce::String err;
            test::check (w->session.addPlugin (0, "Test Gain", -1, err), "track plugin added for R3.10");
            // let the timer hash the current track plugin state
            juce::MessageManager::getInstance()->runDispatchLoopUntil (600);
            test::check (w->saveTo (proj) && ! w->session.dirty, "project saved cleanly with monitor editor open");
            juce::MessageManager::getInstance()->runDispatchLoopUntil (600);
            test::check (! w->session.dirty, "timer ticks after saveTo do not mark the saved project dirty");

            w->newProject();
            test::check (! w->session.dirty && w->openEditors() == 1, "newProject is clean while monitor editor stays open");
            juce::MessageManager::getInstance()->runDispatchLoopUntil (600);
            test::check (! w->session.dirty, "timer ticks after newProject do not mark the new project dirty");

            w->openProject (proj);
            test::check (! w->session.dirty && w->openEditors() == 1, "openProject is clean while monitor editor stays open");
            juce::MessageManager::getInstance()->runDispatchLoopUntil (600);
            test::check (! w->session.dirty, "timer ticks after openProject do not mark the opened project dirty");

            // recovery resets lastEditorHash too (if then saved, timer ticks keep it clean)
            w->editor.setGrid (Grid::Half);
            test::check (w->autosaveNow(), "autosave written before recovery");
            w->autosaveFile().setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (30));   // newer than the project, whose own time is left alone
            gRecoverAnswer = true;
            test::check (w->offerRecovery() && w->session.dirty, "offerRecovery loads the autosave");
            gRecoverAnswer = false;
            test::check (w->saveTo (proj) && ! w->session.dirty, "saving after recovery clears dirty");
            juce::MessageManager::getInstance()->runDispatchLoopUntil (600);
            test::check (! w->session.dirty, "timer ticks after recoverFrom + saveTo keep the project clean");
        }

        // R3.11: out-of-bounds ArrangeView::selected does not crash nudgeSelected or splitAtPlayhead
        {
            auto w = makeWindow();
            w->addTracks ({ makeWav ("r311.wav", 48000).getFullPathName() });
            w->refreshNow();

            w->arrange.selected = { 99, 99 };
            w->arrange.keyPressed (juce::KeyPress (juce::KeyPress::rightKey));
            test::check (! w->arrange.selected.valid() && w->session.tracks[0]->clips[0].start == 0,
                         "nudgeSelected with out-of-bounds track clears selection without crashing");

            w->arrange.selected = { 0, 99 };
            w->arrange.keyPressed (juce::KeyPress (juce::KeyPress::downKey));
            test::check (! w->arrange.selected.valid() && w->session.tracks[0]->clips.size() == 1,
                         "nudgeSelected with out-of-bounds clip clears selection without crashing");

            w->seek (24000);
            w->arrange.playhead = 24000.0;
            w->arrange.selected = { 99, 99 };
            w->arrange.splitAtPlayhead();
            test::check (! w->arrange.selected.valid() && w->session.tracks[0]->clips.size() == 2,
                         "splitAtPlayhead with out-of-bounds selected clip safely falls back to splitting clips under the playhead");
        }
    }
}

void section36()
{
    std::printf ("[36] Startup plugin scan, empty cache persistence, and folder safety (R1.1, R1.3, R1.4)\n");
    {
        const auto folder = tempFolder().getChildFile ("r1-uicheck");
        folder.deleteRecursively();
        folder.createDirectory();

        // 1) When plugins.xml already exists with 0 plugins (<KNOWNPLUGINS/>), startup with opts.scanPlugins = true does NOT queue a scan
        {
            const auto dir1 = folder.getChildFile ("existing-empty");
            dir1.createDirectory();
            const auto settingsFile = dir1.getChildFile ("settings.xml");
            const auto cacheFile = Settings::pluginCacheFile (settingsFile);
            cacheFile.replaceWithText ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<KNOWNPLUGINS/>\n");

            MainComponent::Options options;
            options.audioDevice = false;
            options.scanPlugins = true;
            options.includeSystemPlugins = false;
            options.settingsFile = settingsFile;
            options.recordings = takesFolder();
            auto w = std::make_unique<MainComponent> (options);
            test::check (! w->isScanQueued() && ! w->isScanning(),
                         "startup with an existing 0-plugin plugins.xml does not queue an automatic scan");
        }

        // 2) When plugins.xml is missing, startup queues the suite-only scan, writes plugins.xml, skips third-party bundles,
        //    and the next launch with that plugins.xml present does not queue another scan
        {
            const auto dir2 = folder.getChildFile ("first-launch");
            dir2.createDirectory();
            const auto pluginDir = dir2.getChildFile ("custom-vst3");
            pluginDir.createDirectory();
            // Create a fake third-party .vst3 bundle in pluginDir; suite-only startup scan must ignore it before loading
            const auto thirdParty = pluginDir.getChildFile ("ThirdParty Crash.vst3");
            thirdParty.createDirectory();

            const auto settingsFile = dir2.getChildFile ("settings.xml");
            Settings s;
            s.pluginFolders.add (pluginDir.getFullPathName());
            s.save (settingsFile);
            const auto cacheFile = Settings::pluginCacheFile (settingsFile);
            test::check (! cacheFile.existsAsFile(), "plugins.xml is missing before first launch");

            MainComponent::Options options;
            options.audioDevice = false;
            options.scanPlugins = true;
            options.includeSystemPlugins = false;
            options.settingsFile = settingsFile;
            options.recordings = takesFolder();
            auto w1 = std::make_unique<MainComponent> (options);
            test::check (w1->isScanQueued() && ! w1->settings.scanSuiteOnly,
                         "missing plugins.xml queues startup scan while settings.scanSuiteOnly stays false");

            // Check that candidate filtering for w1's startup scan (onlySuite = true) ignores ThirdParty Crash.vst3
            const auto startupCandidates = w1->session.catalog.candidatesForFormat ("VST3", w1->settings.searchPath(), false, true);
            test::check (startupCandidates.isEmpty(),
                         "suite-only startup scan ignores third-party .vst3 bundles in pluginFolders");

            // Run the queued startup scan (with includeSystem = false via scanPlugins or let scanPlugins run on the temp folder)
            // Note: scanPlugins(false, true) scans system folders for suite names too, and writes plugins.xml
            juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
            test::check (! w1->isScanQueued() && ! w1->isScanning() && cacheFile.existsAsFile(),
                         "queued startup scan completes and writes plugins.xml to disk");
            test::check (! w1->session.catalog.names().contains ("ThirdParty Crash"),
                         "third-party bundle was not loaded by the automatic startup scan");

            // Second launch with the newly written plugins.xml present
            auto w2 = std::make_unique<MainComponent> (options);
            test::check (! w2->isScanQueued() && ! w2->isScanning(),
                         "next window launch with plugins.xml present does not queue another startup scan");
        }

        // 3) defaultPluginFolder() is never userHomeDirectory or a TCC-protected folder, and addPluginFolder refuses forbidden roots
        {
            const auto dir3 = folder.getChildFile ("folder-safety");
            dir3.createDirectory();
            const auto settingsFile = dir3.getChildFile ("settings.xml");
            auto w = makeWindow (true, settingsFile);

            const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
            const auto def1 = w->defaultPluginFolder();
            test::check (def1 != home && ! Catalog::isForbiddenPluginRoot (def1) && ! Catalog::isTccProtectedDir (def1),
                         "defaultPluginFolder() is never userHomeDirectory or a TCC-protected folder: " + def1.getFullPathName());

            // Even if settings.pluginFolders contains userHomeDirectory, defaultPluginFolder() ignores it
            w->settings.pluginFolders.add (home.getFullPathName());
            const auto def2 = w->defaultPluginFolder();
            test::check (def2 != home && ! Catalog::isForbiddenPluginRoot (def2),
                         "defaultPluginFolder() ignores a forbidden root stored in settings.pluginFolders");
            w->settings.pluginFolders.clear();

            for (const auto& bad : { home,
                                     juce::File::getSpecialLocation (juce::File::userDesktopDirectory),
                                     juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                     juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                     juce::File ("/") })
            {
                gErrors.clear();
                test::check (! w->addPluginFolder (bad) && w->settings.pluginFolders.isEmpty()
                                 && gErrors.size() == 1 && gErrors[0].contains ("not your home or a protected folder"),
                             "addPluginFolder refuses forbidden root with an error: " + bad.getFullPathName());
            }

            const auto validFolder = dir3.getChildFile ("my-vst3");
            validFolder.createDirectory();
            gErrors.clear();
            test::check (w->addPluginFolder (validFolder) && gErrors.empty()
                             && w->settings.pluginFolders.contains (validFolder.getFullPathName())
                             && w->defaultPluginFolder() == validFolder,
                         "addPluginFolder accepts a valid plugin folder and defaultPluginFolder() returns it");
        }
    }
}

void section37()
{
    std::printf ("[37] External project reload and track fader tooltips\n");
    {
        const auto dir = tempFolder().getChildFile ("ext-reload");
        dir.createDirectory();
        const auto proj = dir.getChildFile ("live.olympus");
        auto w = makeWindow (true, dir.getChildFile ("settings.xml"));
        const auto wav = makeWav ("ext-reload.wav", 24000);
        w->addTracks ({ wav.getFullPathName() });
        juce::String err;
        test::check (w->session.addPlugin (0, "Test Gain", -1, err) && w->saveTo (proj) && ! w->session.dirty,
                     "external reload: project saved with track and plugin");
        test::check (w->arrange.faderSlider (0) != nullptr
                         && w->arrange.faderSlider (0)->getTooltip() == "Fader +0.0 dB (drag, double-click for 0 dB)",
                     "external reload: initial track 0 fader tooltip is +0.0 dB");

        // External process (e.g. OlympusMcp) modifies the project file on disk with a newer mtime.
        Session mcp;
        test::addTestPlugins (mcp.catalog);
        test::check (mcp.load (proj, err), "external reload: MCP loads project");
        Editor mcpEd (mcp);
        test::check (mcpEd.setTrackGain (0, -5.4f, err), "external reload: MCP sets track gain to -5.4 dB");
        mcp.tracks[0]->chain[0]->instance->setCurrentProgram (1);
        test::check (mcp.save (proj, err), "external reload: MCP saves project");
        proj.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (10.0));

        // While playback or render is active, checkExternalProjectChange defers without consuming the mtime change.
        w->togglePlay();
        test::check (w->isPlaying() && ! w->checkExternalProjectChange() && std::abs (w->session.tracks[0]->gainDb) < 0.01f,
                     "external reload: deferred while playing");
        w->togglePlay();
        w->session.renderBusy.store (true);
        test::check (! w->checkExternalProjectChange() && std::abs (w->session.tracks[0]->gainDb) < 0.01f,
                     "external reload: deferred while rendering");
        w->session.renderBusy.store (false);

        // A save in that state, before the timer could tell: it asks first. No keeps the server's file and whatever wanted the save waits; the
        // timer still finds the change afterwards.
        {
            const auto servers = bytesOf (proj);
            w->askUnsaved = [] (const juce::String&) { return MainComponent::Unsaved::save; };
            w->togglePlay();
            test::check (w->editor.setTrackGain (0, -1.0f, err) && w->session.dirty && w->isPlaying(), "external save: an edit while the song plays");
            gReplaceAsked.clear();
            gReplaceAnswer = false;
            test::check (! w->saveProject() && gReplaceAsked.size() == 1 && gReplaceAsked[0].contains ("changed on disk") && bytesOf (proj) == servers && w->session.dirty,
                         "external save: SAVE over the server's file asks, and Cancel leaves the file and the changes");
            bool went = false;
            w->askToDiscard ("Quit?", [&] { went = true; });
            test::check (! went && gReplaceAsked.size() == 2 && bytesOf (proj) == servers, "external save: Save before a quit asks too, and Cancel stops the quit");
            int offered = 0;
            w->askReload = [&] (const juce::String&) { ++offered; return false; };
            if (w->isPlaying()) w->togglePlay();
            const bool reloaded = w->checkExternalProjectChange();
            test::check (! reloaded && offered == 1 && bytesOf (proj) == servers && w->session.dirty, "external save: after the Cancel the timer still offers the reload");
            w->togglePlay();
            const auto other = dir.getChildFile ("live copy.olympus");
            test::check (w->saveTo (other) && gReplaceAsked.size() == 2 && bytesOf (proj) == servers, "external save: Save As under another name asks nothing");
            test::check (w->openProject (proj) && w->saveProject() && gReplaceAsked.size() == 2, "external save: once it is opened again, a save asks nothing");
            test::check (mcp.save (proj, err), "external save: the server saves once more");
            proj.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (12.0));
            gReplaceAnswer = true;
            w->editor.setTrackGain (0, -1.0f, err);
            Session onDisk;
            test::addTestPlugins (onDisk.catalog);
            test::check (w->saveProject() && gReplaceAsked.size() == 3 && ! w->session.dirty && onDisk.load (proj, err) && std::abs (onDisk.tracks[0]->gainDb + 1.0f) < 0.01f,
                         "external save: Replace writes this window's project");
            test::check (w->saveProject() && gReplaceAsked.size() == 3, "external save: and the next save asks nothing");
            gReplaceAnswer = false;
            if (w->isPlaying()) w->togglePlay();
            // as it was before: the server's file, not yet seen by the window
            test::check (w->editor.setTrackGain (0, 0.0f, err) && w->saveProject() && mcp.save (proj, err), "external save: (the server's file is back)");
            proj.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (15.0));
        }

        // Clean window auto-reloads immediately without asking.
        test::check (w->checkExternalProjectChange()
                         && std::abs (w->session.tracks[0]->gainDb - (-5.4f)) < 0.01f
                         && w->session.tracks[0]->chain[0]->instance->getCurrentProgram() == 1
                         && ! w->session.dirty,
                     "external reload: clean window reloads track gain (-5.4 dB) and plugin preset (1) automatically");
        test::check (w->arrange.faderSlider (0) != nullptr
                         && w->arrange.faderSlider (0)->getTooltip() == "Fader -5.4 dB (drag, double-click for 0 dB)",
                     "external reload: track 0 fader tooltip updated to -5.4 dB after reload");

        // Dirty window prompts via askReload: "Keep mine" (false) keeps local changes and does not prompt again for the same mtime.
        test::check (w->editor.setTrackGain (0, -12.0f, err) && w->session.dirty, "external reload: window makes local edit (-12 dB)");
        test::check (w->autosaveNow() && w->autosaveFile().existsAsFile(), "external reload: autosave written for dirty window");
        test::check (mcpEd.setTrackGain (0, -3.0f, err) && mcp.save (proj, err), "external reload: MCP saves -3.0 dB");
        proj.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (20.0));
        int reloadPrompts = 0;
        w->askReload = [&] (const juce::String&) { ++reloadPrompts; return gReloadAnswer; };
        gReloadAnswer = false;
        test::check (! w->checkExternalProjectChange() && reloadPrompts == 1
                         && std::abs (w->session.tracks[0]->gainDb - (-12.0f)) < 0.01f && w->session.dirty,
                     "external reload: dirty window with Keep mine preserves local -12 dB and dirty flag");
        test::check (! w->checkExternalProjectChange() && reloadPrompts == 1,
                     "external reload: same mtime does not prompt a second time");

        // Newer external save with "Reload" (true) reloads the disk file, clears dirty, and deletes the discarded autosave.
        proj.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (30.0));
        gReloadAnswer = true;
        test::check (w->checkExternalProjectChange() && reloadPrompts == 2
                         && std::abs (w->session.tracks[0]->gainDb - (-3.0f)) < 0.01f
                         && ! w->session.dirty && ! w->autosaveFile().existsAsFile(),
                     "external reload: dirty window with Reload loads external -3.0 dB, clears dirty, and deletes autosave");
        test::check (w->arrange.faderSlider (0) != nullptr
                         && w->arrange.faderSlider (0)->getTooltip() == "Fader -3.0 dB (drag, double-click for 0 dB)",
                     "external reload: track 0 fader tooltip updated to -3.0 dB after second reload");

        // Failed reload (corrupt XML on disk) returns false, keeps current session in w, and does NOT delete w->autosaveFile().
        test::check (w->editor.setTrackGain (0, -9.0f, err) && w->session.dirty && w->autosaveNow() && w->autosaveFile().existsAsFile(),
                     "external reload: dirty session (-9 dB) and autosave prepared before failed reload");
        proj.replaceWithText ("<not-valid-project-xml");
        proj.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (40.0));
        gReloadAnswer = true;
        test::check (! w->checkExternalProjectChange()
                         && std::abs (w->session.tracks[0]->gainDb - (-9.0f)) < 0.01f
                         && w->session.dirty && w->autosaveFile().existsAsFile(),
                     "external reload: failed reload returns false, keeps session state, and preserves autosave");
    }

    // The server saves while the window is still opening the file (a plugin can take half a minute to start): that change is not taken as read,
    // neither by an open nor by a recovery.
    {
        const auto dir = tempFolder().getChildFile ("ext-slow");
        dir.createDirectory();
        const auto proj = dir.getChildFile ("slow.olympus");
        auto w = makeWindow (true, dir.getChildFile ("settings.xml"));
        int until = 0;   // the file is changed when the plugin is made for the until-th time from now (0: it is not)
        const auto addSlow = [&] (MainComponent& window)
        {
            window.session.catalog.addInternal (test::GainPlugin::description ("Test Slow"), [&] (double, int)
            {
                if (until > 0 && --until == 0) proj.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (10.0));
                return std::make_unique<test::GainPlugin>();
            });
        };
        addSlow (*w);
        w->addTracks ({ makeWav ("ext-slow.wav", 24000).getFullPathName() });
        juce::String err;
        test::check (w->session.addPlugin (0, "Test Slow", -1, err) && w->saveTo (proj), "external slow open: saved");
        gReplaceAnswer = false;
        gReplaceAsked.clear();
        until = 1;
        test::check (w->openProject (proj), "external slow open: it opens while the file is changed");
        test::check (! w->saveProject() && gReplaceAsked.size() == 1, "external slow open: a save then asks first");
        test::check (w->openProject (proj) && w->saveProject() && gReplaceAsked.size() == 1, "external slow open: opened again, it does not");

        test::check (w->editor.setTrackGain (0, -7.0f, err) && w->autosaveNow(), "external slow recovery: an autosave");
        w->autosaveFile().setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (30.0));
        auto v = makeWindow (true, dir.getChildFile ("settings-2.xml"));   // the next start: the first window would drop its own autosave
        addSlow (*v);
        gRecoverAnswer = true;
        until = 2;   // the project makes it first, then its autosave
        v->openProjectRequested (proj);
        gRecoverAnswer = false;
        test::check (std::abs (v->session.tracks[0]->gainDb + 7.0f) < 0.01f && v->session.dirty && until == 0, "external slow recovery: the autosave is opened while the project is changed");
        gReplaceAsked.clear();
        test::check (! v->saveProject() && gReplaceAsked.size() == 1, "external slow recovery: a save then asks first");

        // ... and while the question itself is on the screen
        auto u = makeWindow (true, dir.getChildFile ("settings-3.xml"));
        addSlow (*u);
        test::check (w->autosaveNow(), "external change at the question: an autosave");
        w->autosaveFile().setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (30.0));
        u->askRecover = [&] (const juce::String&)
        {
            proj.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (20.0));
            return true;
        };
        u->openProjectRequested (proj);
        gReplaceAsked.clear();
        test::check (std::abs (u->session.tracks[0]->gainDb + 7.0f) < 0.01f && u->session.dirty, "external change at the question: the autosave is opened");
        test::check (! u->saveProject() && gReplaceAsked.size() == 1, "external change at the question: a save then asks first");
        gErrors.clear();
    }
}

void section38()
{
    std::printf ("[38] Window resizing: AudioDialog, PluginWindow, and MainComponent wide layout\n");
    {
        // 1. AudioDialog has non-zero initial size and is resizable with limits
        AudioDialog dlg (std::make_unique<juce::Component>(), false);
        test::check (dlg.getWidth() > 0 && dlg.getHeight() > 0 && dlg.isResizable(),
                     "AudioDialog has non-zero width/height and isResizable() is true");

        // 2. PluginWindow wraps editor->getConstrainer() and forwards isResizable()
        struct ResizablePlugin : test::GainPlugin
        {
            struct Editor : juce::AudioProcessorEditor
            {
                explicit Editor (juce::AudioProcessor& p) : juce::AudioProcessorEditor (p)
                {
                    setResizeLimits (240, 160, 900, 700);
                    setResizable (true, true);
                    setSize (400, 300);
                }
            };
            bool hasEditor() const override { return true; }
            juce::AudioProcessorEditor* createEditor() override { return new Editor (*this); }
        };
        ResizablePlugin proc;
        auto* editor = proc.createEditor();
        PluginWindow pwin ("Test Plugin", editor, {}, false);
        test::check (pwin.isResizable() && pwin.getConstrainer() != nullptr,
                     "PluginWindow wraps editor->getConstrainer() and forwards isResizable() for a resizable editor");
        {
            const auto b = pwin.getBorderThickness();
            const int extraW = b.getLeftAndRight();
            const int extraH = b.getTopAndBottom() + (pwin.isUsingNativeTitleBar() ? 0 : pwin.getTitleBarHeight());
            const juce::Rectangle<int> limits (0, 0, 2000, 2000);
            const juce::Rectangle<int> prev (150, 200, 400 + extraW, 300 + extraH);
            juce::Rectangle<int> bounds (150, 200, 100, 80);
            pwin.getConstrainer()->checkBounds (bounds, prev, limits, false, false, true, true);
            test::check (bounds.getX() == 150 && bounds.getY() == 200
                             && bounds.getWidth() == 240 + extraW && bounds.getHeight() == 160 + extraH,
                         "PluginWindow constrainer enforces editor limits without corrupting non-zero (x, y)");

            juce::Rectangle<int> leftTopBounds (300, 350, 100, 80);
            pwin.getConstrainer()->checkBounds (leftTopBounds, prev, limits, true, true, false, false);
            test::check (leftTopBounds.getRight() == prev.getRight() && leftTopBounds.getBottom() == prev.getBottom()
                             && leftTopBounds.getWidth() == 240 + extraW && leftTopBounds.getHeight() == 160 + extraH,
                         "PluginWindow constrainer preserves anchored right/bottom corner when stretching top/left");

            editor->getConstrainer()->setMinimumOnscreenAmounts (20, 20, 20, 20);
            const juce::Rectangle<int> offsetLimits (1440, 25, 1920, 1055);
            const juce::Rectangle<int> offsetPrev (1500, 100, 400 + extraW, 300 + extraH);
            juce::Rectangle<int> offsetBounds (1500, 100, 500 + extraW, 400 + extraH);
            pwin.getConstrainer()->checkBounds (offsetBounds, offsetPrev, offsetLimits, false, false, true, true);
            test::check (offsetBounds.getX() == 1500 && offsetBounds.getY() == 100
                             && offsetBounds.getWidth() == 500 + extraW && offsetBounds.getHeight() == 400 + extraH,
                         "PluginWindow constrainer keeps non-zero (x, y) and valid size under non-zero-origin limits");
        }

        // Aspect-ratio + coordinate-overwriting inner constrainer (like VST3PluginWindow) must not jump to negative coordinates
        struct AspectJumpingPlugin : test::GainPlugin
        {
            struct JumpingConstrainer : juce::ComponentBoundsConstrainer
            {
                JumpingConstrainer()
                {
                    setSizeLimits (320, 200, 1280, 800);
                    setFixedAspectRatio (1.6);
                }
                void checkBounds (juce::Rectangle<int>& bounds, const juce::Rectangle<int>& previousBounds,
                                  const juce::Rectangle<int>& limits, bool top, bool left, bool bottom, bool right) override
                {
                    juce::ComponentBoundsConstrainer::checkBounds (bounds, previousBounds, limits, top, left, bottom, right);
                    bounds.setPosition (-120, -90);
                }
            };
            struct Editor : juce::AudioProcessorEditor
            {
                explicit Editor (juce::AudioProcessor& p) : juce::AudioProcessorEditor (p)
                {
                    setConstrainer (&jumping);
                    setResizable (true, true);
                    setSize (640, 400);
                }
                ~Editor() override { setConstrainer (nullptr); }
                JumpingConstrainer jumping;
            };
            bool hasEditor() const override { return true; }
            juce::AudioProcessorEditor* createEditor() override { return new Editor (*this); }
        };
        AspectJumpingPlugin jumpProc;
        auto* jumpEditor = jumpProc.createEditor();
        PluginWindow jumpWin ("Aspect Plugin", jumpEditor, {}, false);
        {
            const auto b = jumpWin.getBorderThickness();
            const int extraW = b.getLeftAndRight();
            const int extraH = b.getTopAndBottom() + (jumpWin.isUsingNativeTitleBar() ? 0 : jumpWin.getTitleBarHeight());
            const juce::Rectangle<int> limits (0, 0, 2000, 2000);
            const juce::Rectangle<int> prev (120, 90, 640 + extraW, 400 + extraH);
            juce::Rectangle<int> bounds (120, 90, 800 + extraW, 650 + extraH);
            jumpWin.getConstrainer()->checkBounds (bounds, prev, limits, false, false, true, true);
            const int contentW = bounds.getWidth() - extraW;
            const int contentH = bounds.getHeight() - extraH;
            test::check (bounds.getX() == 120 && bounds.getY() == 90
                             && contentW >= 320 && contentW <= 1280
                             && std::abs ((double) contentW / (double) contentH - 1.6) < 0.02,
                         "PluginWindow constrainer enforces aspect/limits while ignoring negative (x, y) from inner constrainer");
        }

        struct FixedPlugin : test::GainPlugin
        {
            struct Editor : juce::AudioProcessorEditor
            {
                explicit Editor (juce::AudioProcessor& p) : juce::AudioProcessorEditor (p) { setSize (320, 200); }
            };
            bool hasEditor() const override { return true; }
            juce::AudioProcessorEditor* createEditor() override { return new Editor (*this); }
        };
        FixedPlugin fixedProc;
        auto* fixedEditor = fixedProc.createEditor();
        PluginWindow fixedWin ("Fixed Plugin", fixedEditor, {}, false);
        test::check (! fixedWin.isResizable(),
                     "PluginWindow respects isResizable() == false for a fixed-size editor");

        // 3. MainComponent at 1600x1000 lays out deviceLabel, track/REC readout area, and positionBox without overlap
        auto w = makeWindow();
        w->setSize (1600, 1000);
        w->resized();
        layoutCheck (*w, "1600x1000");
        const int readoutX = w->positionBox.getX() - 148;
        test::check (! w->deviceLabel.getBounds().intersects (w->positionBox)
                         && w->deviceLabel.getWidth() > 620
                         && w->deviceLabel.getRight() <= readoutX
                         && readoutX + 140 <= w->positionBox.getX(),
                     "MainComponent at 1600x1000 anchors deviceLabel and readout before positionBox without overlap");
    }
}

void section39()
{
    std::printf ("[39] Export button: layout at 1280x800, mix-only export, and monitor chain exclusion\n");
    {
        const auto expRoot = tempFolder().getChildFile ("export-check");
        expRoot.deleteRecursively();
        expRoot.createDirectory();
        auto w = makeWindow (true, expRoot.getChildFile ("settings.xml"));
        w->setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
        w->resized();
        test::check (w->exportButton.isVisible() && inside (w->exportButton, *w)
                         && w->exportButton.getButtonText() == "Export"
                         && ! w->exportButton.getBounds().intersects (w->renderButton.getBounds())
                         && ! w->exportButton.getBounds().intersects (w->audioButton.getBounds())
                         && ! w->exportButton.getBounds().intersects (w->guideButton.getBounds())
                         && w->renderButton.getBounds().getRight() <= w->exportButton.getX()
                         && w->exportButton.getBounds().getRight() <= w->audioButton.getX()
                         && w->audioButton.getBounds().getRight() <= w->guideButton.getX(),
                     "exportButton is visible, inside bounds, and sits cleanly between renderButton and audioButton at 1280x800");
        layoutCheck (*w, "Export button at 1280x800");

        w->addTracks ({ makeWav ("exp-a.wav", 24000).getFullPathName(), makeWav ("exp-b.wav", 24000).getFullPathName() });
        juce::String gainErr;
        test::check (w->editor.setTrackGain (0, -12.0f, gainErr) && w->editor.setTrackGain (1, -12.0f, gainErr),
                     "track gains attenuate before monitor boost check");
        const auto baselineDir = expRoot.getChildFile ("baseline");
        RenderOptions baseOpts;
        baseOpts.writeStems = false;
        baseOpts.writeMix = true;
        baseOpts.bits = 32;
        test::check (w->renderTo (baselineDir, {}, false, baseOpts).isEmpty(), "baseline monitor-free mix renders");
        const auto baselineBytes = bytesOf (baselineDir.getChildFile ("mix.wav"));
        test::check (baselineBytes.getSize() > 1000, "baseline mix.wav is non-empty");

        // Add a monitor plugin with +6 dB gain (Boost preset) and verify playback is boosted while Export excludes it.
        const float unmonitoredPeak = playPeak (*w);
        test::check (unmonitoredPeak < 0.5f, "attenuated unmonitored playback stays well below full scale");
        test::check (w->addMonitorPlugin ("Test Gain") && w->session.monitor.size() == 1, "Test Gain added to monitor chain");
        w->session.monitor[0]->instance->setCurrentProgram (1);   // +6 dB
        const float monitoredPeak = playPeak (*w);
        test::check (monitoredPeak > unmonitoredPeak * 1.8f, "active +6 dB monitor plugin boosts playback");

        const auto export32Dir = expRoot.getChildFile ("export-32");
        juce::String seenChooserTitle;
        bool sawMixOnlyDefaults = false;
        w->settings.renderStems = true;
        w->settings.renderBits = 32;
        w->chooseRenderOptions = [&] (RenderOptions& o)
        {
            sawMixOnlyDefaults = (! o.writeStems && o.writeMix);
            o.writeStems = true;   // chooseAndExport must still force writeStems = false
            return true;
        };
        w->chooseRenderFolder = [&] (const juce::String& title, const juce::File&, std::function<void (const juce::File&)> done)
        {
            seenChooserTitle = title;
            done (export32Dir);
        };
        gErrors.clear();
        gNotes.clear();
        press (w->exportButton);
        const auto exportedFiles = export32Dir.findChildFiles (juce::File::findFiles, false, "*");
        test::check (sawMixOnlyDefaults && seenChooserTitle == "Export final audio into this folder" && gErrors.empty(),
                     "Export button opens folder chooser with export title and mix-only options");
        test::check (exportedFiles.size() == 1 && exportedFiles[0].getFileName() == "mix.wav",
                     "Export writes only mix.wav without stems");
        test::check (bytesOf (export32Dir.getChildFile ("mix.wav")) == baselineBytes,
                     "Exported mix.wav excludes the active +6 dB monitor chain");
        test::check (w->settings.renderStems, "Export preserves settings.renderStems");

        // 24-bit export remembers bits without changing renderStems.
        const auto export24Dir = expRoot.getChildFile ("export-24");
        w->chooseRenderOptions = [] (RenderOptions& o) { o.bits = 24; return true; };
        w->chooseRenderFolder = [&] (const juce::String&, const juce::File&, std::function<void (const juce::File&)> done)
        {
            done (export24Dir);
        };
        press (w->exportButton);
        const auto files24 = export24Dir.findChildFiles (juce::File::findFiles, false, "*");
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::InputStream> in24 (export24Dir.getChildFile ("mix.wav").createInputStream());
        std::unique_ptr<juce::AudioFormatReader> reader24 (wav.createReaderFor (in24.release(), true));
        test::check (files24.size() == 1 && reader24 != nullptr && reader24->bitsPerSample == 24
                         && w->settings.renderBits == 24 && w->settings.renderStems,
                     "24-bit Export writes 24-bit mix.wav, remembers renderBits, and keeps renderStems");

        // The dialog's profile, format and mono: the streaming profile as FLAC lands on -14 LUFS in a file of its own, and a note says so.
        {
            const auto profDir = expRoot.getChildFile ("export-streaming");
            w->settings.exportProfile = "streaming";
            w->settings.exportFormat = "flac";
            w->settings.exportMono = true;
            w->chooseRenderOptions = [] (RenderOptions&) { return true; };
            w->chooseRenderFolder = [&] (const juce::String&, const juce::File&, std::function<void (const juce::File&)> done) { done (profDir); };
            gErrors.clear();
            gNotes.clear();
            press (w->exportButton);
            const auto flac = profDir.getChildFile ("mix.flac");
            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> rd (flac.existsAsFile() ? fm.createReaderFor (flac) : nullptr);
            test::check (gErrors.empty() && rd != nullptr && rd->numChannels == 1 && profDir.getNumberOfChildFiles (juce::File::findFiles) == 1,
                         "Export with the streaming profile, FLAC and mono writes one one-channel mix.flac");
            test::check (! gNotes.empty() && gNotes.back().contains ("LUFS") && gNotes.back().contains ("mix.flac"),
                         "the note after a profiled export names the file and its measured loudness");
            // a loudness target on a plain WAV mix: -16 LUFS measured on the written file
            const auto lufsDir = expRoot.getChildFile ("export-lufs");
            w->settings.exportProfile = "plain";
            w->settings.exportFormat = "wav";
            w->settings.exportMono = false;
            w->settings.exportLufs = -16.0;
            w->chooseRenderFolder = [&] (const juce::String&, const juce::File&, std::function<void (const juce::File&)> done) { done (lufsDir); };
            gNotes.clear();
            press (w->exportButton);
            test::check (lufsDir.getChildFile ("mix.wav").existsAsFile() && ! gNotes.empty() && gNotes.back().contains ("-16.0 LUFS"),
                         "a -16 LUFS target on a plain WAV export lands on -16.0 LUFS in the note");
            w->settings.exportLufs = 0.0;
        }

        // Export refuses while another render is running.
        gErrors.clear();
        w->session.renderBusy = true;
        press (w->exportButton);
        w->session.renderBusy = false;
        test::check (gErrors.size() == 1 && gErrors[0].contains ("A render is running"),
                     "Export button refuses while a render is running");
    }
}

void section39b()
{
    std::printf ("[39b] LUFS button: the master's loudness read-out measured offline; the project untouched; refused with no tracks and while a render runs\n");
    {
        const auto lufsRoot = tempFolder().getChildFile ("loudness-check");
        lufsRoot.deleteRecursively();
        lufsRoot.createDirectory();
        auto w = makeWindow (true, lufsRoot.getChildFile ("settings.xml"));
        w->setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
        w->resized();
        bool chooserAsked = false;
        w->chooseRenderFolder = [&] (const juce::String&, const juce::File&, std::function<void (const juce::File&)>) { chooserAsked = true; };
        layoutCheck (*w, "LUFS button at 1280x800");
        test::check (w->loudnessButton.isVisible() && inside (w->loudnessButton, *w)
                         && w->loudnessButton.getButtonText() == "LUFS"
                         && w->masterPeakLabel.getRight() <= w->loudnessButton.getX()
                         && w->loudnessButton.getRight() <= w->masterClipLamp.getX()
                         && w->masterClipLamp.getRight() <= w->masterFxButton.getX(),
                     "the LUFS button sits after the peak read-out and before CLIP and FX at 1280x800");

        // the live loudness read-out in the master row: a window of its own (no track here, so the LUFS checks above see none), laid out at
        // 1280x800, shows -inf until a tone plays, then a number while it plays, and nothing is over another control
        {
            auto lw = makeWindow();
            lw->setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
            lw->resized();
            layoutCheck (*lw, "live loudness label at 1280x800");
            lw->updateMaster (0.0);
            auto& lbl = lw->liveLoudnessLabel;
            test::check (lbl.isVisible() && inside (lbl, *lw) && lbl.getRight() <= lw->deviceLabel.getX()
                             && lbl.getX() >= lw->masterFxButton.getRight() && lbl.getText() == "M -inf  S -inf  I -inf LUFS",
                         "the live loudness read-out sits after the master's FX button and before the device line, and reads -inf with nothing played (" + lbl.getText() + ")");
            test::check (lbl.getTooltip() == "Live loudness of the master: momentary (400 ms), short-term (3 s) and integrated since play started (BS.1770, gated)",
                         "the live loudness read-out has its tooltip");

            lw->addTracks ({ makeLevelWav ("live-loudness.wav", 0.1f, 96000).getFullPathName() });   // 2 s of a sine at -20 dBFS
            lw->seek (0);
            if (! lw->isPlaying()) lw->togglePlay();
            double ms = 0.0;
            for (int b = 0; b < 10; ++b)       // one second of playback in 100 ms blocks, the timer reading the meter each time
                masterBlock (*lw, ms += 100.0, 4800);
            const auto shown = lbl.getText();
            test::check (shown.startsWith ("M -") && ! shown.contains ("M -inf") && ! shown.contains ("I -inf") && shown.endsWith (" LUFS"),
                         "after a second of a -20 dBFS tone the read-out shows numbers (" + shown + ")");
            if (lw->isPlaying()) lw->togglePlay();
            // Stop then Play with no monitoring track must reset liveLoudness for the new run
            masterBlock (*lw, ms += 100.0, 4800);   // stopped block (anyMonitoring is false)
            juce::String muteErr;
            lw->editor.setTrackMute (0, true, muteErr);
            lw->seek (0);
            lw->togglePlay();
            masterBlock (*lw, ms += 100.0, 4800);
            test::check (lw->session.liveLoudness.integratedLufs() <= -70.0,
                         "Stop then Play with no monitoring track resets liveLoudness for the new run");
            if (lw->isPlaying()) lw->togglePlay();
        }

        gErrors.clear();
        gNotes.clear();
        press (w->loudnessButton);
        test::check (gErrors.size() == 1 && gErrors[0] == "There are no tracks to measure." && gNotes.empty(), "LUFS with no tracks is refused, and says so");

        // a track of a 0.5 sine (a peak of -6 dBFS), and the same mix rendered and measured by the analysis itself
        w->addTracks ({ makeLevelWav ("loudness-sine.wav", 0.5f).getFullPathName() });
        test::check (w->session.tracks.size() == 1, "one track of a 0.5 sine is added");
        const auto refDir = lufsRoot.getChildFile ("reference");
        RenderOptions refOpts;
        refOpts.writeStems = false;
        refOpts.writeMix = true;
        refOpts.bits = 32;
        test::check (w->renderTo (refDir, {}, false, refOpts).isEmpty(), "the reference mix renders");
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> refReader (formats.createReaderFor (refDir.getChildFile ("mix.wav")));
        juce::AudioBuffer<float> refAudio (refReader != nullptr ? (int) refReader->numChannels : 0, refReader != nullptr ? (int) refReader->lengthInSamples : 0);
        test::check (refReader != nullptr && refReader->read (&refAudio, 0, (int) refReader->lengthInSamples, 0, true, true), "the reference mix.wav reads back");
        const auto refM = olympus::analyze::detail::computeLoudnessAndPeaks (refAudio, refReader->sampleRate, true);
        // a stereo sine peaking at -6.02 dBFS (its true peak reads -6.0 dBTP) sits near -6 LUFS; the range only guards against a gross error
        test::check (refM.integratedLufs > -7.5 && refM.integratedLufs < -5.5 && std::abs (refM.truePeakDb + 6.0) < 0.1,
                     "the 0.5 sine measures about -6 LUFS and -6 dBTP: " + juce::String (refM.integratedLufs, 2) + " LUFS, " + juce::String (refM.truePeakDb, 2) + " dBTP");

        // the button: the note carries the same numbers, the project is not changed, and no folder is left in the temporary folder
        const auto tempCount = [] { return juce::File::getSpecialLocation (juce::File::tempDirectory).findChildFiles (juce::File::findDirectories, false, "olympus-loudness-*").size(); };
        const int tempBefore = tempCount();
        w->session.dirty = false;
        const bool undoBefore = w->editor.canUndo();
        gErrors.clear();
        gNotes.clear();
        press (w->loudnessButton);
        const auto expected = juce::String::formatted ("Mix loudness: %.1f LUFS integrated, true peak %.1f dBTP", refM.integratedLufs, refM.truePeakDb);
        test::check (gErrors.empty() && gNotes.size() == 1 && gNotes.back() == expected && ! chooserAsked,
                     "LUFS names the mix's loudness with no chooser and no error: " + (gNotes.empty() ? juce::String ("<nothing>") : gNotes.back()));
        test::check (! w->session.dirty && w->editor.canUndo() == undoBefore && w->session.tracks.size() == 1,
                     "LUFS changes nothing in the project: not dirty, no undo step, the same tracks");
        test::check (tempCount() == tempBefore, "the temporary folder the measure rendered into is deleted");

        // refused while a render runs, and nothing is measured
        gErrors.clear();
        gNotes.clear();
        w->session.renderBusy = true;
        press (w->loudnessButton);
        w->session.renderBusy = false;
        test::check (gErrors.size() == 1 && gErrors[0].contains ("A render is running") && gNotes.empty() && ! w->session.dirty,
                     "the LUFS button refuses while a render runs, and says so");
        layoutCheck (*w, "LUFS button after the measure");
    }
}

void section40()
{
    std::printf ("[40] Batch 3 checks: 0-track dirty askToDiscard, wheel clamp / Shift+scroll, and trimStart fade preservation\n");
    {
        // 1) askToDiscard prompts when dirty == true even if tracks.empty() (e.g. tempo/grid edit or deleting last track)
        auto w = makeWindow();
        w->editor.setGrid (Grid::Half);
        test::check (w->session.dirty && w->session.tracks.empty(), "session is dirty with 0 tracks after grid edit");
        gAsked.clear();
        gAnswer = false;
        bool proceeded = false;
        w->askToDiscard ("Start a new project and lose them?", [&] { proceeded = true; });
        test::check (gAsked.size() == 1 && ! proceeded, "askToDiscard prompts when dirty == true and tracks.empty(), and Cancel stops");
        gAnswer = true;
        w->askToDiscard ("Start a new project and lose them?", [&] { proceeded = true; });
        test::check (gAsked.size() == 2 && proceeded, "askToDiscard proceeds when confirmed on 0-track dirty project");

        // 2) Cmd+wheel clamps x >= kHeaderWidth and Shift+scroll prefers deltaY over small deltaX noise
        w->addTracks ({ makeWav ("wheel40.wav", 48000).getFullPathName() });
        w->editor.setSnap (false);
        w->refreshNow();
        const auto now = juce::Time::getCurrentTime();
        auto makeWheelEvent = [&] (juce::Point<int> p, juce::ModifierKeys mods)
        {
            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), p.toFloat(), mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                     &w->arrange, &w->arrange, now, p.toFloat(), now, 1, false);
        };
        w->arrange.mouseWheelMove (makeWheelEvent ({ 10, 100 }, cmd()), { 0.0f, -0.5f, false, false, false });
        test::check (w->arrange.zoom < ArrangeView::kDefaultZoom
                         && w->arrange.clipBounds ({ 0, 0 }).getX() == ArrangeView::kHeaderWidth,
                     "Cmd+wheel over header clamps x >= kHeaderWidth so scrollSamples does not drift");
        w->arrange.zoom = 4000.0;   // zoomed in: the content is wider than the view, so a horizontal scroll has somewhere to go (it is bounded now)
        w->arrange.scrollTo (0);
        w->arrange.mouseWheelMove (makeWheelEvent ({ 400, 100 }, juce::ModifierKeys (juce::ModifierKeys::shiftModifier)),
                                   { 0.02f, -1.0f, false, false, false });
        test::check (w->arrange.clipBounds ({ 0, 0 }).getX() < ArrangeView::kHeaderWidth - 100,
                     "Shift+scroll uses deltaY to scroll horizontally even when deltaX has small noise");

        // 3) trimStart drag preserves original fadeIn/fadeOut when dragging inward then back out before mouseUp
        w->arrange.scrollTo (0);
        w->arrange.zoom = ArrangeView::kDefaultZoom;
        w->refreshNow();
        juce::String err;
        test::check (w->editor.setClipFades (0, 0, 8000, 8000, err), "initial clip fades set to 8000 samples");
        const auto bounds = w->arrange.clipBounds ({ 0, 0 });
        const juce::Point<int> leftEdge { bounds.getX() + 2, bounds.getCentreY() };
        const juce::Point<int> farInward { bounds.getRight() - 4, bounds.getCentreY() };
        w->arrange.mouseDown (mouseAt (w->arrange, leftEdge));
        w->arrange.mouseDrag (mouseAt (w->arrange, farInward));
        test::check (w->session.tracks[0]->clips[0].length < 8000 && w->session.tracks[0]->clips[0].fadeIn < 8000,
                     "dragging trimStart inward temporarily shortens clip and fades");
        w->arrange.mouseDrag (mouseAt (w->arrange, leftEdge));
        w->arrange.mouseUp (mouseAt (w->arrange, leftEdge));
        test::check (w->session.tracks[0]->clips[0].start == 0
                         && w->session.tracks[0]->clips[0].length == 48000
                         && w->session.tracks[0]->clips[0].fadeIn == 8000
                         && w->session.tracks[0]->clips[0].fadeOut == 8000,
                     "dragging trimStart back out before mouseUp restores original fadeIn and fadeOut");

        // trimEnd drag preserves original fadeIn/fadeOut when dragging inward then back out before mouseUp
        const juce::Point<int> rightEdge { bounds.getRight() - 2, bounds.getCentreY() };
        const juce::Point<int> farLeft { bounds.getX() + 4, bounds.getCentreY() };
        w->arrange.mouseDown (mouseAt (w->arrange, rightEdge));
        w->arrange.mouseDrag (mouseAt (w->arrange, farLeft));
        test::check (w->session.tracks[0]->clips[0].length < 8000 && w->session.tracks[0]->clips[0].fadeOut < 8000,
                     "dragging trimEnd inward temporarily shortens clip and fades");
        w->arrange.mouseDrag (mouseAt (w->arrange, rightEdge));
        w->arrange.mouseUp (mouseAt (w->arrange, rightEdge));
        test::check (w->session.tracks[0]->clips[0].start == 0
                         && w->session.tracks[0]->clips[0].length == 48000
                         && w->session.tracks[0]->clips[0].fadeIn == 8000
                         && w->session.tracks[0]->clips[0].fadeOut == 8000,
                     "dragging trimEnd back out before mouseUp restores original fadeIn and fadeOut");
    }
}

void section41()
{
    std::printf ("[41] Batch 4 checks: fade handles from 0, cursors, zoomBy anchor, double-click faders, Alt+Click seek, empty togglePlay\n");
    {
        auto w = makeWindow();
        gNotes.clear();
        w->togglePlay();
        test::check (! w->isPlaying() && gNotes.size() == 1, "togglePlay with no tracks notifies instead of playing silently");

        w->addTracks ({ makeWav ("batch4.wav", 192000).getFullPathName() });
        w->refreshNow();

        // 1) faderSlider and masterFader double-click return value is 0.0
        auto* tf = w->arrange.faderSlider (0);
        test::check (w->masterFader.isDoubleClickReturnEnabled() && std::abs (w->masterFader.getDoubleClickReturnValue()) < 1e-9,
                     "masterFader double-click return value is 0.0");
        test::check (tf != nullptr && tf->isDoubleClickReturnEnabled() && std::abs (tf->getDoubleClickReturnValue()) < 1e-9,
                     "track faderSlider double-click return value is 0.0");

        // 2) zoomBy anchors on visible playhead, else on viewport center (zoomed in so the content is wider than the view: scroll is bounded)
        w->arrange.scrollTo (0);
        w->arrange.zoom = 1600.0;
        w->seek (20000);   // inside the view at this zoom
        w->zoomBy (2.0);
        test::check (std::abs (w->arrange.zoom - 3200.0) < 1e-6
                         && std::abs (w->arrange.clipBounds ({ 0, 0 }).getX() - (ArrangeView::kHeaderWidth - juce::roundToInt (10000.0 * 3200.0 / 48000.0))) <= 1,
                     "zoomBy anchors on visible playhead");

        w->arrange.zoom = 1600.0;
        w->arrange.scrollTo (1 << 30);   // clamps to the content's right edge
        w->seek (0);       // off-screen to the left
        const double leftSample = w->arrange.scrollSamplesForTest();
        const double timelineW = (double) (w->arrange.getWidth() - ArrangeView::kHeaderWidth);
        const double centerSample = leftSample + (timelineW * 0.5) / (1600.0 / 48000.0);
        w->zoomBy (2.0);
        const double newPps = 3200.0 / 48000.0;
        const double expectedScroll = centerSample - (timelineW * 0.5) / newPps;
        const int expectedClipX = ArrangeView::kHeaderWidth + juce::roundToInt (-expectedScroll * newPps);
        test::check (std::abs (w->arrange.clipBounds ({ 0, 0 }).getX() - expectedClipX) <= 1,
                     "zoomBy anchors on viewport center when playhead is off-screen");

        // 3) hitFadeIn / hitFadeOut at 0 do not swallow trimStart / trimEnd at the 6 px clip edge, drag-create fades, clipMenu fade actions, and hover cursors
        w->editor.setSnap (false);
        w->arrange.scrollTo (0);
        w->arrange.zoom = ArrangeView::kDefaultZoom;
        w->refreshNow();
        const auto cb = w->arrange.clipBounds ({ 0, 0 });
        const juce::Point<int> topEdgeLeft { cb.getX() + 2, cb.getY() + 2 };
        const juce::Point<int> topEdgeRight { cb.getRight() - 2, cb.getY() + 2 };
        const juce::Point<int> fadeZeroLeft { cb.getX() + 9, cb.getY() + 2 };
        const juce::Point<int> fadeZeroRight { cb.getRight() - 9, cb.getY() + 2 };
        test::check (! w->arrange.hitFadeIn ({ 0, 0 }, topEdgeLeft) && ! w->arrange.hitFadeOut ({ 0, 0 }, topEdgeRight),
                     "hitFadeIn and hitFadeOut do not swallow the 6 px clip edge when fadeIn == 0 and fadeOut == 0");
        test::check (w->arrange.hitFadeIn ({ 0, 0 }, fadeZeroLeft) && w->arrange.hitFadeOut ({ 0, 0 }, fadeZeroRight),
                     "hitFadeIn and hitFadeOut hit inset top corner handles when fadeIn == 0 and fadeOut == 0");

        // Clicking top-left 6 px edge trims start (not fadeIn), and clicking top-right 6 px edge trims end (not fadeOut)
        w->arrange.mouseDown (mouseAt (w->arrange, topEdgeLeft));
        w->arrange.mouseDrag (mouseAt (w->arrange, topEdgeLeft + juce::Point<int> (20, 0)));
        w->arrange.mouseUp (mouseAt (w->arrange, topEdgeLeft + juce::Point<int> (20, 0)));
        test::check (w->session.tracks[0]->clips[0].start > 0 && w->session.tracks[0]->clips[0].fadeIn == 0,
                     "dragging top-left 6 px clip edge trims start instead of creating fadeIn");
        w->editor.undo();
        w->refreshNow();

        const auto origLen = w->session.tracks[0]->clips[0].length;
        w->arrange.mouseDown (mouseAt (w->arrange, topEdgeRight));
        w->arrange.mouseDrag (mouseAt (w->arrange, topEdgeRight - juce::Point<int> (20, 0)));
        w->arrange.mouseUp (mouseAt (w->arrange, topEdgeRight - juce::Point<int> (20, 0)));
        test::check (w->session.tracks[0]->clips[0].length < origLen && w->session.tracks[0]->clips[0].fadeOut == 0,
                     "dragging top-right 6 px clip edge trims end instead of creating fadeOut");
        w->editor.undo();
        w->refreshNow();

        w->arrange.mouseMove (mouseAt (w->arrange, fadeZeroLeft));
        test::check (w->arrange.getMouseCursor() == juce::MouseCursor::LeftRightResizeCursor,
                     "hovering fade handle shows LeftRightResizeCursor");
        w->arrange.mouseMove (mouseAt (w->arrange, cb.getCentre()));
        test::check (w->arrange.getMouseCursor() == juce::MouseCursor::NormalCursor,
                     "hovering clip body shows NormalCursor");

        w->arrange.mouseDown (mouseAt (w->arrange, fadeZeroLeft));
        w->arrange.mouseDrag (mouseAt (w->arrange, fadeZeroLeft + juce::Point<int> (40, 0)));
        w->arrange.mouseUp (mouseAt (w->arrange, fadeZeroLeft + juce::Point<int> (40, 0)));
        test::check (w->session.tracks[0]->clips[0].fadeIn > 0, "dragging inset top-left fade handle from 0 creates fadeIn");

        w->arrange.openClipActionForTest ({ 0, 0 }, 9);
        test::check (w->session.tracks[0]->clips[0].fadeIn == 24000, "clipMenu Fade in (0.5 s) sets 24000 samples at 48 kHz");
        w->arrange.openClipActionForTest ({ 0, 0 }, 10);
        test::check (w->session.tracks[0]->clips[0].fadeOut == 24000, "clipMenu Fade out (0.5 s) sets 24000 samples at 48 kHz");
        w->arrange.openClipActionForTest ({ 0, 0 }, 11);
        test::check (w->session.tracks[0]->clips[0].fadeIn == 0 && w->session.tracks[0]->clips[0].fadeOut == 0,
                     "clipMenu Clear fades resets both fades to 0");

        // 4) Alt+Click in empty lane space seeks the playhead
        w->editor.setSnap (false);
        const auto now = juce::Time::getCurrentTime();
        const juce::Point<int> emptyLane { ArrangeView::kHeaderWidth + 160, ArrangeView::kRulerHeight + ArrangeView::kLoopHeight + ArrangeView::kMarkerHeight + 140 };
        w->arrange.mouseDown (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), emptyLane.toFloat(),
                                                juce::ModifierKeys (juce::ModifierKeys::altModifier), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                                &w->arrange, &w->arrange, now, emptyLane.toFloat(), now, 1, false));
        test::check (std::abs (w->position() - 96000) <= 1000, "Alt+Click in empty lane space seeks playhead");

        // 5) trackAt returns -1 in the bottom scroll strip (no hit/drop on occluded tracks)
        const auto scrollWav = makeWav ("strip_drop.wav", 48000).getFullPathName();
        while ((int) w->session.tracks.size() * ArrangeView::kLaneHeight
               <= w->arrange.getHeight() - ArrangeView::kRulerHeight - ArrangeView::kLoopHeight - ArrangeView::kMarkerHeight)
            w->addTracks ({ scrollWav });
        w->refreshNow();
        const int tracksBeforeDrop = (int) w->session.tracks.size();
        const int stripY = w->arrange.getHeight() - ArrangeView::kScrollStripHeight / 2;
        test::check (! w->arrange.clipAt ({ ArrangeView::kHeaderWidth + 20, stripY }).valid(),
                     "clipAt over bottom scroll strip returns invalid even when tracks extend underneath");
        w->arrange.filesDropped ({ scrollWav }, ArrangeView::kHeaderWidth + 20, stripY);
        test::check ((int) w->session.tracks.size() == tracksBeforeDrop + 1,
                     "filesDropped over bottom scroll strip creates a new track instead of targeting occluded track");
    }
}

void section53()
{
    std::printf ("[53] Multi-select clips\n");
    {
        auto w = makeWindow();
        const auto wavA = makeWav ("ms-a.wav", 24000);
        const auto wavB = makeWav ("ms-b.wav", 24000);
        w->addTracks ({ wavA.getFullPathName(), wavB.getFullPathName() });
        juce::String err;
        // Track 0: clip 0 at 0 (len 24000), clip 1 at 48000 (len 24000)
        // Track 1: clip 0 at 24000 (len 24000)
        test::check (w->editor.addClip (0, wavA, 48000, 0, 24000, err).valid(), "second clip added on track 0");
        test::check (w->editor.moveClip (1, 0, 24000, err), "track 1 clip placed at 24000");
        w->editor.clearUndo();
        w->editor.setSnap (false);
        w->arrange.zoomToFit();
        w->refreshNow();

        const auto b00 = w->arrange.clipBounds ({ 0, 0 });
        const auto b01 = w->arrange.clipBounds ({ 0, 1 });
        const auto b10 = w->arrange.clipBounds ({ 1, 0 });
        test::check (! b00.isEmpty() && ! b01.isEmpty() && ! b10.isEmpty(), "all three clips have visible bounds");

        // 1) Shift+click selects and deselects multiple clips
        w->arrange.mouseDown (mouseAtComp (w->arrange, b00.getCentre()));
        w->arrange.mouseUp (mouseAtComp (w->arrange, b00.getCentre()));
        test::check (w->arrange.selectedCount() == 1 && w->arrange.isSelected (0, 0, false),
                     "plain click selects clip (0, 0)");

        w->arrange.mouseDown (mouseAtComp (w->arrange, b01.getCentre(), juce::ModifierKeys::shiftModifier));
        w->arrange.mouseUp (mouseAtComp (w->arrange, b01.getCentre(), juce::ModifierKeys::shiftModifier));
        w->arrange.mouseDown (mouseAtComp (w->arrange, b10.getCentre(), juce::ModifierKeys::shiftModifier));
        w->arrange.mouseUp (mouseAtComp (w->arrange, b10.getCentre(), juce::ModifierKeys::shiftModifier));
        test::check (w->arrange.selectedCount() == 3
                     && w->arrange.isSelected (0, 0, false)
                     && w->arrange.isSelected (0, 1, false)
                     && w->arrange.isSelected (1, 0, false),
                     "Shift+click adds multiple clips across tracks to selectedClips");

        w->arrange.mouseDown (mouseAtComp (w->arrange, b01.getCentre(), juce::ModifierKeys::shiftModifier));
        w->arrange.mouseUp (mouseAtComp (w->arrange, b01.getCentre(), juce::ModifierKeys::shiftModifier));
        test::check (w->arrange.selectedCount() == 2
                     && w->arrange.isSelected (0, 0, false)
                     && ! w->arrange.isSelected (0, 1, false)
                     && w->arrange.isSelected (1, 0, false),
                     "Shift+click on an already-selected clip toggles it off");

        // Plain click on already-selected clip without drag narrows to that single clip
        w->arrange.mouseDown (mouseAtComp (w->arrange, b10.getCentre()));
        w->arrange.mouseUp (mouseAtComp (w->arrange, b10.getCentre()));
        test::check (w->arrange.selectedCount() == 1 && w->arrange.isSelected (1, 0, false),
                     "plain click on selected clip without drag narrows selection to that clip");

        // 2) Marquee drag on empty lane space selects all intersecting clips
        const juce::Point<int> mStart { b00.getRight() + 6, b00.getY() + 2 };
        const juce::Point<int> mEnd { b01.getX() + 10, b10.getBottom() - 2 };
        w->arrange.mouseDown (mouseAtComp (w->arrange, mStart));
        w->arrange.mouseDrag (mouseAtComp (w->arrange, mEnd));
        const auto marqueeImg = w->arrange.createComponentSnapshot (w->arrange.getLocalBounds());
        test::check (marqueeImg.isValid(), "ArrangeView paints cleanly with active marquee box");
        w->arrange.mouseUp (mouseAtComp (w->arrange, mEnd));
        test::check (w->arrange.selectedCount() == 2
                     && ! w->arrange.isSelected (0, 0, false)
                     && w->arrange.isSelected (0, 1, false)
                     && w->arrange.isSelected (1, 0, false),
                     "marquee drag selects intersecting clips (0,1) and (1,0)");

        // 3) Group move shifts all selected clips in one undo step, and undo() restores all
        w->arrange.mouseDown (mouseAtComp (w->arrange, b00.getCentre()));
        w->arrange.mouseUp (mouseAtComp (w->arrange, b00.getCentre()));
        w->arrange.mouseDown (mouseAtComp (w->arrange, b10.getCentre(), juce::ModifierKeys::shiftModifier));
        w->arrange.mouseUp (mouseAtComp (w->arrange, b10.getCentre(), juce::ModifierKeys::shiftModifier));
        test::check (w->arrange.selectedCount() == 2, "two clips selected for group move");

        const auto dragStartPt = w->arrange.clipBounds ({ 0, 0 }).getCentre();
        const int dxPx = 40;
        const auto dragEndPt = dragStartPt + juce::Point<int> (dxPx, 0);
        w->arrange.mouseDown (mouseAtComp (w->arrange, dragStartPt));
        w->arrange.mouseDrag (mouseAtComp (w->arrange, dragEndPt));
        w->arrange.mouseUp (mouseAtComp (w->arrange, dragEndPt));

        const juce::int64 moved0 = w->session.tracks[0]->clips[0].start;
        const juce::int64 moved1 = w->session.tracks[1]->clips[0].start;
        test::check (moved0 > 0 && moved1 - moved0 == 24000,
                     "group drag shifts all selected clips by the same delta preserving offset");
        test::check (w->editor.canUndo() && w->editor.undo()
                     && w->session.tracks[0]->clips[0].start == 0
                     && w->session.tracks[1]->clips[0].start == 24000,
                     "undo restores all group-moved clips in one undo step");

        // 4) Multi-clip copy & paste preserves relative sample & track offsets in one undo step
        w->refreshNow();
        w->arrange.clearSelection();
        w->arrange.mouseDown (mouseAtComp (w->arrange, w->arrange.clipBounds ({ 1, 0 }).getCentre()));
        w->arrange.mouseUp (mouseAtComp (w->arrange, w->arrange.clipBounds ({ 1, 0 }).getCentre()));
        w->arrange.mouseDown (mouseAtComp (w->arrange, w->arrange.clipBounds ({ 0, 1 }).getCentre(), juce::ModifierKeys::shiftModifier));
        w->arrange.mouseUp (mouseAtComp (w->arrange, w->arrange.clipBounds ({ 0, 1 }).getCentre(), juce::ModifierKeys::shiftModifier));
        test::check (w->arrange.selectedCount() == 2, "selected (1,0) at 24000 and (0,1) at 48000");

        w->keyPressed (juce::KeyPress ('c', cmd(), 'c'));
        test::check (w->editor.hasClipboard() && w->editor.clipboardCount() == 2 && w->editor.clipboardTrack() == 0,
                     "Cmd+C copies multiple clips with lowest track index 0");
        w->seek (96000);
        w->arrange.playhead = 96000.0;
        w->keyPressed (juce::KeyPress ('v', cmd(), 'v'));
        test::check (w->session.tracks[0]->clips.size() == 3
                     && w->session.tracks[1]->clips.size() == 2
                     && w->session.tracks[1]->clips[1].start == 96000
                     && w->session.tracks[0]->clips[2].start == 120000
                     && w->arrange.selectedCount() == 2,
                     "Cmd+V pastes multiple clips preserving relative sampleOffset (24000) and trackOffset");
        test::check (w->editor.undo()
                     && w->session.tracks[0]->clips.size() == 2
                     && w->session.tracks[1]->clips.size() == 1,
                     "undo removes all pasted clips in one undo step");

        // 5) Cmd+A selects all clips; Delete removes all selected clips in one undo step, and undo() restores all
        w->keyPressed (juce::KeyPress ('a', cmd(), 'a'));
        test::check (w->arrange.selectedCount() == 3, "Cmd+A selects all clips in ArrangeView");
        w->keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));
        test::check (w->session.tracks[0]->clips.empty()
                     && w->session.tracks[1]->clips.empty()
                     && w->arrange.selectedCount() == 0,
                     "Delete removes all selected clips and clears selection");
        test::check (w->editor.undo()
                     && w->session.tracks[0]->clips.size() == 2
                     && w->session.tracks[1]->clips.size() == 1,
                     "undo restores all multi-deleted clips in one undo step");

        // Multi-clip cut also works in one undo step
        w->keyPressed (juce::KeyPress ('a', cmd(), 'a'));
        w->keyPressed (juce::KeyPress ('x', cmd(), 'x'));
        test::check (w->session.tracks[0]->clips.empty()
                     && w->session.tracks[1]->clips.empty()
                     && w->editor.clipboardCount() == 3,
                     "Cmd+X cuts all selected clips");
        test::check (w->editor.undo()
                     && w->session.tracks[0]->clips.size() == 2
                     && w->session.tracks[1]->clips.size() == 1,
                     "undo restores all multi-cut clips in one undo step");

        w.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
    }
}
