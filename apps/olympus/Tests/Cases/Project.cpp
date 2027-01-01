// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The project file: writing, reading, older versions, damage and missing audio.

#include "../Support.h"

void projectChecks()
{
    std::printf ("[6] Project file: settings, relative paths, missing plugin, missing audio\n");
    juce::String err;
    const auto dir = tempFolder().getChildFile ("proj");
    dir.createDirectory();
    const auto audio = makeWav ("proj/vox.wav", 48000.0, 2, 24000, 0.5f, 220.0);
    {
        Session s;
        test::addTestPlugins (s.catalog);
        s.addTrack (audio, "Vox", err);
        s.addPlugin (0, "test gain", -1, err);
        s.addPlugin (0, "test delay", -1, err);
        setGain (s, 0, 0, -9.0);
        s.tracks[0]->gainDb = -3.0f;
        s.tracks[0]->solo = true;
        s.tracks[0]->chain[1]->bypass = true;
        test::check (s.save (dir.getChildFile ("song.olympus"), err), "saves");
        test::check (! s.dirty && s.name == "song", "saving clears the unsaved mark");
    }
    {
        Session s;
        test::addTestPlugins (s.catalog);
        test::check (s.load (dir.getChildFile ("song.olympus"), err), "loads: " + err);
        test::check (s.tracks.size() == 1 && s.tracks[0]->name == "Vox" && s.tracks[0]->chain.size() == 2, "the track and its chain are back");
        test::check (std::abs (gainOf (s, 0, 0) + 9.0) < 0.01, test::fmt ("a plugin's settings are back (%.2f dB)", gainOf (s, 0, 0)));
        test::check (std::abs (s.tracks[0]->gainDb + 3.0f) < 1e-6f && s.tracks[0]->solo && s.tracks[0]->chain[1]->bypass, "fader, solo and bypass are back");
        test::check (s.warnings.isEmpty(), "nothing to warn about");
    }
    {
        // the window follows a slow load: one "before" and one "after" per saved plugin, the after with its time
        Session s;
        test::addTestPlugins (s.catalog);
        std::vector<Session::LoadProgress> seen;
        s.onLoadProgress = [&seen] (const Session::LoadProgress& p) { seen.push_back (p); };
        test::check (s.load (dir.getChildFile ("song.olympus"), err), "loads with a progress listener: " + err);
        int before = 0, after = 0;
        for (const auto& p : seen) { if (p.ms < 0.0) ++before; else ++after; }
        test::check (before == 2 && after == 2 && seen.back().done == 2 && seen.back().total == 2 && seen.back().ms >= 0.0,
                     test::fmt ("a load reports each plugin before and after (%d, %d)", before, after));
    }
    // the folder is moved: the relative path still finds the audio
    const auto moved = tempFolder().getChildFile ("proj-moved");
    dir.copyDirectoryTo (moved);
    dir.deleteRecursively();
    {
        Session s;
        test::addTestPlugins (s.catalog);
        test::check (s.load (moved.getChildFile ("song.olympus"), err) && s.tracks[0]->length() == 24000, "the project and its audio can be moved together");
    }
    // a machine without the plugin
    {
        Session s; // no plugins known
        test::check (s.load (moved.getChildFile ("song.olympus"), err), "a project opens without its plugins");
        test::check (s.warnings.size() == 2 && s.tracks[0]->chain.size() == 2 && s.tracks[0]->chain[0]->instance == nullptr, "each missing plugin is a warning and stays in the chain");
        test::check (s.save (moved.getChildFile ("again.olympus"), err), "and it saves again");
        Session t;
        test::addTestPlugins (t.catalog);
        t.load (moved.getChildFile ("again.olympus"), err);
        test::check (std::abs (gainOf (t, 0, 0) + 9.0) < 0.01, "the missing plugin's settings were kept through the save");
    }
    // the audio is gone
    moved.getChildFile ("vox.wav").deleteFile();
    {
        Session s;
        test::addTestPlugins (s.catalog);
        test::check (s.load (moved.getChildFile ("song.olympus"), err) && s.tracks.size() == 1 && s.tracks[0]->length() == 24000 && s.tracks[0]->clips[0].audio == nullptr && s.warnings.size() == 1,
                 "missing audio: the track and its clip stay, silent, with a warning");
    }
    {
        Session s;
        moved.getChildFile ("bad.olympus").replaceWithText ("<nonsense/>");
        test::check (! s.load (moved.getChildFile ("bad.olympus"), err) && err.isNotEmpty(), "a file that is not a project is refused");
    }
}

void projectV2Checks()
{
    std::printf ("[14] Project file v2: clips, markers, tempo, loop, pan and the view settings come back\n");
    juce::String err;
    const auto dir = tempFolder().getChildFile ("rt");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto wav = makeWav ("rt/clip.wav", 48000.0, 2, 48000, 0.5f, 330.0);
    const auto file = dir.getChildFile ("song.olympus");
    {
        Session s;
        s.addTrack (wav, "Vox", err);
        s.addClip (0, wav, 12000, err);
        auto& clip = s.tracks[0]->clips[1];
        clip.offset = 1000;
        clip.length = 5000;
        clip.gainDb = -3.0f;
        clip.fadeIn = 50;
        clip.fadeOut = 400;
        s.tracks[0]->pan = 0.25f;
        s.tracks[0]->gainDb = -2.0f;
        s.tracks[0]->solo = true;
        s.addEmptyTrack ("Empty");
        s.addMarker ("Chorus", 96000);
        s.addMarker ("Intro", 0);
        s.tempo.setTempo (4.0, 140.0);
        s.tempo.setSignature (3, 4);
        s.loopStart = 1000;
        s.loopEnd = 30000;
        s.loopOn = true;
        s.metronomeOn = true;
        s.snapOn = false;
        s.grid = Grid::Eighth;
        s.masterDb = -2.5f;
        test::check (s.save (file, err), "a project with clips, markers and a tempo is saved");
    }
    Session s;
    test::check (s.load (file, err), "and loads: " + err);
    test::check (s.warnings.isEmpty() && s.tracks.size() == 2 && s.tracks[0]->clips.size() == 2 && s.tracks[1]->name == "Empty" && s.tracks[1]->clips.empty(),
                 "tracks, clips and an empty track are back");
    const auto& clip = s.tracks[0]->clips[1];
    test::check (clip.start == 12000 && clip.offset == 1000 && clip.length == 5000 && close (clip.gainDb, -3.0) && clip.fadeIn == 50 && clip.fadeOut == 400 && clip.audio != nullptr,
                 "a clip keeps its place, its part of the file, its gain and fades");
    test::check (s.tracks[0]->clips[0].audio.get() == clip.audio.get(), "two clips of one file share the buffer again");
    test::check (close (s.tracks[0]->pan, 0.25) && close (s.tracks[0]->gainDb, -2.0) && s.tracks[0]->solo, "pan, fader and solo are back");
    test::check (s.markers.size() == 2 && s.markers[0].name == "Intro" && s.markers[1].name == "Chorus" && s.markers[1].start == 96000, "markers are back, in order");
    test::check (s.tempo.points.size() == 2 && close (s.tempo.points[1].beat, 4.0) && close (s.tempo.points[1].bpm, 140.0) && s.tempo.meters.front().numerator == 3 && s.tempo.meters.front().denominator == 4,
                 "the tempo points and the time signature are back");
    test::check (s.loopStart == 1000 && s.loopEnd == 30000 && s.loopOn && s.metronomeOn && ! s.snapOn && s.grid == Grid::Eighth && close (s.masterDb, -2.5),
                 "the loop, the metronome, snap, the grid and the master are back");
    test::check (close (s.sampleRate, 48000.0) && close (s.tempo.sampleRate, 48000.0), "the rate is kept, and the tempo has it too");
}

void legacyChecks()
{
    std::printf ("[15] Project file v1: a track with one file loads as one clip\n");
    juce::String err;
    const auto dir = tempFolder().getChildFile ("v1");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto wav = makeWav ("v1/old.wav", 48000.0, 2, 24000, 0.5f, 220.0);
    const auto old = dir.getChildFile ("old.olympus");
    old.replaceWithText ("<OlympusProject version=\"1\" name=\"old\" sampleRate=\"48000\">"
                         "<Track name=\"Old\" file=\"old.wav\" path=\"" + wav.getFullPathName() + "\" gainDb=\"-2\" mute=\"0\" solo=\"0\">"
                         "<Slot plugin=\"Test Gain\" bypass=\"0\" state=\"\"/></Track></OlympusProject>");
    Session s;
    test::addTestPlugins (s.catalog);
    test::check (s.load (old, err), "a version 1 project loads: " + err);
    test::check (s.tracks.size() == 1 && s.tracks[0]->clips.size() == 1, "its track has one clip");
    const auto& clip = s.tracks[0]->clips[0];
    test::check (clip.start == 0 && clip.offset == 0 && clip.length == 24000 && clip.audio != nullptr && clip.file == wav,
                 "the clip covers the whole file, from sample 0");
    test::check (close (s.tracks[0]->gainDb, -2.0) && s.tracks[0]->chain.size() == 1 && s.warnings.isEmpty(), "the fader and the chain are read as before");
    test::check (s.save (dir.getChildFile ("new.olympus"), err), "and it is saved as version 4");
}

void missingAudioChecks()
{
    std::printf ("[16] A missing audio file keeps its clip through save and load\n");
    juce::String err;
    const auto dir = tempFolder().getChildFile ("gone");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto wav = makeWav ("gone/g.wav", 48000.0, 2, 12000, 0.5f, 220.0);
    {
        Session s;
        s.addTrack (wav, "G", err);
        s.tracks[0]->clips[0].start = 3000;
        s.tracks[0]->clips[0].gainDb = -4.0f;
        test::check (s.save (dir.getChildFile ("gone.olympus"), err), "saved while the audio is there");
    }
    wav.deleteFile();
    Session s;
    test::check (s.load (dir.getChildFile ("gone.olympus"), err) && s.tracks.size() == 1 && s.tracks[0]->clips.size() == 1, "the project opens without its audio");
    const auto& clip = s.tracks[0]->clips[0];
    test::check (clip.audio == nullptr && clip.length == 12000 && clip.start == 3000 && s.warnings.size() == 1, "the clip stays, silent, with its length and a warning");
    test::check (s.save (dir.getChildFile ("again.olympus"), err), "and saves again");
    Session t;
    test::check (t.load (dir.getChildFile ("again.olympus"), err), "which loads");
    const auto& back = t.tracks[0]->clips[0];
    test::check (back.audio == nullptr && back.length == 12000 && back.start == 3000 && close (back.gainDb, -4.0) && back.file == wav,
                 "with the same place, length, gain and file");
}

// [49] R3.15: readClip path resolution, NaN/Inf/fade/loopOn guards in load(), and readAudio invalid sampleRate/length checks.
void projectValidationChecks()
{
    std::printf ("[49] Project validation: readClip paths, NaN/Inf/fade/loopOn on load, and readAudio sampleRate/length checks\n");
    {
        // a project saved before any device or file gave it a rate (the server's own empty project) opens without a word
        const auto f = tempFolder().getChildFile ("no-rate.olympus");
        Session empty, back, odd;
        juce::String err;
        test::check (empty.save (f, err) && back.load (f, err) && back.warnings.isEmpty() && ! (back.sampleRate > 0.0), "an empty project without a rate opens with no warning: " + err + back.warnings.joinIntoString ("; "));
        f.replaceWithText (f.loadFileAsString().replace ("sampleRate=\"0.0\"", "sampleRate=\"12\""));
        test::check (odd.load (f, err) && odd.warnings.joinIntoString ("; ").contains ("saved sample rate '12'"), "... and a rate no device runs at is still said: " + odd.warnings.joinIntoString ("; "));
    }
    const auto dir = tempFolder().getChildFile ("proj-val");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto wav = makeWav ("proj-val/rel.wav", 48000.0, 2, 4800, 0.5f, 440.0);
    const auto otherWav = makeWav ("proj-val/other.wav", 48000.0, 2, 4800, 0.5f, 220.0);
    juce::String err;

    // A: readClip path resolution
    {
        const auto p = dir.getChildFile ("paths.olympus");
        p.replaceWithText ("<OlympusProject version=\"2\" sampleRate=\"48000\">"
                           "<Track name=\"T1\">"
                           "<Clip name=\"c1\" file=\"missing.wav\" path=\"\" start=\"0\" offset=\"0\" length=\"1000\"/>"
                           "<Clip name=\"c2\" file=\"missing2.wav\" path=\"sub/rel.wav\" start=\"0\" offset=\"0\" length=\"1000\"/>"
                           "<Clip name=\"c3\" file=\"\" path=\"\" start=\"0\" offset=\"0\" length=\"1000\"/>"
                           "<Clip name=\"c4\" file=\"rel.wav\" path=\"/no/such/file.wav\" start=\"0\" offset=\"0\" length=\"1000\"/>"
                           "<Clip name=\"c5\" file=\"missing.wav\" path=\"" + otherWav.getFullPathName().replace ("\"", "&quot;") + "\" start=\"0\" offset=\"0\" length=\"1000\"/>"
                           "</Track></OlympusProject>");
        Session s;
        test::check (s.load (p, err) && s.tracks.size() == 1 && s.tracks[0]->clips.size() == 5, "paths project loads");
        const auto& clips = s.tracks[0]->clips;
        test::check (clips[0].file == dir.getChildFile ("missing.wav"), "empty path attribute preserves relative file");
        test::check (clips[1].file == dir.getChildFile ("missing2.wav"), "non-absolute path attribute preserves relative file");
        test::check (clips[2].file == juce::File(), "both file and path empty gives empty juce::File()");
        test::check (clips[3].file == wav && clips[3].audio != nullptr, "existing relative file wins over missing path");
        test::check (clips[4].file == otherWav && clips[4].audio != nullptr, "existing absolute path used when relative is missing");
        test::check (s.save (dir.getChildFile ("paths-resaved.olympus"), err), "resave succeeds");
    }

    // B + C + D: NaN/Inf, fades, extreme rate, loopOn
    {
        const auto p = dir.getChildFile ("nan.olympus");
        p.replaceWithText ("<OlympusProject version=\"2\" sampleRate=\"nan\" masterDb=\"nan\" loopStart=\"1000\" loopEnd=\"1000\" loopOn=\"1\">"
                           "<Tempo beat=\"nan\" bpm=\"140\"/>"
                           "<Tempo beat=\"4\" bpm=\"nan\"/>"
                           "<Track name=\"T1\" gainDb=\"nan\" pan=\"inf\">"
                           "<Clip name=\"c1\" file=\"rel.wav\" path=\"\" start=\"0\" offset=\"0\" length=\"4800\" gainDb=\"nan\" fadeIn=\"10000\" fadeOut=\"10000\"/>"
                           "<Clip name=\"c2\" file=\"rel.wav\" path=\"\" start=\"0\" offset=\"0\" length=\"4800\" gainDb=\"0\" fadeIn=\"3000\" fadeOut=\"3000\"/>"
                           "<Clip name=\"c3\" file=\"gone.wav\" path=\"\" start=\"0\" offset=\"0\" length=\"1000\" fadeIn=\"800\" fadeOut=\"800\"/>"
                           "</Track></OlympusProject>");
        Session s;
        test::check (s.load (p, err) && s.tracks.size() == 1 && s.tracks[0]->clips.size() == 3, "NaN project loads cleanly");
        test::check (std::isfinite (s.sampleRate) && std::abs (s.sampleRate - 48000.0) < 0.5, "NaN sampleRate recovers from valid clip rate");
        test::check (std::isfinite (s.masterDb) && s.masterDb == 0.0f, "NaN masterDb falls back to 0.0f");
        test::check (std::isfinite (s.tracks[0]->gainDb) && s.tracks[0]->gainDb == 0.0f
                         && std::isfinite (s.tracks[0]->pan) && s.tracks[0]->pan == 0.0f,
                     "NaN/Inf track gainDb and pan fall back to 0.0f");
        test::check (s.tempo.points.size() == 1 && s.tempo.points[0].beat == 0.0 && s.tempo.points[0].bpm == 120.0,
                     "NaN Tempo entries are dropped and default 120 bpm remains");
        const auto& clips = s.tracks[0]->clips;
        test::check (std::isfinite (clips[0].gainDb) && clips[0].gainDb == 0.0f
                         && clips[0].fadeIn == 4800 && clips[0].fadeOut == 0,
                     "NaN clip gainDb falls back to 0 and oversized fadeIn/fadeOut clamp to length");
        test::check (clips[1].fadeIn == 3000 && clips[1].fadeOut == 1800, "fadeIn + fadeOut clamped to <= length");
        test::check (clips[2].length == 1000 && clips[2].fadeIn == 800 && clips[2].fadeOut == 200, "missing clip fadeIn + fadeOut clamped to length");
        test::check (! s.loopOn, "loopOn disabled when loopEnd <= loopStart");

        // Extreme rate + valid loopOn + loopStart > loopEnd
        const auto p2 = dir.getChildFile ("extreme.olympus");
        p2.replaceWithText ("<OlympusProject version=\"2\" sampleRate=\"1e20\" masterDb=\"18\" loopStart=\"2000\" loopEnd=\"1000\" loopOn=\"1\">"
                            "<Track name=\"T\"><Clip name=\"m\" file=\"gone.wav\" path=\"\" start=\"0\" offset=\"0\" length=\"1000\"/></Track>"
                            "</OlympusProject>");
        Session s2;
        test::check (s2.load (p2, err) && s2.sampleRate == 0.0 && s2.tracks[0]->clips[0].length == 1000 && ! s2.loopOn
                         && std::abs (s2.masterDb - 12.0f) < 1e-4f
                         && s2.warnings.joinIntoString ("\n").contains ("+12 dB") && s2.warnings.joinIntoString ("\n").contains ("1e20"),
                     "extreme rate is unknown with its value in the warnings, missing clip safe, loopEnd < loopStart clears loopOn, masterDb > 12 warns");

        const auto p3 = dir.getChildFile ("goodloop.olympus");
        p3.replaceWithText ("<OlympusProject version=\"2\" sampleRate=\"48000\" loopStart=\"1000\" loopEnd=\"2000\" loopOn=\"1\"/>");
        Session s3;
        test::check (s3.load (p3, err) && s3.loopOn, "valid loopStart < loopEnd keeps loopOn");
    }

    // E: readAudio validation (0 sample rate, 0 length, truncated-payload WAV/AIFF, and tiny valid WAV)
    {
        const auto zeroRate = writeRawWav ("proj-val/zero-rate.wav", 0, 16);
        const auto zeroLen = writeRawWav ("proj-val/zero-len.wav", 48000, 0);
        const auto spoof50M = writeRawWav ("proj-val/spoof-50m.wav", 48000, 200000000, 0);
        const auto spoof100 = writeRawWav ("proj-val/spoof-100.wav", 48000, 100, 0);
        const auto partialTrunc = writeRawWav ("proj-val/partial-trunc.wav", 48000, 4000, 100);
        const auto truncAiff = writeTruncatedAiff ("proj-val/trunc.aif", 50000000);
        const auto tinyValid = writeRawWav ("proj-val/tiny-valid.wav", 48000, 4, 4);
        Session s;
        test::check (! s.addTrack (zeroRate, "ZR", err) && err.isNotEmpty(), "readAudio rejects 0 sample rate WAV: " + err);
        test::check (! s.addTrack (zeroLen, "ZL", err) && err.isNotEmpty(), "readAudio rejects 0-sample WAV: " + err);
        test::check (! s.addTrack (spoof50M, "S50M", err) && err.isNotEmpty(), "readAudio rejects 44-byte WAV claiming 200MB payload: " + err);
        test::check (! s.addTrack (spoof100, "S100", err) && err.isNotEmpty(), "readAudio rejects 44-byte WAV claiming 100B payload: " + err);
        test::check (! s.addTrack (partialTrunc, "PT", err) && err.isNotEmpty(), "readAudio rejects partially truncated WAV: " + err);
        test::check (! s.addTrack (truncAiff, "AIFF", err) && err.isNotEmpty(), "readAudio rejects truncated AIFF: " + err);
        test::check (s.addTrack (tinyValid, "Tiny", err) && s.tracks.size() == 1 && s.tracks[0]->clips[0].length == 1,
                     "readAudio still loads a tiny valid 1-sample WAV");
    }

    // F: missing clip BEFORE a valid clip when sampleRate="nan" or omitted, and missing-only project with omitted sampleRate
    {
        const auto pNan = dir.getChildFile ("missing-first-nan.olympus");
        pNan.replaceWithText ("<OlympusProject version=\"2\" sampleRate=\"nan\">"
                              "<Track name=\"T1\">"
                              "<Clip name=\"m\" file=\"does_not_exist.wav\" path=\"\" start=\"0\" offset=\"0\" length=\"48000\" fadeIn=\"500\" fadeOut=\"500\"/>"
                              "<Clip name=\"ok\" file=\"rel.wav\" path=\"\" start=\"48000\" offset=\"0\" length=\"4800\"/>"
                              "</Track></OlympusProject>");
        Session sNan;
        test::check (sNan.load (pNan, err) && std::abs (sNan.sampleRate - 48000.0) < 0.5
                         && sNan.tracks.size() == 1 && sNan.tracks[0]->clips.size() == 2
                         && sNan.tracks[0]->clips[0].audio == nullptr
                         && sNan.tracks[0]->clips[0].length == 48000
                         && sNan.tracks[0]->clips[0].fadeIn == 500 && sNan.tracks[0]->clips[0].fadeOut == 500,
                     "missing clip before valid clip with sampleRate=nan keeps saved length and fades");

        const auto pOmit = dir.getChildFile ("missing-first-omit.olympus");
        pOmit.replaceWithText ("<OlympusProject version=\"2\">"
                               "<Track name=\"T1\">"
                               "<Clip name=\"m\" file=\"does_not_exist.wav\" path=\"\" start=\"0\" offset=\"0\" length=\"48000\" fadeIn=\"500\" fadeOut=\"500\"/>"
                               "<Clip name=\"ok\" file=\"rel.wav\" path=\"\" start=\"48000\" offset=\"0\" length=\"4800\"/>"
                               "</Track></OlympusProject>");
        Session sOmit;
        test::check (sOmit.load (pOmit, err) && std::abs (sOmit.sampleRate - 48000.0) < 0.5
                         && sOmit.tracks[0]->clips[0].length == 48000
                         && sOmit.tracks[0]->clips[0].fadeIn == 500 && sOmit.tracks[0]->clips[0].fadeOut == 500,
                     "missing clip before valid clip with omitted sampleRate keeps saved length and fades");

        const auto pOnly = dir.getChildFile ("missing-only-omit.olympus");
        pOnly.replaceWithText ("<OlympusProject version=\"2\">"
                               "<Track name=\"T1\">"
                               "<Clip name=\"m1\" file=\"missing1.wav\" path=\"\" start=\"0\" offset=\"0\" length=\"48000\" fadeIn=\"500\" fadeOut=\"500\"/>"
                               "<Clip name=\"m2\" file=\"missing2.wav\" path=\"\" start=\"48000\" offset=\"0\" length=\"2000000000\" fadeIn=\"400000000\" fadeOut=\"400000000\"/>"
                               "</Track></OlympusProject>");
        Session sOnly;
        const juce::int64 cap48k = (juce::int64) (48000.0 * 3600.0 * 2.0);
        test::check (sOnly.load (pOnly, err) && sOnly.tracks.size() == 1 && sOnly.tracks[0]->clips.size() == 2
                         && sOnly.tracks[0]->clips[0].length == 48000
                         && sOnly.tracks[0]->clips[0].fadeIn == 500 && sOnly.tracks[0]->clips[0].fadeOut == 500
                         && sOnly.tracks[0]->clips[1].length == cap48k
                         && sOnly.tracks[0]->clips[1].fadeIn == cap48k && sOnly.tracks[0]->clips[1].fadeOut == 0,
                     "missing-only project with omitted sampleRate preserves 48000 and caps oversized clip at 2h");
    }
    dir.deleteRecursively();
}

void delayRingAndRelativePathChecks()
{
    std::printf ("[53] Track::mainDelay cleared on prepareLocked() and clearDelayRings(), and MCP relative paths\n");
    const auto dir = tempFolder().getChildFile ("delay-clear");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto wav = makeWav ("delay-clear/tone.wav", 48000.0, 2, 4800, 0.5f, 440.0);

    Session s;
    test::addTestPlugins (s.catalog);
    juce::String err;
    test::check (s.addTrack (wav, "Dry", err) && s.addTrack (wav, "Latent", err), "added Dry and Latent tracks");
    test::check (s.setChain (1, { "Test Delay" }, err), "added Test Delay to Latent track");
    s.prepare (false);
    test::check (s.tracks[0]->mainDelay.delay() > 0, "Dry track has non-zero latency compensation delay");

    juce::AudioBuffer<float> block (2, 32);
    s.processBlock (block, 0);
    test::check (s.tracks[0]->delayDirty && s.tracks[0]->mainDelay.position() > 0
                     && s.tracks[0]->mainDelay.samples().getMagnitude (0, 0, s.tracks[0]->mainDelay.delay()) > 0.0f,
                 "processBlock populates Dry mainDelay and advances delayPos");

    s.clearDelayRings();
    test::check (! s.tracks[0]->delayDirty && s.tracks[0]->mainDelay.position() == 0
                     && s.tracks[0]->mainDelay.samples().getMagnitude (0, 0, s.tracks[0]->mainDelay.delay()) == 0.0f
                     && s.tracks[0]->mainDelay.samples().getMagnitude (1, 0, s.tracks[0]->mainDelay.delay()) == 0.0f,
                 "clearDelayRings() zeroes mainDelay and resets delayPos and delayDirty");

    s.processBlock (block, 32);
    test::check (s.tracks[0]->delayDirty && s.tracks[0]->mainDelay.position() > 0
                     && s.tracks[0]->mainDelay.samples().getMagnitude (0, 0, s.tracks[0]->mainDelay.delay()) > 0.0f,
                 "second processBlock repopulates Dry mainDelay");

    s.prepare (false);
    test::check (! s.tracks[0]->delayDirty && s.tracks[0]->mainDelay.position() == 0
                     && s.tracks[0]->mainDelay.samples().getMagnitude (0, 0, s.tracks[0]->mainDelay.delay()) == 0.0f
                     && s.tracks[0]->mainDelay.samples().getMagnitude (1, 0, s.tracks[0]->mainDelay.delay()) == 0.0f,
                 "prepare() / prepareLocked() zeroes mainDelay and resets delayPos and delayDirty");

    // Relative path handling in McpServer (must not hit juce::File relative path assertion)
    Session mcpSession;
    McpServer server (mcpSession);
    const auto relWav = wav.getRelativePathFrom (juce::File::getCurrentWorkingDirectory()).replace ("\\", "\\\\");
    const auto rAdd = toolCall (server, "add_track", "{\"file\":\"" + relWav + "\",\"name\":\"Rel\"}");
    test::check (! (bool) rAdd["isError"] && mcpSession.tracks.size() == 1 && ! mcpSession.tracks[0]->clips.empty(),
                 "McpServer add_track resolves relative file path safely");
    const auto rHugeSec = toolCall (server, "add_clip", "{\"track\":0,\"file\":\"" + relWav + "\",\"start_seconds\":1e20}");
    test::check ((bool) rHugeSec["isError"], "McpServer samplesOf rejects huge finite seconds");
    const auto rHugeBeat = toolCall (server, "add_clip", "{\"track\":0,\"file\":\"" + relWav + "\",\"start_beats\":1e20}");
    test::check ((bool) rHugeBeat["isError"], "McpServer samplesOf rejects huge finite beats");
    juce::AudioBuffer<float> tiny (1, 128);
    tiny.clear();
    const auto nanRes = analyze::analyzeBuffer (tiny, 48000.0, "modern_pop", std::numeric_limits<double>::quiet_NaN());
    test::check (std::isfinite (nanRes.targetLufs) && std::abs (nanRes.targetLufs - (-14.0)) < 1e-9,
                 "analyzeBuffer defaults non-finite targetLufs to -14.0");

    dir.deleteRecursively();
}

// [55] What a project must not be able to give the timeline: a saved rate that is not a rate, a track gain over the fader, two fades that
// overlap when the rate is adopted, a position that would overflow when it is scaled, and a plugin whose state changes its buses.
void projectBoundsChecks()
{
    std::printf ("[55] Project bounds: the saved rate band, the track gain range, the fades and positions a rate change scales, the state before the bus check\n");
    const auto dir = tempFolder().getChildFile ("bounds");
    dir.deleteRecursively();
    dir.createDirectory();
    juce::String err;

    // A: a saved rate outside the rates a device runs at is unknown, with a warning naming what was saved
    // (heap-allocated so the 16 Sessions in this function do not blow the macOS main-thread stack limit in Release)
    {
        const auto makeSession = [] { return std::make_unique<Session>(); };
        const auto write = [dir] (const char* name, const char* savedRate)
        {
            const auto file = dir.getChildFile (name);
            file.replaceWithText (juce::String ("<OlympusProject version=\"2\" sampleRate=\"") + savedRate + "\"/>");
            return file;
        };
        auto hi = makeSession();
        test::check (hi->load (write ("rate-high.olympus", "1e20"), err) && hi->sampleRate == 0.0
                         && hi->warnings.size() == 1 && hi->warnings[0].contains ("1e20"),
                     "a saved rate above the band is unknown, with a warning naming the value");
        auto lo = makeSession();
        test::check (lo->load (write ("rate-low.olympus", "4000"), err) && lo->sampleRate == 0.0
                         && lo->warnings.size() == 1 && lo->warnings[0].contains ("4000"),
                     "a saved rate below the band is unknown, with a warning naming the value");
        auto neg = makeSession();
        test::check (neg->load (write ("rate-zero.olympus", "0"), err) && neg->sampleRate == 0.0 && neg->warnings.isEmpty(),
                     "the saved 0, the rate the app itself does not know yet, stays unknown in silence");
        auto off = makeSession();
        test::check (off->load (write ("rate-minus.olympus", "-48000"), err) && off->sampleRate == 0.0
                         && off->warnings.size() == 1 && off->warnings[0].contains ("-48000"),
                     "a saved rate below zero is unknown, with a warning naming the value");
        auto junk = makeSession();
        test::check (junk->load (write ("rate-abc.olympus", "abc"), err) && junk->sampleRate == 0.0
                         && junk->warnings.size() == 1 && junk->warnings[0].contains ("abc"),
                     "saved text that is not a number at all is unknown, with a warning naming the text as it was saved");
        const auto noneFile = dir.getChildFile ("rate-none.olympus");
        noneFile.replaceWithText ("<OlympusProject version=\"2\"/>");
        auto none = makeSession();
        test::check (none->load (noneFile, err) && none->sampleRate == 0.0 && none->warnings.isEmpty(),
                     "no saved rate attribute at all stays unknown in silence, like the saved 0");
        auto edge = makeSession();
        test::check (edge->load (write ("rate-8k.olympus", "8000"), err) && std::abs (edge->sampleRate - 8000.0) < 0.5 && edge->warnings.isEmpty(),
                     "the bottom of the band, 8 kHz, loads as the rate it is");
        auto top = makeSession();
        test::check (top->load (write ("rate-768k.olympus", "768000"), err) && std::abs (top->sampleRate - 768000.0) < 0.5 && top->warnings.isEmpty(),
                     "and the top, 768 kHz");
    }

    // B: a track gain is clamped to the fader's range, -100..+12, and a clamp is said
    {
        const auto file = dir.getChildFile ("gain.olympus");
        file.replaceWithText ("<OlympusProject version=\"2\" sampleRate=\"48000\">"
                              "<Track name=\"Loud\" gainDb=\"20\"/>"
                              "<Track name=\"Mid\" gainDb=\"6\"/>"
                              "<Track name=\"Gone\" gainDb=\"-500\"/>"
                              "</OlympusProject>");
        auto sp = std::make_unique<Session>();
        auto& s = *sp;
        test::check (s.load (file, err) && s.tracks.size() == 3, "the project with three faders loads");
        test::check (close (s.tracks[0]->gainDb, 12.0) && s.warnings.size() == 1 && s.warnings[0].contains ("Loud")
                         && s.warnings[0].contains ("+12 dB"),
                     "a saved +20 dB becomes +12, what the fader shows, with the track named in the warning");
        test::check (close (s.tracks[1]->gainDb, 6.0), "a gain inside the range is kept");
        test::check (close (s.tracks[2]->gainDb, -100.0), "and the bottom of the fader is kept too");
    }

    // C: the two fades never overlap, before or after a rate is adopted
    {
        const auto file = dir.getChildFile ("fades.olympus");
        file.replaceWithText ("<OlympusProject version=\"2\" sampleRate=\"96000\">"
                              "<Track name=\"T\"><Clip name=\"c\" file=\"gone.wav\" path=\"\" start=\"0\" offset=\"0\" length=\"6\" fadeIn=\"3\" fadeOut=\"3\"/></Track>"
                              "</OlympusProject>");
        auto sp = std::make_unique<Session>();
        auto& s = *sp;
        test::check (s.load (file, err) && s.tracks[0]->clips[0].fadeIn == 3 && s.tracks[0]->clips[0].fadeOut == 3,
                     "the fades fill the clip exactly at 96 kHz");
        test::check (s.adoptRate (48000.0, err), "the session takes half the rate");
        const auto& c = s.tracks[0]->clips[0];
        test::check (c.length == 3 && c.fadeIn == 2 && c.fadeOut == 1 && c.fadeIn + c.fadeOut <= c.length,
                    test::fmt ("the scaled fades still do not overlap the clip (%d + %d of %d)", (int) c.fadeIn, (int) c.fadeOut, (int) c.length));
    }

    // D: a position at the limit does not overflow when the rate is adopted
    {
        const auto tooBig = std::to_string ((juce::int64) 1 << 62); // past the limit, yet a number a project can hold
        const auto file = dir.getChildFile ("huge.olympus");
        file.replaceWithText (juce::String ("<OlympusProject version=\"2\" sampleRate=\"8000\" loopStart=\"") + tooBig + "\" loopEnd=\"0\" loopOn=\"0\">"
                              "<Marker name=\"End\" sample=\"" + tooBig + "\"/>"
                              "<Track name=\"T\"><Clip name=\"c\" file=\"gone.wav\" path=\"\" start=\"" + tooBig + "\" offset=\"0\" length=\"1000\"/></Track>"
                              "</OlympusProject>");
        auto sp = std::make_unique<Session>();
        auto& s = *sp;
        test::check (s.load (file, err) && s.tracks[0]->clips[0].start == kMaxSafeSample && s.markers[0].start == kMaxSafeSample
                         && s.loopStart == kMaxSafeSample,
                     "a position past the limit is loaded at the limit");
        test::check (s.adoptRate (48000.0, err), "the session takes a rate six times higher");
        test::check (s.tracks[0]->clips[0].start == kMaxSafeSample && s.markers[0].start == kMaxSafeSample
                         && s.loopStart == kMaxSafeSample,
                     "and scaling it six times lands on the limit, never past it and never below zero");
    }

    // E: a plugin the stereo check refuses when it is set up again is set up again all the same, and stays in its slot
    {
        auto sp = std::make_unique<Session>();
        auto& s = *sp;
        test::addLayoutPlugin (s.catalog);
        s.addEmptyTrack ("T");
        test::check (s.addPlugin (0, "test layout", -1, err), "a plugin whose own state can change its buses is on a track");
        auto* lay = dynamic_cast<test::StateLayoutPlugin*> (s.tracks[0]->chain[0]->instance.get());
        test::check (lay != nullptr && lay->preparedRate == 48000.0, "it is set up at 48 kHz, the rate a session with no device starts on");
        lay->goMono (true);
        test::check (s.adoptRate (96000.0, err) && lay->preparedRate == 96000.0 && s.tracks[0]->chain.size() == 1,
                     "at 96 kHz the plugin, which no longer runs stereo, is set up again rather than left with its resources released");
    }

    // F: the saved state goes on before the plugin is certified, so a state that changed its buses is seen by the check
    {
        const auto wav = makeWav ("bounds/tone.wav", 48000.0, 2, 4800, 0.5f, 440.0);
        const auto file = dir.getChildFile ("state.olympus");
        auto pp = std::make_unique<Session>();
        auto& p = *pp;
        test::addLayoutPlugin (p.catalog);
        test::check (p.addTrack (wav, "L", err) && p.setChain (0, { "test layout" }, err), "a stereo track with the plugin");
        auto* live = dynamic_cast<test::StateLayoutPlugin*> (p.tracks[0]->chain[0]->instance.get());
        test::check (live != nullptr && live->getTotalNumInputChannels() == 2, "as it is made it runs stereo");
        if (live != nullptr)
            live->goMono (true);
        test::check (p.save (file, err), "the project is saved with the state that says the plugin is mono");

        auto qp = std::make_unique<Session>();
        auto& q = *qp;
        test::addLayoutPlugin (q.catalog);
        test::check (q.load (file, err) && q.tracks[0]->chain.size() == 1, "the project loads");
        test::check (q.tracks[0]->chain[0]->instance == nullptr && q.tracks[0]->chain[0]->savedState.getSize() > 0
                         && q.warnings.joinIntoString ("\n").contains ("cannot run on a stereo track"),
                     "the plugin is refused as its state left it, kept unusable with that state, and the warning says why");
        const auto refused = q.describe() ["tracks"][0]["chain"][0];
        test::check (! (bool) refused["installed"] && refused["reason"].toString().contains ("cannot run in stereo")
                         && ! refused["reason"].toString().contains ("not installed"),
                     "describe() gives the refused slot a reason naming the layout, not a missing plugin");
        const auto notes = adviceFor (q);
        test::check (ui::hasNote (notes, "cannot run in stereo", ui::Severity::warning)
                         && ! ui::hasNote (notes, "not installed", ui::Severity::warning),
                     "the foot note says the installed plugin cannot run in stereo, not that a plugin is not installed");
    }

    dir.deleteRecursively();
}

void missingAudioRelinkChecks()
{
    std::printf ("[68] Missing audio rescan, findAudioFileByName, and relinkMissingAudio (with undo/redo)\n");
    const auto root = tempFolder().getChildFile ("relink-68");
    root.deleteRecursively();
    root.createDirectory();
    const auto projDir = root.getChildFile ("1 Project");
    const auto mastersDir = root.getChildFile ("2 Masters");
    const auto hiddenDir = root.getChildFile (".hidden");
    projDir.createDirectory();
    mastersDir.createDirectory();
    hiddenDir.createDirectory();

    const auto hiddenWav = makeWav ("relink-68/.hidden/secret.wav", 48000.0, 2, 4800, 0.4f, 440.0);
    const auto movedWav = makeWav ("relink-68/2 Masters/stem.wav", 48000.0, 2, 12000, 0.5f, 220.0);
    const auto shortWav = makeWav ("relink-68/2 Masters/short.wav", 48000.0, 2, 4000, 0.5f, 330.0);
    juce::ignoreUnused (hiddenWav);

    test::check (Session::findAudioFileByName ("secret.wav", root) == juce::File(),
                 "findAudioFileByName skips hidden directories");
    test::check (Session::findAudioFileByName ("stem.wav", root) == movedWav,
                 "findAudioFileByName finds moved WAV in sibling folder");
    test::check (Session::findAudioFileByName ("stem.wav", root, 0) == juce::File(),
                 "findAudioFileByName respects maxDepth=0");

    // Save a project referencing projDir/stem.wav, then delete it so it's missing on load
    const auto origWav = makeWav ("relink-68/1 Project/stem.wav", 48000.0, 2, 12000, 0.5f, 220.0);
    const auto projFile = projDir.getChildFile ("test.olympus");
    juce::String err;
    {
        Session s;
        test::check (s.addTrack (origWav, "Stem", err) >= 0, "added track with original wav");
        test::check (s.save (projFile, err), "saved project");
    }
    origWav.deleteFile();

    // Test Editor::relinkMissingAudio + undo/redo (including length clamping with shorter file)
    {
        Session s;
        test::check (s.load (projFile, err), "loaded project with missing audio");
        test::check (s.hasMissingAudio(), "hasMissingAudio is true after load");
        Editor ed (s);
        int relinked = 0;
        test::check (ed.relinkMissingAudio (origWav, shortWav, relinked, err) && relinked == 1,
                     "Editor::relinkMissingAudio relinks missing clip");
        test::check (! s.hasMissingAudio() && s.tracks[0]->clips[0].audio != nullptr
                     && s.tracks[0]->clips[0].file == shortWav
                     && s.tracks[0]->clips[0].length == 4000
                     && s.dirty,
                     "relinkMissingAudio updates file/audio, clamps length, marks dirty");
        test::check (ed.undo() && s.hasMissingAudio() && s.tracks[0]->clips[0].audio == nullptr
                     && s.tracks[0]->clips[0].length == 12000,
                     "undo restores missing audio clip state");
        test::check (ed.redo() && ! s.hasMissingAudio() && s.tracks[0]->clips[0].file == shortWav,
                     "redo reapplies relink");
    }

    // Test Editor::rescanMissingAudio finding movedWav in sibling folder "2 Masters/"
    {
        Session s;
        test::check (s.load (projFile, err), "loaded project for rescan test");
        Editor ed (s);
        const int count = ed.rescanMissingAudio (root, err);
        test::check (count == 1 && ! s.hasMissingAudio()
                     && s.tracks[0]->clips[0].file == movedWav
                     && s.tracks[0]->clips[0].audio != nullptr,
                     "Editor::rescanMissingAudio finds and relinks moved WAV in sibling folder");
        test::check (ed.undo() && s.hasMissingAudio(), "rescanMissingAudio undo restores missing state");
        test::check (ed.redo() && ! s.hasMissingAudio(), "rescanMissingAudio redo reapplies relink");
    }

    root.deleteRecursively();
}

// [78] Tempo ramps and several meters (the maths is in TempoTests.h): a plain project is still version 4, a ramp or a second meter is
// version 5 and loads as it was, a bad meter in a file is dropped with a warning, a MIDI file carries every ramp beat and every
// meter, and undo and redo take a meter and a ramp back.
void tempoProjectChecks()
{
    const auto dir = tempFolder().getChildFile ("tempo-ramps");
    dir.deleteRecursively();
    dir.createDirectory();
    juce::String err;
    const auto versionOf = [] (const juce::File& f)
    {
        const auto xml = juce::XmlDocument::parse (f);
        return xml != nullptr ? xml->getIntAttribute ("version", -1) : -1;
    };

    {
        Session s;
        s.adoptRate (48000.0, err);
        s.tempo.setTempo (8.0, 90.0);
        test::check (s.save (dir.getChildFile ("plain.olympus"), err) && versionOf (dir.getChildFile ("plain.olympus")) == 4,
                     "a project with one tempo and one meter is still saved as version 4: " + err);
    }

    const auto rampFile = dir.getChildFile ("ramp.olympus");
    {
        Session s;
        s.adoptRate (48000.0, err);
        s.tempo.setTempo (0.0, 60.0);
        s.tempo.setTempo (8.0, 120.0);
        s.tempo.setRamp (0, true);
        s.tempo.setMeter (3, 7, 8);
        test::check (s.save (rampFile, err) && versionOf (rampFile) == 5, "a ramp and a second meter are saved as version 5: " + err);
    }
    {
        Session s;
        test::check (s.load (rampFile, err) && s.warnings.isEmpty(), "the version 5 project loads: " + err + " warnings: " + s.warnings.joinIntoString ("; "));
        test::check (s.tempo.points.size() == 2 && s.tempo.points[0].ramp && ! s.tempo.points[1].ramp && std::abs (s.tempo.bpmAtBeat (4.0) - 90.0) < 1e-9,
                     "the ramp comes back: 60 to 120 over 8 beats, 90 at beat 4");
        test::check (s.tempo.meters.size() == 2 && s.tempo.meters[0].numerator == 4 && s.tempo.meters[1].bar == 3
                         && s.tempo.meters[1].numerator == 7 && s.tempo.meters[1].denominator == 8,
                     "the second meter comes back: 7/8 at bar 3, the first is 4/4");
    }
    {
        // a meter at bar 1 after the one at bar 3 is out of order: it is dropped with a warning, the rest of the file loads
        if (auto xml = juce::XmlDocument::parse (rampFile))
        {
            auto* bad = xml->createNewChildElement ("Meter");
            bad->setAttribute ("bar", 1);
            bad->setAttribute ("num", 3);
            bad->setAttribute ("den", 4);
            test::check (xml->writeTo (dir.getChildFile ("badmeter.olympus")), "a copy with a bad meter is written");
        }
        Session s;
        test::check (s.load (dir.getChildFile ("badmeter.olympus"), err) && s.warnings.size() == 1 && s.tempo.meters.size() == 2 && s.tempo.meters[1].bar == 3,
                     "a meter out of order is dropped with one warning and the others stay: " + s.warnings.joinIntoString ("; ") + " / " + err);
    }

    // A MIDI file: every ramp beat is one tempo event, and every meter is written where its bar starts.
    const auto midiFile = dir.getChildFile ("ramp.mid");
    {
        Session s;
        Editor ed (s);
        const int t = ed.addMidiTrack ("T");
        ed.setTempo (0.0, 60.0, err);
        ed.setTempo (8.0, 120.0, err);
        ed.setTempoRamp (0, true, err);
        ed.setMeter (3, 7, 8, err);
        const auto mc = ed.addMidiClip (t, 0, 48000 * 4, {}, err);
        ed.addMidiNote (t, mc.clip, 0.0, 1.0, 60, 100, 1, err);
        test::check (ed.exportMidi (midiFile, t, -1, err), "export_midi writes a ramp and a second meter: " + err);
    }
    {
        std::vector<ImportedMidiTrack> tracks;
        MidiTimeInfo time;
        test::check (readMidiFile (midiFile, tracks, time, err) && time.tempos.size() == 9 && time.meters.size() == 2,
                     "the file has 9 tempo events (beats 0 to 8) and 2 meters: " + err);
        test::check (std::abs (time.tempos[1].beat - 1.0) < 1e-9 && std::abs (time.tempos[1].bpm - 67.5) < 0.01 && std::abs (time.tempos[8].bpm - 120.0) < 0.01,
                     "a ramp is one tempo event on every beat: 67.5 bpm at beat 1, 120 at beat 8");
        test::check (std::abs (time.meters[1].beat - 8.0) < 1e-9 && time.meters[1].numerator == 7 && time.meters[1].denominator == 8,
                     "the 7/8 meter is written at beat 8, where bar 3 starts");
    }
    {
        Session s;
        Editor ed (s);
        test::check (ed.importMidiFile (midiFile, 0, -1, true, err) && s.tempo.meters.size() == 2 && s.tempo.meters[1].bar == 3
                         && s.tempo.meters[1].numerator == 7,
                     "importing the file takes its meters: bar 3 is 7/8: " + err);
    }

    // Undo and redo of a meter and of a ramp edit
    {
        Session s;
        Editor ed (s);
        juce::String e;
        test::check (ed.setMeter (3, 7, 8, e) && s.tempo.meters.size() == 2, "setMeter adds the 7/8 meter at bar 3");
        test::check (ed.undo() && s.tempo.meters.size() == 1, "undo of the meter removes it");
        test::check (ed.redo() && s.tempo.meters.size() == 2 && s.tempo.meters[1].numerator == 7, "redo brings the meter back");
        ed.setTempo (0.0, 60.0, e);
        ed.setTempo (8.0, 120.0, e);
        test::check (ed.setTempoRamp (0, true, e) && s.tempo.points[0].ramp, "setTempoRamp turns the ramp on");
        test::check (ed.undo() && ! s.tempo.points[0].ramp && s.tempo.points.size() == 2, "undo of the ramp edit turns it off and keeps the tempo points");
        test::check (ed.redo() && s.tempo.points[0].ramp, "redo turns the ramp on again");
    }
}
