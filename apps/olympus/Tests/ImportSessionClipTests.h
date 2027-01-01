// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "../Source/ImportClips.h"
#include "ImportSessionTests.h"

#include <cmath>
#include <cstdio>
#include <thread>

// [143] import_session, the audio clips of a DAWproject: clips inside a clip with warp markers come in at their beats, stretched; each stretch is
// rendered once and without Session::lock; loops, fades, disabled clips, outside files, unreadable files and stretches that cannot be made are
// named and the rest comes in. The files are built here in the format's shape; the clicks in them are found again in the mix.
namespace importcheck
{
struct ZipItem { juce::String entry; juce::File file; };

// A DAWproject of `transport`, `structure` and `arrangement` (the insides of the elements) with the files given, as root/name/name.dawproject.
inline juce::File makeFile (const juce::File& root, const juce::String& name, const juce::String& transport, const juce::String& structure, const juce::String& arrangement,
                            const std::vector<ZipItem>& items)
{
    const auto dir = root.getChildFile (name);
    dir.createDirectory();
    const auto xmlFile = dir.getChildFile ("project.xml");
    xmlFile.replaceWithText ("<Project version=\"1.0\"><Application name=\"Other\" version=\"1\"/><Transport>" + transport + "</Transport><Structure>" + structure
                             + "</Structure><Arrangement>" + arrangement + "</Arrangement></Project>");
    juce::ZipFile::Builder b;
    b.addFile (xmlFile, 0, "project.xml");
    for (const auto& i : items) b.addFile (i.file, 0, i.entry);
    const auto out = dir.getChildFile (name + ".dawproject");
    out.deleteFile();
    juce::FileOutputStream stream (out);
    b.writeToStream (stream, nullptr);
    return out;
}

inline juce::String tempo (double bpm) { return "<Tempo unit=\"bpm\" value=\"" + juce::String (bpm) + "\" id=\"idTempo\"/>"; }
inline juce::String audioTrack (const juce::String& id, const juce::String& name) { return "<Track contentType=\"audio\" id=\"" + id + "\" name=\"" + name + "\"><Channel role=\"regular\"/></Track>"; }
inline juce::String lane (const juce::String& id, const juce::String& inside) { return "<Lanes track=\"" + id + "\">" + inside + "</Lanes>"; }

// <Warps> with its audio file and its points, {beat, second} each.
inline juce::String warps (const juce::String& entry, const std::vector<std::pair<double, double>>& points)
{
    juce::String x = "<Warps contentTimeUnit=\"seconds\" timeUnit=\"beats\"><Audio channels=\"2\" duration=\"4\" sampleRate=\"48000\"><File path=\"" + entry + "\"/></Audio>";
    for (const auto& p : points) x += "<Warp time=\"" + juce::String (p.first, 12) + "\" contentTime=\"" + juce::String (p.second, 12) + "\"/>";
    return x + "</Warps>";
}

// A stereo file at 48 kHz, silent but for a 1 ms burst at each of `clicks` (seconds).
inline juce::File clickFile (const juce::File& root, const juce::String& name, int samples, const std::vector<double>& clicks)
{
    juce::AudioBuffer<float> b (2, samples);
    b.clear();
    for (const double at : clicks)
        for (int i = 0; i < 48; ++i)
            for (int ch = 0; ch < 2; ++ch) b.setSample (ch, (int) std::llround (at * 48000.0) + i, 0.9f * (i % 2 == 0 ? 1.0f : -1.0f) * (float) std::exp (-i / 8.0));
    root.createDirectory();
    const auto f = root.getChildFile (name);
    f.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> st (f.createOutputStream());
    auto w = wav.createWriterFor (st, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (24));
    w->writeFromAudioSampleBuffer (b, 0, samples);
    return f;
}

// How far the loudest sample of the track's mix within 100 ms of `sample` is from it, in ms (999 when there is only silence).
inline double clickErrorMs (olympus::Session& s, int track, double sample)
{
    const auto from = juce::jmax ((juce::int64) 0, (juce::int64) sample - 4800);
    const auto b = mixOf (s, track, from, 9600);
    const int at = peakIndex (b);
    if (std::abs (b.getSample (0, at)) < 0.05f) return 999.0;
    return ((double) (from + at) - sample) / 48.0;
}

inline juce::String quoted (const juce::File& f) { return f.getFullPathName().replace ("\\", "\\\\"); }
inline juce::String importArgs (const juce::File& f, bool dryRun = false) { return "{\"path\":\"" + quoted (f) + "\"" + (dryRun ? ",\"dry_run\":true}" : "}"); }

inline juce::String skippedText (const juce::var& answer)
{
    juce::StringArray all;
    if (const auto* list = answer["skipped"].getArray())
        for (const auto& x : *list) all.add (x.toString());
    return all.joinIntoString ("; ");
}

// Whether a dry run said what the import then did: the tracks, the clips, the names and the number of audio files.
inline bool sameAnswer (const juce::var& dry, const juce::var& made)
{
    return (int) dry["tracks"] == (int) made["tracks"] && (int) dry["clips"] == (int) made["clips"] && (int) dry["audio_files"] == made["audio_files"].size() && skippedText (dry) == skippedText (made);
}

inline juce::File audioFolderOf (const juce::File& f) { return f.getParentDirectory().getChildFile (f.getFileNameWithoutExtension() + ".import"); }
inline int filesIn (const juce::File& dir) { return dir.getNumberOfChildFiles (juce::File::findFiles); }
} // namespace importcheck

inline void importSessionClipChecks()
{
    using namespace importcheck;
    using olympus::Session;
    std::printf ("[143] import_session, audio clips of a DAWproject: a clip in a clip with warp markers comes in at its beat and stretched, each stretch rendered once and without the session's lock; what stays out is named and the rest comes in\n");
    const auto root = tempFolder().getChildFile ("import-clips");
    root.deleteRecursively();
    root.createDirectory();
    const auto near2 = [] (juce::int64 a, double b) { return std::abs ((double) a - b) <= 2.0; };

    // 0. a length that the clip's own end contradicts: a song has one recording over 764 beats, and its inner clip says 0.435 beats beside a playStop
    // of 260.7 s (one real file is so; here it is a tenth as long). It fills the clip around it. A slice, a repeated slice and a length that only trims are not touched.
    {
        const auto song = clickFile (root, "song.wav", (int) (26.07 * 48000.0), { 1.0, 20.0 });
        const juce::String audio = "<Audio channels=\"2\" duration=\"26.07\" sampleRate=\"48000\"><File path=\"audio/song.wav\"/></Audio>";
        const auto clipOf = [&] (const juce::String& length, const juce::String& time)
        { return "<Clip time=\"" + time + "\" duration=\"" + length + "\" contentTimeUnit=\"seconds\" playStart=\"0\" playStop=\"26.07\">" + audio + "</Clip>"; };
        const auto take = [&] (const juce::String& name, const juce::String& outerLoop, const juce::String& inside)
        {
            return makeFile (root, name, tempo (176), audioTrack ("t1", "Song"),
                             "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips><Clip time=\"0\" duration=\"76.4\" playStart=\"0\"" + outerLoop + "><Clips>" + inside + "</Clips></Clip></Clips>") + "</Lanes>",
                             { { "audio/song.wav", song } });
        };
        const double beat = 48000.0 * 60.0 / 176.0;
        struct Case { juce::String name, loop, inside; size_t clips; double length; bool named; };
        const Case cases[] = { { "contradiction", "", clipOf ("0.0435", "0"), 1, 76.4 * beat, true },
                               { "trimmed", "", clipOf ("8", "0"), 1, 8.0 * beat, false },
                               { "slices", "", clipOf ("0.0435", "0") + clipOf ("0.0435", "4"), 2, 0.0435 * beat, false },
                               { "looped slice", " loopStart=\"0\" loopEnd=\"0.5\"", clipOf ("0.0435", "0"), 1, 0.0435 * beat, false } };
        for (const auto& c : cases)
        {
            Session s;
            olympus::McpServer server (s);
            const auto f = take (c.name, c.loop, c.inside);
            const auto dry = juce::JSON::parse (toolText (toolCall (server, "import_session", importArgs (f, true))));
            const auto r = toolCall (server, "import_session", importArgs (f));
            const bool in = ! (bool) r["isError"] && s.tracks.size() == 1 && s.tracks[0]->clips.size() == c.clips;
            test::check (in && near2 (s.tracks[0]->clips[0].length, c.length) && toolText (r).contains ("the length of the clip") == c.named && skippedText (dry).contains ("the length of the clip") == c.named,
                         c.name + test::fmt (": a clip's length beside its playStop comes in as %.0f samples: %lld; ", c.length, in ? (long long) s.tracks[0]->clips[0].length : -1LL) + toolText (r).substring (0, 400));
        }
    }

    // 1. the shape another DAW writes: a 170 bpm loop in a 90 bpm project, the arrangement's clip holding a clip with two warp markers
    const auto loop = clickFile (root, "loop.wav", 135530, { 1.0, 2.0 });
    const double loopBeats = 8.00003433227539, loopSeconds = 2.823541666666667;
    const juce::String len (loopBeats, 14);
    const auto real = makeFile (root, "real", tempo (90), audioTrack ("t1", "Loop"),
        "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips><Clip time=\"4\" duration=\"" + len + "\" playStart=\"0.0\" loopStart=\"0.0\" loopEnd=\"" + len
            + "\" fadeTimeUnit=\"beats\" fadeInTime=\"0.0\" fadeOutTime=\"0.0\" name=\"Loop 170bpm\"><Clips><Clip time=\"0.0\" duration=\"" + len
            + "\" contentTimeUnit=\"beats\" playStart=\"0.0\" fadeTimeUnit=\"beats\" fadeInTime=\"0.0\" fadeOutTime=\"0.0\">"
            + warps ("audio/loop.wav", { { 0.0, 0.0 }, { loopBeats, loopSeconds } }) + "</Clip></Clips></Clip></Clips>") + "</Lanes>",
        { { "audio/loop.wav", loop } });
    {
        Session s;
        olympus::McpServer server (s);
        const auto r = toolCall (server, "import_session", importArgs (real));
        const bool in = ! (bool) r["isError"] && s.tracks.size() == 1 && s.tracks[0]->clips.size() == 1;
        test::check (in, "a 170 bpm loop, a clip inside a clip with warp markers, comes into a 90 bpm project as one clip: " + toolText (r).substring (0, 200));
        if (in)
        {
            const auto& c = s.tracks[0]->clips[0];
            test::check (near2 (c.start, 128000.0) && near2 (c.length, loopBeats * 32000.0),
                         test::fmt ("it starts at beat 4 (128000) and is 8 beats long (%.0f): %lld, %lld", loopBeats * 32000.0, (long long) c.start, (long long) c.length));
            test::check (std::abs (c.stretch - 170.0 / 90.0) < 0.001 && c.source != nullptr && c.source->getNumSamples() == 135530 && ! c.stretchFast,
                         test::fmt ("its stretch is 170/90 = 1.889 of the file's audio, at the high setting: %.4f", c.stretch));
            const double a = clickErrorMs (s, 0, 128000.0 + 1.0 * 32000.0 * loopBeats / loopSeconds), b = clickErrorMs (s, 0, 128000.0 + 2.0 * 32000.0 * loopBeats / loopSeconds);
            test::check (std::abs (a) <= 5.0 && std::abs (b) <= 5.0, test::fmt ("the clicks at 1 s and 2 s of the file play at the warp's beats within 5 ms: %.2f ms, %.2f ms", a, b));
            test::check (! skippedText (toolJson (r)).contains ("warp") && ! skippedText (toolJson (r)).contains ("loop"), "and nothing of it is named as left out: " + skippedText (toolJson (r)));
            test::check (s.tracks[0]->clips[0].file.existsAsFile(), "its file is the one written into the import's folder");
        }
        test::check (! (bool) toolCall (server, "undo", "{}")["isError"] && s.tracks.empty() && (bool) toolCall (server, "undo", "{}")["isError"], "one undo takes it out, and there is no second step");
    }

    // 2. several slopes, and maps that are the file's own speed
    const auto four = clickFile (root, "four.wav", 4 * 48000, { 0.25, 1.5, 3.25 });
    {
        const auto file = makeFile (root, "slopes", tempo (120), audioTrack ("t1", "A") + audioTrack ("t2", "B") + audioTrack ("t3", "C"),
            "<Lanes timeUnit=\"beats\">"
                + lane ("t1", "<Clips><Clip time=\"2\" duration=\"8\" contentTimeUnit=\"beats\" playStart=\"0\">" + warps ("audio/four.wav", { { 0, 0 }, { 2, 0.5 }, { 6, 2.5 }, { 8, 4.0 } }) + "</Clip></Clips>")
                + lane ("t2", "<Clips><Clip time=\"2\" duration=\"8\" contentTimeUnit=\"beats\" playStart=\"0\">" + warps ("audio/four.wav", { { 0, 0 }, { 4, 2.0004 }, { 8, 4.0 } }) + "</Clip></Clips>")
                + lane ("t3", "<Clips><Clip time=\"2\" duration=\"8\"><Clips><Clip time=\"0\" duration=\"4\" contentTimeUnit=\"seconds\" playStart=\"1\"><Audio channels=\"2\" duration=\"4\" sampleRate=\"48000\"><File path=\"audio/four.wav\"/></Audio></Clip></Clips></Clip></Clips>")
                + "</Lanes>",
            { { "audio/four.wav", four } });
        Session s;
        olympus::McpServer server (s);
        const auto r = toolCall (server, "import_session", importArgs (file));
        const bool in = s.tracks.size() == 3 && s.tracks[0]->clips.size() == 1 && s.tracks[1]->clips.size() == 1 && s.tracks[2]->clips.size() == 1;
        test::check (in, "warp markers of the clip itself, and a clip in a clip without any, come in: " + toolText (r).substring (0, 200));
        if (in)
        {
            const double base = 48000.0;
            const double a = clickErrorMs (s, 0, base + 1 * 24000.0), b = clickErrorMs (s, 0, base + 4 * 24000.0), c = clickErrorMs (s, 0, base + 7 * 24000.0);
            test::check (std::abs (a) <= 5.0 && std::abs (b) <= 5.0 && std::abs (c) <= 5.0,
                         test::fmt ("four warp markers with three slopes (2, 1 and 0.667): the click of each segment is at its beat, 1, 4 and 7, within 5 ms: %.2f, %.2f, %.2f ms", a, b, c));
            const auto& same = s.tracks[1]->clips[0];
            test::check (! same.isStretched() && same.source == nullptr && near2 (same.start, base) && near2 (same.length, 192000.0) && same.offset == 0,
                         "a map within 1 ms of the file's own speed is no stretch: the clip plays the file as it is");
            const auto& plain = s.tracks[2]->clips[0];
            test::check (! plain.isStretched() && near2 (plain.start, base) && near2 (plain.offset, 48000.0) && near2 (plain.length, 4 * 24000.0),
                         test::fmt ("a clip in a clip without warp markers plays from 1 s into its file for 4 beats: start %lld, offset %lld, length %lld", (long long) plain.start, (long long) plain.offset, (long long) plain.length));
        }
    }

    // 3. a start inside both clips, two clips in one, and the outer clip's window; the file is at 240 bpm, so the stretch is 2
    const auto fast = clickFile (root, "fast.wav", 96000, { 0.5, 1.5 });
    const auto fastWarps = warps ("audio/fast.wav", { { 0, 0 }, { 8, 2.0 } });
    {
        const auto file = makeFile (root, "windows", tempo (120), audioTrack ("t1", "A"),
            "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips><Clip time=\"10\" duration=\"4\" playStart=\"1\"><Clips>"
                "<Clip time=\"0\" duration=\"2\" contentTimeUnit=\"beats\" playStart=\"0.5\">" + fastWarps + "</Clip>"
                "<Clip time=\"3\" duration=\"4\" contentTimeUnit=\"beats\" playStart=\"2\">" + fastWarps + "</Clip>"
                "<Clip time=\"6\" duration=\"1\" contentTimeUnit=\"beats\" playStart=\"0\">" + fastWarps + "</Clip></Clips></Clip></Clips>") + "</Lanes>",
            { { "audio/fast.wav", fast } });
        Session s;
        olympus::McpServer server (s);
        const auto r = toolCall (server, "import_session", importArgs (file));
        const bool in = s.tracks.size() == 1 && s.tracks[0]->clips.size() == 2;
        test::check (in && (int) toolJson (r)["clips"] == 2, "two of the three clips inside a clip are in its window, and they come in: " + toolText (r).substring (0, 200));
        if (in)
        {
            const auto& a = s.tracks[0]->clips[0];
            const auto& b = s.tracks[0]->clips[1];
            test::check (near2 (a.start, 240000.0) && near2 (a.length, 24000.0) && near2 (a.offset, 36000.0) && std::abs (a.stretch - 2.0) < 1.0e-6,
                         test::fmt ("the first, cut at the window's start, plays beats 10 to 11 from beat 1.5 of its audio: %lld, %lld, %lld", (long long) a.start, (long long) a.length, (long long) a.offset));
            test::check (near2 (b.start, 288000.0) && near2 (b.length, 48000.0) && near2 (b.offset, 48000.0),
                         test::fmt ("the second, cut at the window's end, plays beats 12 to 14 from beat 2 of its audio: %lld, %lld, %lld", (long long) b.start, (long long) b.length, (long long) b.offset));
            test::check (std::abs (clickErrorMs (s, 0, 288000.0)) <= 5.0, "the click at 0.5 s of the file (its beat 2) plays at beat 12");
        }
    }

    // 4. one render for a file and map that several clips use, and none while the session's lock is held
    {
        juce::String clips;
        for (int i = 0; i < 3; ++i) clips += "<Clip time=\"" + juce::String (i * 8) + "\" duration=\"6\" contentTimeUnit=\"beats\" playStart=\"" + juce::String (i) + "\">" + fastWarps + "</Clip>";
        const auto file = makeFile (root, "shared", tempo (120), audioTrack ("t1", "A") + audioTrack ("t2", "B"),
                                    "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips>" + clips + "</Clips>") + lane ("t2", "<Clips>" + clips + "</Clips>") + "</Lanes>", { { "audio/fast.wav", fast } });
        Session s;
        olympus::Editor ed (s);
        int jobs = 0, free = 0;
        ed.runSlow = [&] (const std::function<void()>& job)
        {
            ++jobs;
            std::thread ([&]
            {
                const juce::ScopedTryLock tl (s.lock);   // what the audio callback does
                if (tl.isLocked()) ++free;
            }).join();
            job();
        };
        olympus::McpServer server (s, ed);
        const auto r = toolCall (server, "import_session", importArgs (file));
        const bool in = s.tracks.size() == 2 && s.tracks[0]->clips.size() == 3 && s.tracks[1]->clips.size() == 3;
        test::check (in && jobs == 1 && free == 1, test::fmt ("six clips of one file and map are rendered once, with the session's lock free: %d render(s), %d without the lock", jobs, free));
        if (in)
            test::check (s.tracks[0]->clips[0].isStretched() && s.tracks[0]->clips[0].audio == s.tracks[1]->clips[2].audio, "and they share that render");

        // the window answers while it waits: a project that changed meanwhile is not imported into
        Session other;
        olympus::Editor ed2 (other);
        ed2.runSlow = [&] (const std::function<void()>& job)
        {
            job();
            ed2.addEmptyTrack ("Mine");
        };
        olympus::McpServer server2 (other, ed2);
        const auto folder = root.getChildFile ("changed-out");
        const auto refused = toolCall (server2, "import_session", "{\"path\":\"" + quoted (file) + "\",\"audio_folder\":\"" + quoted (folder) + "\"}");
        test::check ((bool) refused["isError"] && toolText (refused).contains ("changed while") && other.tracks.size() == 1 && other.tracks[0]->clips.empty() && filesIn (folder) == 0,
                     "a project that changed while a stretch was rendered is refused, nothing imported and no file left: " + toolText (refused).substring (0, 160));
    }

    // 5. what cannot come over is named, and the rest comes in
    const auto noise = root.getChildFile ("broken.wav");
    noise.replaceWithText ("this is not audio");
    const auto plainClip = [] (const juce::String& entry, const juce::String& attributes, const juce::String& fileAttributes = {})
    { return "<Clip " + attributes + "><Audio channels=\"2\" duration=\"2\" sampleRate=\"48000\"><File path=\"" + entry + "\"" + fileAttributes + "/></Audio></Clip>"; };
    {
        const auto file = makeFile (root, "losses", tempo (120), audioTrack ("t1", "Loops") + audioTrack ("t2", "Fades") + audioTrack ("t3", "Off") + audioTrack ("t4", "Outside") + audioTrack ("t5", "Broken"),
            "<Lanes timeUnit=\"beats\">"
                + lane ("t1", "<Clips>" + plainClip ("audio/fast.wav", "time=\"0\" duration=\"8\" loopStart=\"0\" loopEnd=\"2\" name=\"Round\"") + "</Clips>")
                + lane ("t2", "<Clips>" + plainClip ("audio/fast.wav", "time=\"0\" duration=\"2\" fadeTimeUnit=\"beats\" fadeInTime=\"0.5\" fadeOutTime=\"0\" name=\"Swell\"") + "</Clips>")
                + lane ("t3", "<Clips>" + plainClip ("audio/fast.wav", "time=\"0\" duration=\"2\" enable=\"false\" name=\"Silent\"") + plainClip ("audio/fast.wav", "time=\"4\" duration=\"2\"") + "</Clips>")
                + lane ("t4", "<Clips>" + plainClip ("../far/away.wav", "time=\"0\" duration=\"2\"", " external=\"true\"") + "</Clips>")
                + lane ("t5", "<Clips>" + plainClip ("audio/broken.wav", "time=\"0\" duration=\"2\"") + "</Clips>") + "</Lanes>",
            { { "audio/broken.wav", noise }, { "audio/fast.wav", fast } });
        Session s;
        olympus::McpServer server (s);
        const auto r = toolCall (server, "import_session", importArgs (file));
        const auto j = toolJson (r);
        const auto named = skippedText (j);
        const bool in = ! (bool) r["isError"] && s.tracks.size() == 5;
        test::check (in, "a file with a loop, a fade, a disabled clip, an outside file and an unreadable one is imported: " + toolText (r).substring (0, 200));
        if (in)
        {
            test::check (s.tracks[0]->clips.size() == 1 && near2 (s.tracks[0]->clips[0].length, 48000.0) && named.contains ("loop of the clip 'Round' on 'Loops'"), "a clip that loops 2 beats of 8 plays them once and ends there, named: " + named);
            test::check (s.tracks[1]->clips.size() == 1 && named.contains ("fades of the clip 'Swell' on 'Fades'"), "the fade is named, its clip comes in");
            test::check (s.tracks[2]->clips.size() == 1 && near2 (s.tracks[2]->clips[0].start, 96000.0) && named.contains ("'Silent' on 'Off'"), "a disabled clip is left out and named, the other on its track comes in");
            test::check (s.tracks[3]->clips.empty() && named.contains ("away.wav") && named.contains ("'Outside'"), "a clip whose file is not in the zip by its own word is left out and named");
            test::check (s.tracks[4]->clips.empty() && named.contains ("broken.wav") && named.contains ("'Broken'"), "a clip whose file is no audio is left out and named");
            test::check ((int) j["clips"] == 3 && j["audio_files"].size() == 1 && filesIn (audioFolderOf (file)) == 1 && audioFolderOf (file).getChildFile ("fast.wav").existsAsFile(),
                         "the answer counts the three clips that came in, and the unreadable file is not left in the folder");
        }
    }

    const auto warped = [] (const juce::String& attributes, const juce::String& warpText) { return "<Clip contentTimeUnit=\"beats\" " + attributes + ">" + warpText + "</Clip>"; };
    const auto both = [&] (Session& s, const juce::File& file, juce::var& dry)
    {
        olympus::McpServer server (s);
        dry = toolJson (toolCall (server, "import_session", importArgs (file, true)));
        return toolCall (server, "import_session", importArgs (file));
    };
    // 6. a loop that is not reached is no loss; a clip with no duration ends where its playStop says
    {
        const auto file = makeFile (root, "ends", tempo (120), audioTrack ("t1", "A"),
            "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips>" + plainClip ("audio/fast.wav", "time=\"0\" duration=\"3\" loopStart=\"1\" loopEnd=\"3\"")
                + plainClip ("audio/fast.wav", "time=\"8\" contentTimeUnit=\"seconds\" playStart=\"0.5\" playStop=\"1.25\"") + "</Clips>") + "</Lanes>", { { "audio/fast.wav", fast } });
        Session s;
        olympus::McpServer server (s);
        const auto r = toolJson (toolCall (server, "import_session", importArgs (file)));
        const bool in = s.tracks.size() == 1 && s.tracks[0]->clips.size() == 2;
        test::check (in && near2 (s.tracks[0]->clips[0].length, 72000.0) && ! skippedText (r).contains ("loop"), "a loop the clip ends with is not named: " + skippedText (r));
        test::check (in && near2 (s.tracks[0]->clips[1].start, 192000.0) && near2 (s.tracks[0]->clips[1].length, 36000.0) && near2 (s.tracks[0]->clips[1].offset, 24000.0),
                     "a clip with no duration, in beats, plays from its playStart to its playStop, in seconds: 0.75 s");
    }

    // 6b. where one clip of the file has a playStop that is not after its playStart, no playStop in it can be an end: each is the clip's length
    {
        const auto at = [&plainClip] (const juce::String& time, const juce::String& start, const juce::String& stop, const juce::String& more = {})
        { return plainClip ("audio/four.wav", "time=\"" + time + "\" contentTimeUnit=\"seconds\" playStart=\"" + start + "\" playStop=\"" + stop + "\" " + more); };
        const auto file = makeFile (root, "lengths", tempo (120), audioTrack ("t1", "A") + audioTrack ("t2", "Held") + "<Track contentType=\"notes\" id=\"t3\" name=\"Keys\"><Channel role=\"regular\"/></Track>",
            "<Lanes timeUnit=\"beats\">"
                + lane ("t1", "<Clips>" + at ("3.75", "1.875", "0.5") + at ("4.75", "1.0", "0.75") + at ("6.25", "0.25", "1.0") + "</Clips>")
                + lane ("t2", "<Clips><Clip time=\"0\" duration=\"16\"><Clips>" + at ("2", "1.5", "0.5") + "</Clips></Clip>" + at ("20", "1.5", "0.5", "duration=\"3\"") + "</Clips>")
                + lane ("t3", "<Clips><Clip time=\"8\" contentTimeUnit=\"beats\" playStart=\"4\" playStop=\"2\"><Notes><Note time=\"0\" duration=\"1\" key=\"60\"/></Notes></Clip></Clips>") + "</Lanes>",
            { { "audio/four.wav", four } });
        Session s;
        juce::var dry;
        const auto r = both (s, file, dry);
        const auto is = [&near2] (const auto& c, double start, double offset, double length) { return near2 (c.start, start) && near2 (c.offset, offset) && near2 (c.length, length); };
        const bool in = s.tracks.size() == 3 && s.tracks[0]->clips.size() == 3;
        test::check (in && is (s.tracks[0]->clips[0], 90000.0, 90000.0, 24000.0) && is (s.tracks[0]->clips[1], 114000.0, 48000.0, 36000.0) && is (s.tracks[0]->clips[2], 150000.0, 12000.0, 48000.0),
                     "three clips whose playStop is their length come in at their places, from their playStart, that long: " + toolText (r).substring (0, 300));
        const bool held = s.tracks.size() == 3 && s.tracks[1]->clips.size() == 2;
        test::check (held && is (s.tracks[1]->clips[0], 48000.0, 72000.0, 24000.0), "so does one inside a clip");
        test::check (held && is (s.tracks[1]->clips[1], 480000.0, 72000.0, 72000.0), "a clip with a duration keeps it");
        test::check (s.tracks.size() == 3 && s.tracks[2]->midiClips.size() == 1 && near2 (s.tracks[2]->midiClips[0].length, 48000.0), "and a note clip is its playStop long: 2 beats");
        test::check (sameAnswer (dry, toolJson (r)), "and the dry run said the same: " + skippedText (dry));
    }

    // 6c. a clip with no length is named; its playStop of 0, and one of a clip that has a duration, are no sign of lengths: the others are read as ends
    {
        const auto file = makeFile (root, "empty", tempo (120), audioTrack ("t1", "A"),
            "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips>" + plainClip ("audio/fast.wav", "time=\"0\" contentTimeUnit=\"seconds\" playStart=\"0.5\" playStop=\"0\" name=\"Gone\"")
                + "<Clip time=\"4\" duration=\"4\"><Clips>" + plainClip ("audio/fast.wav", "time=\"0\" playStart=\"0\" playStop=\"0\" name=\"Inner\"") + plainClip ("audio/fast.wav", "time=\"9\" duration=\"1\" name=\"Outside\"") + "</Clips></Clip>"
                + plainClip ("audio/fast.wav", "time=\"8\" contentTimeUnit=\"seconds\" playStart=\"0.5\" playStop=\"1.25\"")
                + plainClip ("audio/fast.wav", "time=\"12\" duration=\"1\" contentTimeUnit=\"seconds\" playStart=\"0.5\" playStop=\"0.25\"") + "</Clips>") + "</Lanes>", { { "audio/fast.wav", fast } });
        Session s;
        juce::var dry;
        const auto r = both (s, file, dry);
        const auto named = skippedText (toolJson (r));
        test::check (s.tracks.size() == 1 && s.tracks[0]->clips.size() == 2 && near2 (s.tracks[0]->clips[0].length, 36000.0) && near2 (s.tracks[0]->clips[1].length, 24000.0), "the clip whose playStop is after its playStart still ends there: " + toolText (r).substring (0, 200));
        test::check (named.contains ("clip 'Gone' on 'A' (it has no length, left out)") && named.contains ("clip 'Inner' on 'A' (it has no length, left out)") && ! named.contains ("'Outside'") && sameAnswer (dry, toolJson (r)),
                     "a clip with no length is named, one outside the clip that holds it is not: " + named);
    }

    // 7. a stretch that cannot be made is left out and named; a dry run says the same as the import
    {
        const auto file = makeFile (root, "toofar", tempo (120), audioTrack ("t1", "Slow") + audioTrack ("t2", "Fine"),
            "<Lanes timeUnit=\"beats\">"
                + lane ("t1", "<Clips><Clip time=\"0\" duration=\"20\" name=\"Crawl\" contentTimeUnit=\"beats\">" + warps ("audio/four.wav", { { 0, 0 }, { 40, 4.0 } }) + "</Clip></Clips>")
                + lane ("t2", "<Clips><Clip time=\"0\" duration=\"8\" loopStart=\"0\" loopEnd=\"4\" name=\"Round\" contentTimeUnit=\"beats\">" + fastWarps + "</Clip></Clips>") + "</Lanes>",
            { { "audio/four.wav", four }, { "audio/fast.wav", fast } });
        Session s;
        olympus::McpServer server (s);
        const auto dry = toolJson (toolCall (server, "import_session", importArgs (file, true)));
        test::check (s.tracks.empty() && ! audioFolderOf (file).exists() && ! s.dirty && s.sampleRate <= 0.0 && (bool) toolCall (server, "undo", "{}")["isError"], "a dry run writes nothing and leaves nothing to undo");
        const auto r = toolCall (server, "import_session", importArgs (file));
        const auto j = toolJson (r);
        const bool in = ! (bool) r["isError"] && s.tracks.size() == 2;
        test::check (in && s.tracks[0]->clips.empty() && s.tracks[1]->clips.size() == 1 && skippedText (j).contains ("'Crawl' on 'Slow'") && skippedText (j).contains ("0.25 to 4"),
                     "a clip stretched 5 times is left out and named with the reason, the other comes in: " + skippedText (j));
        test::check (filesIn (audioFolderOf (file)) == 1, "the audio no clip plays is not left in the folder");
        test::check ((int) dry["clips"] == 1 && skippedText (dry).isNotEmpty() && sameAnswer (dry, j),
                     test::fmt ("the dry run gave the same tracks, clips, names and number of audio files (%d, %d): ", (int) dry["audio_files"], j["audio_files"].size()).c_str() + skippedText (dry));
    }

    // 8. a refusal after a stretch was asked for changes nothing and leaves no file
    {
        const auto file = makeFile (root, "missing", tempo (120), audioTrack ("t1", "A"),
            "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips><Clip time=\"0\" duration=\"8\" contentTimeUnit=\"beats\">" + fastWarps + "</Clip><Clip time=\"8\" duration=\"8\" contentTimeUnit=\"beats\">"
                + warps ("audio/gone.wav", { { 0, 0 }, { 8, 2.0 } }) + "</Clip></Clips>") + "</Lanes>", { { "audio/fast.wav", fast } });
        Session s;
        olympus::McpServer server (s);
        const auto r = toolCall (server, "import_session", importArgs (file));
        test::check ((bool) r["isError"] && toolText (r).contains ("is not in") && s.tracks.empty() && s.sampleRate <= 0.0 && filesIn (audioFolderOf (file)) == 0,
                     "warped audio that is missing from the file refuses the import, with nothing changed and no file left: " + toolText (r).substring (0, 160));
    }

    // 9. an audio clip on a note track: a MIDI track cannot hold it, so it is left out and named, warped or not, and the rest comes in
    {
        const auto notesTrack = [] (const juce::String& id, const juce::String& name) { return "<Track contentType=\"notes\" id=\"" + id + "\" name=\"" + name + "\"><Channel role=\"regular\"/></Track>"; };
        const auto file = makeFile (root, "onnotes", tempo (120), notesTrack ("t1", "Keys") + notesTrack ("t2", "Pads") + audioTrack ("t3", "A"),
            "<Lanes timeUnit=\"beats\">"
                + lane ("t1", "<Clips><Clip time=\"0\" duration=\"4\"><Notes><Note time=\"1\" duration=\"1\" key=\"60\" vel=\"1\"/></Notes></Clip>"
                    + warped ("time=\"4\" duration=\"8\" name=\"Vox\"", warps ("audio/four.wav", { { 0, 0 }, { 16, 4.0 } })) + plainClip ("audio/four.wav", "time=\"12\" duration=\"2\" name=\"Raw\"") + "</Clips>")
                + lane ("t2", "<Clips>" + plainClip ("audio/four.wav", "time=\"0\" duration=\"2\" name=\"Hum\"") + "</Clips>")
                + lane ("t3", "<Clips>" + warped ("time=\"0\" duration=\"8\"", fastWarps) + "</Clips>") + "</Lanes>",
            { { "audio/four.wav", four }, { "audio/fast.wav", fast } });
        Session s;
        juce::var dry;
        const auto r = both (s, file, dry);
        const auto named = skippedText (toolJson (r));
        const bool in = ! (bool) r["isError"] && s.tracks.size() == 3;
        test::check (in && s.tracks[0]->isMidi && s.tracks[0]->clips.empty() && s.tracks[0]->midiClips.size() == 1 && s.tracks[1]->isMidi && s.tracks[1]->clips.empty() && s.tracks[2]->clips.size() == 1,
                     "audio clips on a note track do not refuse the import and do not land on the MIDI track; its notes and the other tracks come in: " + toolText (r).substring (0, 200));
        test::check (named.contains ("clip 'Vox' on 'Keys' (an audio clip on a note track, left out)") && named.contains ("clip 'Raw' on 'Keys' (an audio clip on a note track, left out)") && named.contains ("clip 'Hum' on 'Pads' (an audio clip"),
                     "each is named: " + named);
        test::check (named.contains ("the notes of 'Pads'") && ! named.contains ("the notes of 'Keys'"), "only the note track without a note clip is named as an empty MIDI track");
        test::check (in && filesIn (audioFolderOf (file)) == 1 && audioFolderOf (file).getChildFile ("fast.wav").existsAsFile() && sameAnswer (dry, toolJson (r)), "their audio is not extracted, and the dry run said the same: " + skippedText (dry));
    }

    // 10. a clip that is heard only when the loop around it comes round again is a loss, and named; one no pass reaches is not played by the file either
    {
        const auto file = makeFile (root, "later", tempo (120), audioTrack ("t1", "A"),
            "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips><Clip time=\"0\" duration=\"8\" playStart=\"2\" loopStart=\"0\" loopEnd=\"4\"><Clips>"
                    + plainClip ("audio/fast.wav", "time=\"0\" duration=\"2\" name=\"Late\"") + plainClip ("audio/fast.wav", "time=\"2\" duration=\"2\" name=\"First\"") + plainClip ("audio/fast.wav", "time=\"5\" duration=\"1\" name=\"Never\"")
                + "</Clips></Clip><Clip time=\"16\" duration=\"3\" playStart=\"2\" loopStart=\"0\" loopEnd=\"4\"><Clips>"
                    + plainClip ("audio/fast.wav", "time=\"0\" duration=\"1\" name=\"Reached\"") + plainClip ("audio/fast.wav", "time=\"1.5\" duration=\"0.5\" name=\"Unreached\"")
                + "</Clips></Clip></Clips>") + "</Lanes>", { { "audio/fast.wav", fast } });
        Session s;
        juce::var dry;
        const auto r = both (s, file, dry);
        const auto named = skippedText (toolJson (r));
        test::check (s.tracks.size() == 1 && s.tracks[0]->clips.size() == 1 && near2 (s.tracks[0]->clips[0].start, 0.0) && near2 (s.tracks[0]->clips[0].length, 48000.0), "of a loop that starts in its middle the first pass comes in: " + toolText (r).substring (0, 200));
        test::check (named.contains ("the loop of the clip 'Late' on 'A'") && named.contains ("the loop of the clip 'Reached' on 'A'"), "a clip heard only on the loop's later passes is named: " + named);
        test::check (! named.contains ("'Never'") && ! named.contains ("'Unreached'"), "a clip that no pass reaches is not");
        test::check (sameAnswer (dry, toolJson (r)), "and the dry run said the same: " + skippedText (dry));
    }

    // 11. a clip inside a clip with a loop and no end of its own ends with its loop
    {
        const auto looped = plainClip ("audio/fast.wav", "time=\"0\" loopStart=\"0\" loopEnd=\"2\" name=\"Open\"");
        const auto file = makeFile (root, "openloop", tempo (120), audioTrack ("t1", "Long") + audioTrack ("t2", "Exact"),
            "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips><Clip time=\"0\" duration=\"8\"><Clips>" + looped + "</Clips></Clip></Clips>")
                + lane ("t2", "<Clips><Clip time=\"0\" duration=\"2\"><Clips>" + looped + "</Clips></Clip></Clips>") + "</Lanes>", { { "audio/fast.wav", fast } });
        Session s;
        juce::var dry;
        const auto r = both (s, file, dry);
        const auto named = skippedText (toolJson (r));
        const bool in = s.tracks.size() == 2 && s.tracks[0]->clips.size() == 1 && s.tracks[1]->clips.size() == 1;
        test::check (in && near2 (s.tracks[0]->clips[0].length, 48000.0) && near2 (s.tracks[1]->clips[0].length, 48000.0),
                     test::fmt ("a loop of 2 beats without a duration, in a clip of 8 beats, plays 2 beats (48000): %lld", in ? (long long) s.tracks[0]->clips[0].length : -1LL));
        test::check (named.contains ("the loop of the clip 'Open' on 'Long'") && ! named.contains ("'Open' on 'Exact'"), "its loop is named where the clip around it lasts longer, and not where it does not: " + named);
        test::check (sameAnswer (dry, toolJson (r)), "and the dry run said the same: " + skippedText (dry));
    }

    // 11b. what is no loss is not named: a loop that the clip around it ends before it goes round, and a clip that ends exactly where a loop begins
    // (as numbers its end lies a rounding error past that place)
    {
        const auto file = makeFile (root, "noloss", tempo (120), audioTrack ("t1", "A"),
            "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips><Clip time=\"0\" duration=\"2\"><Clips>"
                    + plainClip ("audio/fast.wav", "time=\"0\" duration=\"8\" loopStart=\"0\" loopEnd=\"4\" name=\"Cut\"")
                + "</Clips></Clip></Clips>")
                + lane ("t1", "<Clips><Clip time=\"0\" duration=\"8\" playStart=\"0.4\" loopStart=\"0.3\" loopEnd=\"4\"><Clips>"
                    + plainClip ("audio/fast.wav", "time=\"0.1\" duration=\"0.2\" name=\"Before\"")
                + "</Clips></Clip></Clips>") + "</Lanes>", { { "audio/fast.wav", fast } });
        Session s;
        juce::var dry;
        const auto r = both (s, file, dry);
        const auto named = skippedText (toolJson (r));
        test::check (s.tracks.size() == 1 && s.tracks[0]->clips.size() == 1 && near2 (s.tracks[0]->clips[0].length, 48000.0), "a clip of 8 beats in one of 2 plays 2 beats: " + toolText (r).substring (0, 200));
        test::check (! named.contains ("'Cut'"), "its loop, which the clip around it ends before it goes round, is not named: " + named);
        test::check (! named.contains ("'Before'"), "a clip that ends where the loop begins is in no pass, and not named: " + named);
        test::check (sameAnswer (dry, toolJson (r)), "and the dry run said the same: " + skippedText (dry));
    }

    // 12. the stretches of one import are held in memory together, so their sum has a limit: 1.5 MB for the fast file's, 3 MB for the other
    {
        const auto file = makeFile (root, "memory", tempo (120), audioTrack ("t1", "A"),
            "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips>" + warped ("time=\"0\" duration=\"8\" name=\"One\"", fastWarps) + warped ("time=\"8\" duration=\"16\" name=\"Big\"", warps ("audio/four.wav", { { 0, 0 }, { 16, 4.0 } }))
                + warped ("time=\"24\" duration=\"8\" name=\"Two\"", fastWarps) + plainClip ("audio/fast.wav", "time=\"32\" duration=\"2\" name=\"Plain\"") + "</Clips>") + "</Lanes>",
            { { "audio/four.wav", four }, { "audio/fast.wav", fast } });
        const auto importWith = [&file] (Session& s, juce::int64 limit, int& renders)
        {
            olympus::Editor ed (s);
            ed.runSlow = [&renders] (const std::function<void()>& job) { ++renders; job(); };
            olympus::McpServer tools (s, ed);
            return olympus::sessionimport::run (s, ed, file, audioFolderOf (file), false, [&tools] (const juce::String& tool, const juce::var& args, juce::String& error) { tools.callTool (tool, args, error); }, limit);
        };
        Session s, all;
        int renders = 0;
        const auto r = importWith (s, 2000000, renders);
        const auto named = r.skipped.joinIntoString ("; ");
        test::check (r.ok && s.tracks.size() == 1 && s.tracks[0]->clips.size() == 3 && r.clips == 3 && renders == 1, test::fmt ("past 2 MB of stretches the 3 MB one stays out; the two clips that share the first and the plain one come in: %d clips, %d render(s)", r.clips, renders).c_str() + (", " + r.why));
        test::check (named.contains ("clip 'Big' on 'A'") && ! named.contains ("'Two'") && ! named.contains ("'One'"), "it is named: " + named);
        test::check (filesIn (audioFolderOf (file)) == 1 && r.audioFiles == 1, "and its audio is not left in the folder");
        audioFolderOf (file).deleteRecursively();
        renders = 0;
        const auto full = importWith (all, olympus::sessionimport::kMaxStretchBytes, renders);
        test::check (full.ok && full.clips == 4 && renders == 2 && ! full.skipped.joinIntoString ("; ").contains ("'Big'"), "with the limit an import has, all four come in");
    }

    // 13. many names: each once, the first 500 and how many more, and no time lost on them
    {
        constexpr int kClips = 300000;
        juce::MemoryOutputStream clips;
        clips << "<Clip time=\"0\" duration=\"1\" enable=\"false\" name=\"c0\"/>";   // twice in the file, once in the answer
        for (int i = 0; i < kClips; ++i) clips << "<Clip time=\"0\" duration=\"1\" enable=\"false\" name=\"c" << i << "\"/>";
        const auto file = makeFile (root, "many", tempo (120), audioTrack ("t1", "A"), "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips>" + clips.toString() + "</Clips>") + "</Lanes>", {});
        Session s;
        olympus::McpServer server (s);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        const auto dry = toolJson (toolCall (server, "import_session", importArgs (file, true)));
        const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
        const auto* list = dry["skipped"].getArray();
        const int n = list != nullptr ? list->size() : 0;
        test::check (n == 501 && (*list)[0].toString().contains ("'c0'") && (*list)[1].toString().contains ("'c1'") && (*list)[499].toString().contains ("'c499'") && (*list)[500].toString() == "and " + juce::String (kClips - 500) + " more",
                     test::fmt ("%d disabled clips: the first 500 names in the file's order, each once, and how many more: %d lines, the last ", kClips, n).c_str() + (n > 0 ? (*list)[n - 1].toString() : juce::String()));
        test::check (ms < 5000.0, test::fmt ("in under 5 s: %.0f ms", ms));
    }

    // 14. a crossfade is a fade of a negative time in the format
    {
        const auto file = makeFile (root, "crossfade", tempo (120), audioTrack ("t1", "A"),
            "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips>" + plainClip ("audio/fast.wav", "time=\"0\" duration=\"2\" fadeOutTime=\"-0.25\" name=\"Out\"") + plainClip ("audio/fast.wav", "time=\"2\" duration=\"2\" fadeInTime=\"-0.25\" name=\"In\"") + "</Clips>") + "</Lanes>",
            { { "audio/fast.wav", fast } });
        Session s;
        juce::var dry;
        const auto r = both (s, file, dry);
        const auto named = skippedText (toolJson (r));
        test::check (s.tracks.size() == 1 && s.tracks[0]->clips.size() == 2 && named.contains ("the fades of the clip 'Out' on 'A'") && named.contains ("the fades of the clip 'In' on 'A'") && sameAnswer (dry, toolJson (r)), "a crossfade is named like any fade, its clips come in: " + named);
    }

    // 15. files made to hold the window up: under a tempo of 1000 points, all gliding, a clip of too many warp markers, 2000 clips that add up to
    // too many, and 2000 clips deep inside looped ones. What passes a limit is named, the rest comes in, and none of it takes long
    {
        juce::String glides;
        for (int i = 0; i < 1000; ++i) glides << "<RealPoint time=\"" << i << "\" value=\"" << (i % 2 == 0 ? 100 : 140) << "\" interpolation=\"linear\"/>";
        glides = "<TempoAutomation unit=\"bpm\">" + glides + "</TempoAutomation>";
        // `count` markers from beat 0 to 8 and second 0 to 2, near enough to a line to be no two markers in one place
        const auto many = [] (int count)
        {
            juce::MemoryOutputStream x;
            x << "<Warps contentTimeUnit=\"seconds\" timeUnit=\"beats\"><Audio channels=\"2\" duration=\"2\" sampleRate=\"48000\"><File path=\"audio/fast.wav\"/></Audio>";
            for (int i = 0; i < count; ++i) x << "<Warp time=\"" << juce::String (8.0 * i / (count - 1), 6) << "\" contentTime=\"" << juce::String (2.0 * i / (count - 1), 6) << "\"/>";
            x << "</Warps>";
            return x.toString();
        };
        const auto timed = [&] (const juce::String& name, const juce::String& clips, double& ms)
        {
            const auto file = makeFile (root, name, tempo (120), audioTrack ("t1", "A"), glides + "<Lanes timeUnit=\"beats\">" + lane ("t1", "<Clips>" + clips + "</Clips>") + "</Lanes>", { { "audio/fast.wav", fast } });
            Session s;
            olympus::McpServer server (s);
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            const auto dry = toolJson (toolCall (server, "import_session", importArgs (file, true)));
            ms = juce::Time::getMillisecondCounterHiRes() - t0;
            return dry;
        };
        double ms = 0.0;
        const auto one = timed ("onetoomany", warped ("time=\"900\" duration=\"8\" name=\"Dense\"", many (20001)) + warped ("time=\"910\" duration=\"8\" name=\"Most\"", many (20000)) + warped ("time=\"920\" duration=\"8\" name=\"Fine\"", many (9)), ms);
        test::check ((int) one["clips"] == 2 && skippedText (one).contains ("clip 'Dense' on 'A'") && skippedText (one).contains ("20000 warp markers") && ! skippedText (one).contains ("'Most'") && ! skippedText (one).contains ("'Fine'"),
                     test::fmt ("a clip of 20001 warp markers is left out and named, one of 20000 and one of 9 come in (%.0f ms): ", ms).c_str() + skippedText (one).substring (0, 300));

        constexpr int kClips = 2000;
        juce::MemoryOutputStream sum, deep;
        const auto markers = many (300);
        for (int i = 0; i < kClips; ++i) sum << warped ("time=\"" + juce::String (980 + i % 10) + "\" duration=\"8\" name=\"s" + juce::String (i) + "\"", markers);
        const auto all = timed ("sum", sum.toString(), ms);
        const int in = (int) all["clips"];
        test::check (in > 1000 && in < (int) olympus::sessionimport::kMostWarpsTogether / 300 && skippedText (all).contains ("clip 's" + juce::String (in) + "' on 'A'") && ! skippedText (all).contains ("clip 's" + juce::String (in - 1) + "' on"),
                     test::fmt ("%d clips of 300 warp markers each: the first %d come in, fewer than their markers alone allow (the bends of the tempo count too), the others are named: ", kClips, in).c_str() + skippedText (all).substring (0, 200));
        test::check (ms < 3000.0, test::fmt ("in under 3 s: %.0f ms", ms));

        juce::String open, close;
        for (int i = 0; i < 15; ++i) { open << "<Clip time=\"" << (i == 0 ? 900 : 0) << "\" duration=\"90\" playStart=\"0.01\" loopStart=\"0\" loopEnd=\"" << (80 - 5 * i) << "\"><Clips>"; close << "</Clips></Clip>"; }
        for (int i = 0; i < kClips; ++i) deep << plainClip ("audio/fast.wav", "time=\"" + juce::String (1 + i % 4) + "\" duration=\"1\" name=\"d" + juce::String (i) + "\"");
        const auto nested = timed ("deep", open + deep.toString() + close, ms);
        test::check ((int) nested["clips"] == kClips, test::fmt ("%d clips inside 15 looped ones come in: %d", kClips, (int) nested["clips"]));
        test::check (ms < 3000.0, test::fmt ("in under 3 s: %.0f ms", ms));
    }
}
