// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cmath>
#include <cstdio>
#include <functional>

// [93] Clip stretch (P3 slice 2): a stretched clip plays its rendered audio, the edits keep it in place, the project saves and loads it,
// the sample rate change keeps its length, a missing file keeps its parameters, and the editor refuses what the limits forbid.
namespace clipstretchtest
{
// The first element with `tag` under `e` (depth first), or null.
inline const juce::XmlElement* firstNamed (const juce::XmlElement& e, const juce::String& tag)
{
    if (e.hasTagName (tag))
        return &e;
    for (auto* child = e.getFirstChildElement(); child != nullptr; child = child->getNextElement())
        if (const auto* found = firstNamed (*child, tag))
            return found;
    return nullptr;
}

// The first Clip element of a project file's XML.
inline const juce::XmlElement* firstClip (const juce::XmlElement& project)
{
    return firstNamed (project, "Clip");
}
} // namespace clipstretchtest

inline void clipStretchChecks()
{
    using namespace clipstretchtest;
    std::printf ("[93] Clip stretch: ratio 1 keeps the buffer; ratio 1.5 gives 1.5x; undo and redo keep the buffer and the bytes; save and load render the same and write version 6 (an unstretched project keeps version 4); split, trim and duplicate keep the positions; gain points and fades follow; 48 k to 44.1 k keeps the duration within 2 samples; a missing file keeps the parameters through load and save; dryRun changes nothing and adds no undo step; the refusals name the limit\n");
    tempFolder().getChildFile ("stretch").createDirectory();
    const auto wav = makeWav ("stretch/clip.wav", 48000.0, 2, 24000, 0.5f, 440.0);
    juce::String err;

    // 1. ratio 1 puts back the file's own buffer and plays what it played
    {
        Session s;
        s.addTrack (wav, "A", err);
        Editor ed (s);
        const auto original = s.tracks[0]->clips[0].audio;
        const auto before = mixOf (s, 0, 0, 24000);
        StretchParams p;
        StretchResult res;
        test::check (ed.stretchClip (0, 0, p, false, res, err) && s.tracks[0]->clips[0].audio == original && s.tracks[0]->clips[0].source == nullptr,
                     "ratio 1, pitch 0, no anchors: the very same buffer, and the source cleared");
        test::check (sameSamples (before, mixOf (s, 0, 0, 24000), 0, 24000), "ratio 1 plays exactly what it played");
    }

    // 2. ratio 1.5: the clip is 1.5 times as long, and the render reflects it
    {
        Session s;
        s.addTrack (wav, "B", err);
        Editor ed (s);
        StretchParams p;
        p.ratio = 1.5;
        StretchResult res;
        const bool ok = ed.stretchClip (0, 0, p, false, res, err);
        const auto& c = s.tracks[0]->clips[0];
        test::check (ok && c.length == 36000 && c.audio->getNumSamples() == 36000 && c.source != nullptr && c.stretch == 1.5,
                     test::fmt ("ratio 1.5: length %lld samples (expected 36000), audio %d", (long long) c.length, c.audio != nullptr ? c.audio->getNumSamples() : -1));
        test::check (res.lengthBefore == 24000 && res.lengthAfter == 36000 && res.ratio == 1.5 && res.offsetBefore == 0 && res.offsetAfter == 0,
                     "the result gives the lengths, the offsets and the ratio");
        RenderOptions o;
        o.folder = tempFolder().getChildFile ("stretch/render-b");
        o.folder.createDirectory();
        o.writeStems = false;
        RenderResult rr;
        test::check (s.renderStems (o, rr, err) && std::abs (rr.seconds - 0.75) < 0.001, "renderStems reflects the length: " + test::fmt ("%.4f s", rr.seconds));

        // 3. undo puts back the same buffer; redo gives the same buffer and the same bytes
        const auto stretched = s.tracks[0]->clips[0].audio;
        const auto stretchedMix = mixOf (s, 0, 0, 36000);
        test::check (ed.undo() && s.tracks[0]->clips[0].audio != nullptr && s.tracks[0]->clips[0].length == 24000 && s.tracks[0]->clips[0].source == nullptr,
                     "one undo restores the clip as it was");
        test::check (ed.redo() && s.tracks[0]->clips[0].audio == stretched && sameSamples (stretchedMix, mixOf (s, 0, 0, 36000), 0, 36000),
                     "redo gives the same buffer and identical render bytes");
    }

    // 4. save and load: the render is identical, the version is 6; an unstretched project keeps version 4 and no stretch attribute
    {
        Session s;
        s.addTrack (wav, "C", err);
        Editor ed (s);
        StretchParams p;
        p.ratio = 1.5;
        StretchResult res;
        ed.stretchClip (0, 0, p, false, res, err);
        const auto file = tempFolder().getChildFile ("stretch/roundtrip.olympus");
        test::check (s.save (file, err), "a stretched project saves: " + err);
        const auto xml = s.toXml (file);
        test::check (xml != nullptr && xml->getIntAttribute ("version") == 6, "a stretched project is written as version 6");
        Session t;
        test::check (t.load (file, err), "the stretched project loads: " + err);
        const auto& c = t.tracks[0]->clips[0];
        test::check (c.isStretched() && c.stretch == 1.5 && c.audio != nullptr && c.audio->getNumSamples() == 36000,
                     "the clip loads stretched, at its length");
        test::check (sameSamples (mixOf (s, 0, 0, 36000), mixOf (t, 0, 0, 36000), 0, 36000), "the loaded render is identical to the saved one");

        Session u;
        u.addTrack (wav, "D", err);
        const auto plain = u.toXml (tempFolder().getChildFile ("stretch/plain.olympus"));
        test::check (plain != nullptr && plain->getIntAttribute ("version") == 4 && ! plain->toString().contains (" stretch=") && ! plain->toString().contains ("<Warp"),
                     "an unstretched project keeps version 4 and writes no stretch attribute");
    }

    // 5. a warp anchor is saved as a Warp child and loads back with its values
    {
        Session s;
        s.addTrack (wav, "W", err);
        Editor ed (s);
        StretchParams p;
        p.ratio = 1.5;
        p.warp = { StretchWarp { 12000, 18000 } };
        StretchResult res;
        test::check (ed.stretchClip (0, 0, p, false, res, err), "a warped stretch is made: " + err);
        const auto file = tempFolder().getChildFile ("stretch/warp.olympus");
        s.save (file, err);
        const auto xml = s.toXml (file);
        const auto* clipXml = xml != nullptr ? firstClip (*xml) : nullptr;
        const auto* warp = clipXml != nullptr ? firstNamed (*clipXml, "Warp") : nullptr;
        test::check (warp != nullptr && warp->getIntAttribute ("source") == 12000 && warp->getIntAttribute ("out") == 18000,
                     "the anchor is written as a Warp child with its source and out samples");
        Session t;
        t.load (file, err);
        test::check (t.tracks[0]->clips[0].warp.size() == 1 && t.tracks[0]->clips[0].warp[0].out == 18000, "the anchor loads back");
    }

    // 6. split, trim and duplicate after a stretch keep the place in the audio
    {
        Session s;
        s.addTrack (wav, "S", err);
        Editor ed (s);
        StretchParams p;
        p.ratio = 2.0;
        StretchResult res;
        ed.stretchClip (0, 0, p, false, res, err);
        const auto before = mixOf (s, 0, 0, 48000);
        ed.splitClip (0, 0, 20000, err);
        const auto& clips = s.tracks[0]->clips;
        test::check (clips.size() == 2 && clips[1].offset == 20000 && clips[1].length == 28000 && clips[0].length == 20000,
                     "a split of a stretched clip cuts at the same audio sample");
        test::check (sameSamples (before, mixOf (s, 0, 0, 48000), 0, 48000), "the two pieces of a stretched clip play what it played");
        ed.trimEnd (0, 1, 40000, err);
        test::check (s.tracks[0]->clips[1].length == 20000, "a trim of the end moves the length in the stretched audio");
        ed.duplicateClip (0, 0, err);
        test::check (s.tracks[0]->clips.size() == 3 && s.tracks[0]->clips[2].audio == s.tracks[0]->clips[0].audio
                         && s.tracks[0]->clips[2].start == 20000,
                     "a duplicate shares the render and starts where the original ends (sample 20000, after the first piece)");
    }

    // 7. gain points and fades follow the audio (ratio 2: every sample position doubles)
    {
        Session s;
        s.addTrack (wav, "G", err);
        s.tracks[0]->clips[0].fadeIn = 2000;
        s.tracks[0]->clips[0].fadeOut = 3000;
        s.tracks[0]->clips[0].gainEnv = { ClipGainPoint { 6000, -6.0f }, ClipGainPoint { 18000, 3.0f } };
        Editor ed (s);
        StretchParams p;
        p.ratio = 2.0;
        StretchResult res;
        ed.stretchClip (0, 0, p, false, res, err);
        const auto& c = s.tracks[0]->clips[0];
        test::check (c.fadeIn == 4000 && c.fadeOut == 6000, "the fades are scaled with the length");
        test::check (c.gainEnv.size() == 2 && c.gainEnv[0].at == 12000 && c.gainEnv[1].at == 36000 && c.gainEnv[1].db == 3.0f,
                     "the gain points move to the same audio samples");
    }

    // 8. 48 kHz to 44.1 kHz: the stretched clip keeps its duration within 2 samples
    {
        Session s;
        s.addTrack (wav, "R", err);
        Editor ed (s);
        StretchParams p;
        p.ratio = 1.5;
        StretchResult res;
        ed.stretchClip (0, 0, p, false, res, err);
        const bool ok = s.adoptRate (44100.0, err);
        const auto& c = s.tracks[0]->clips[0];
        const juce::int64 expected = (juce::int64) std::llround (36000.0 * 44100.0 / 48000.0); // 33075
        test::check (ok && std::abs (c.length - expected) <= 2 && c.stretch == 1.5 && c.source != nullptr,
                     test::fmt ("adopting 44.1 kHz keeps the duration: %lld samples (expected %lld)", (long long) c.length, (long long) expected));
    }

    // 9. a missing file: the stretch and the positions are kept through load and save, and the clip is refused a stretch with a reason
    {
        const auto gone = makeWav ("stretch/gone.wav", 48000.0, 2, 24000, 0.5f, 440.0);
        Session s;
        s.addTrack (gone, "M", err);
        Editor ed (s);
        StretchParams p;
        p.ratio = 1.5;
        StretchResult res;
        ed.stretchClip (0, 0, p, false, res, err);
        const auto file = tempFolder().getChildFile ("stretch/missing.olympus");
        s.save (file, err);
        gone.deleteFile();
        Session t;
        t.load (file, err);
        const auto& c = t.tracks[0]->clips[0];
        test::check (c.audio == nullptr && c.stretch == 1.5 && c.length == 36000, "a missing file keeps the stretch and the saved length");
        const auto again = tempFolder().getChildFile ("stretch/missing-again.olympus");
        t.save (again, err);
        const auto xml = t.toXml (again);
        const auto* clipXml = xml != nullptr ? firstClip (*xml) : nullptr;
        test::check (clipXml != nullptr && clipXml->getDoubleAttribute ("stretch") == 1.5 && clipXml->getIntAttribute ("length") == 36000,
                     "saved again, the parameters and the length are written back unchanged");
        Editor te (t);
        StretchParams q;
        q.ratio = 2.0;
        test::check (! te.stretchClip (0, 0, q, false, res, err) && err.contains ("no audio"), "a clip with no audio is refused, with the reason");
    }

    // 9b. the missing file is found again: the clip is stretched as it was, at its positions, and plays the same samples; the folder rescan does
    // the same; undo and redo keep both states
    {
        const auto away = tempFolder().getChildFile ("stretch/away");
        away.createDirectory();
        const auto lost = makeWav ("stretch/lost.wav", 48000.0, 2, 24000, 0.5f, 440.0);
        const auto found = away.getChildFile ("lost.wav");
        lost.copyFileTo (found);
        Session s;
        s.addTrack (lost, "L", err);
        Editor ed (s);
        StretchParams p;
        p.ratio = 1.5;
        p.pitch = 2.0;
        p.warp = { StretchWarp { 12000, 20000 } };
        StretchResult res;
        test::check (ed.stretchClip (0, 0, p, false, res, err) && ed.trimStart (0, 0, 3000, err) && s.tracks[0]->clips[0].offset == 3000, "a stretched clip is trimmed by 3000 samples: " + err);
        const auto before = mixOf (s, 0, 0, 36000);
        const auto file = tempFolder().getChildFile ("stretch/lost.olympus");
        s.save (file, err);
        lost.deleteFile();
        const auto whole = [&] (const Session& t, const char* how)
        {
            const auto& c = t.tracks[0]->clips[0];
            test::check (c.file == found && c.audio != nullptr && c.audio->getNumSamples() == 36000 && c.source != nullptr && c.source->getNumSamples() == 24000 && c.start == 3000 && c.offset == 3000
                             && c.length == 33000 && c.stretch == 1.5 && c.pitch == 2.0 && c.warp.size() == 1 && c.warp[0].out == 20000,
                         std::string (how) + test::fmt (": 33000 samples from 3000, ratio 1.5, pitch 2 and the anchor are kept (length %lld)", (long long) c.length));
        };
        {
            Session t;
            t.load (file, err);
            Editor te (t);
            const int warned = t.warnings.size();
            test::check (te.relinkClipAudio (0, 0, found, err) && t.warnings.size() == warned, "the file is located, with no new warning: " + err);
            whole (t, "located");
            test::check (sameSamples (before, mixOf (t, 0, 0, 36000), 0, 36000), "the relinked clip plays what it played before the file was lost");
            test::check (te.undo() && t.tracks[0]->clips[0].audio == nullptr && t.tracks[0]->clips[0].stretch == 1.5 && te.redo(), "undo loses the audio again and keeps the stretch");
            whole (t, "after a redo");
        }
        {
            Session t;
            t.load (file, err);
            test::check (t.rescanMissingAudio (away, err) == 1, "the folder rescan finds it");
            whole (t, "found by the rescan");
            test::check (sameSamples (before, mixOf (t, 0, 0, 36000), 0, 36000), "and plays the same samples");
        }
        // a file too short for the anchor cannot take the stretch: it plays as it is, and a warning says so
        {
            const auto brief = makeWav ("stretch/brief.wav", 48000.0, 2, 10000, 0.5f, 440.0);
            Session t;
            t.load (file, err);
            Editor te (t);
            test::check (te.relinkClipAudio (0, 0, brief, err), "another, shorter file is chosen: " + err);
            const auto& c = t.tracks[0]->clips[0];
            test::check (! c.isStretched() && c.source == nullptr && c.warp.empty() && c.audio != nullptr && c.audio->getNumSamples() == 10000 && c.offset == 3000 && c.length == 7000,
                         test::fmt ("the stretch it cannot take is dropped: offset 3000, length %lld of 10000 samples", (long long) c.length));
            test::check (t.warnings.joinIntoString ("\n").contains ("the stretch is not used (the warp anchors must be inside the clip"), "and a warning gives the reason: " + t.warnings.joinIntoString (" / "));
        }
    }

    // 10. dryRun gives the result and changes nothing: no clip, no revision, no undo step
    {
        Session s;
        s.addTrack (wav, "Y", err);
        Editor ed (s);
        const auto revision = s.revision.load();
        StretchParams p;
        p.ratio = 2.0;
        StretchResult res;
        test::check (ed.stretchClip (0, 0, p, true, res, err) && res.lengthAfter == 48000 && res.lengthBefore == 24000, "a dryRun gives the lengths");
        const auto& c = s.tracks[0]->clips[0];
        test::check (c.length == 24000 && c.audio != nullptr && c.source == nullptr && s.revision.load() == revision && ! ed.canUndo(),
                     "a dryRun changes no clip, no revision and adds no undo step");
    }

    // 11. the refusals: each one names its limit and changes nothing
    {
        Session s;
        s.addTrack (wav, "R2", err);
        const int midi = Editor (s).addMidiTrack ("Keys");
        Editor ed (s);
        StretchResult res;
        const auto refused = [&] (int track, int clip, StretchParams p, const char* part)
        {
            juce::String e;
            const bool ok = ed.stretchClip (track, clip, p, false, res, e);
            return ! ok && e.contains (part);
        };
        StretchParams p;
        p.ratio = 0.1;
        test::check (refused (0, 0, p, "0.25"), "a ratio of 0.1 is refused, the range named");
        p.ratio = 4.5;
        test::check (refused (0, 0, p, "0.25 to 4"), "a ratio of 4.5 is refused");
        p.ratio = std::nan ("");
        test::check (refused (0, 0, p, "finite"), "a NaN ratio is refused");
        p = StretchParams();
        p.pitch = 30.0;
        test::check (refused (0, 0, p, "semitones"), "a pitch of +30 is refused, the range named");
        p = StretchParams();
        p.warp = { StretchWarp { 12000, 18000 }, StretchWarp { 6000, 9000 } };
        test::check (refused (0, 0, p, "warp"), "warp anchors out of order are refused");
        p = StretchParams();
        p.warp = { StretchWarp { 100, 500 } };
        test::check (refused (0, 0, p, "segment"), "a warp segment stretching by 5 is refused");
        p = StretchParams();
        test::check (refused (9, 0, p, "No track"), "a track that is not there is refused");
        test::check (refused (0, 9, p, "No clip"), "a clip that is not there is refused");
        test::check (refused (midi, 0, p, "MIDI track"), "a MIDI track is refused, with the reason");
        test::check (s.tracks[0]->clips[0].length == 24000 && s.tracks[0]->clips[0].audio != nullptr && s.tracks[0]->clips[0].source == nullptr,
                     "the refusals change nothing");
        test::check (stretchProblem (400000000, 48000.0, 1.0, 0.0, {}).contains ("two hours"), "a result over two hours is refused (checked on the limit's function)");
        test::check (stretchProblem (24000, 48000.0, 1.0, 0.0, {}).isEmpty(), "a plain ratio 1 is accepted by the same check");
    }

    // 12. the render is shared: a second clip stretched the same way takes the first one's buffer
    {
        Session s;
        s.addTrack (wav, "K", err);
        Editor ed (s);
        StretchParams p;
        p.ratio = 1.5;
        StretchResult res;
        ed.stretchClip (0, 0, p, false, res, err);
        ed.duplicateClip (0, 0, err);
        test::check (ed.stretchClip (0, 1, p, false, res, err) && s.tracks[0]->clips[1].audio == s.tracks[0]->clips[0].audio,
                     "a clip stretched with the same parameters shares the cached render");
    }
}
