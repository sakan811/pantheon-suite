// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Dsp/Edits.h"
#include "Dsp/Missed.h"
#include "Dsp/PitchAnalysis.h"
#include "Dsp/Plan.h"
#include "Dsp/Psola.h"
#include "Dsp/Segmenter.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <cstdint>
#include <map>
#include <limits>
#include <memory>
#include <functional>
#include <optional>
#include <utility>

// One recording and everything done to it. No interface in here: the editor, the tests and the player all talk to this.
//
//   source    the audio as loaded, never changed
//   contour   the detected pitch of every 5 ms frame, found once (analyse), and the stretches the user pointed at (found)
//   notes     the cut of the contour into notes, and what has been done to each: the only thing an edit changes
//   output    source with the edited stretches replaced; rebuilt for the part an edit touches (changed), so a drag is cheap
//
// Everything is used from the message thread except `output`, which the player reads on the audio thread under `outputLock`.
namespace orpheus
{
// The last Correct all, kept so that AMOUNT can re-apply it: the notes before it (`source`), the notes it made (`result`), and the key it was made with.
// It is part of the state, so undo and redo carry it: after an AMOUNT drag is undone, the amount it went back to is live again.
struct CorrectAll
{
    std::vector<Note> source, result;
    Key key;
    float amount = 1.0f;
};

struct EditState
{
    std::vector<Note> notes;
    std::vector<NoteSpan> found; // the stretches a pitch was found in by hand (Missed.h), in order
    Key key;
    double glideMs = 30.0;
    std::shared_ptr<const CorrectAll> correction; // null, or the last Correct all: live while the notes are still its result

    // The same notes, key and glide (what "unsaved" means: undoing back to the saved state is clean again).
    bool operator== (const EditState& o) const noexcept
    {
        const auto same = [] (double a, double b) { return ! (a < b) && ! (b < a); };
        if (notes.size() != o.notes.size() || key.root != o.key.root || key.scale != o.key.scale || ! same (key.a4Hz, o.key.a4Hz) || ! same (glideMs, o.glideMs))
            return false;
        for (size_t i = 0; i < notes.size(); ++i)
            if (! notes[i].identicalTo (o.notes[i]))
                return false;
        return sameSpans (found, o.found);
    }
    static bool sameSpans (const std::vector<NoteSpan>& a, const std::vector<NoteSpan>& b) noexcept
    {
        return std::equal (a.begin(), a.end(), b.begin(), b.end(), [] (const NoteSpan& p, const NoteSpan& q) { return p.start == q.start && p.end == q.end; });
    }
};

// Which voices the pitch tracker looks for. A narrower range cannot jump an octave to a pitch outside it, which is what a low voice
// with a strong second harmonic, or a high one with a weak fundamental, does with the full range.
inline constexpr int kNumVoiceRanges = 4;
inline constexpr const char* kVoiceRangeNames[kNumVoiceRanges] = { "wide", "low", "mid", "high" };

inline AnalysisSettings analysisSettingsFor (int range)
{
    AnalysisSettings s; // wide: the tracker's own 65 to 1100 Hz
    switch (range)
    {
        case 1: s.minHz = 65.0;  s.maxHz = 400.0;  break;  // bass, baritone, a low speaking voice
        case 2: s.minHz = 100.0; s.maxHz = 700.0;  break;  // tenor, alto, most singers
        case 3: s.minHz = 200.0; s.maxHz = 1100.0; break;  // soprano, a child
        default: break;
    }
    return s;
}

class Session
{
public:
    struct Analysis
    {
        Contour contour;
        std::vector<double> marks;
        std::vector<Note> notes;
        Key key;
        int range = 0;                  // the voice range it was found with
    };

    // ---- the recording --------------------------------------------------------------------------------------------------
    juce::AudioBuffer<float> source, output;
    juce::SpinLock outputLock;
    double sampleRate = 48000.0;
    juce::File file;
    std::vector<float> mono;            // the channels averaged: what is analysed
    std::vector<float> peakMin, peakMax; // the waveform for drawing, one pair per kPeakBlock samples

    Contour contour;                    // the detected pitch, with the stretches of `found` laid over it
    std::vector<double> marks;
    std::vector<Note> notes;
    std::vector<NoteSpan> found;        // see EditState::found; setFound changes it
    Key key;
    double glideMs = 30.0;
    int voiceRange = 0;                 // the range the next analysis uses (kVoiceRangeNames)
    int analysedRange = 0;              // the range the current contour was found with
    Plan plan;
    std::atomic<int> version { 0 };     // counts changes; the editor repaints when it moves

    static constexpr int kPeakBlock = 128;

    bool isLoaded() const noexcept { return source.getNumSamples() > 0; }
    bool isAnalysed() const noexcept { return contour.numFrames() > 0; }
    int numSamples() const noexcept { return source.getNumSamples(); }
    double seconds() const noexcept { return sampleRate > 0 ? numSamples() / sampleRate : 0.0; }

    // Reads an audio file (anything JUCE can decode) into `audio`, touching nothing of the session: a file that cannot be read leaves
    // the open recording, its analysis and its edits as they were.
    static bool read (const juce::File& f, juce::AudioBuffer<float>& audio, double& rate, juce::String& error)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (f));
        if (reader == nullptr || reader->lengthInSamples <= 0 || reader->numChannels == 0)
        {
            error = "Cannot read " + f.getFileName() + " as audio.";
            return false;
        }
        if (reader->lengthInSamples > (juce::int64) 1 << 28)
        {
            error = f.getFileName() + " is too long.";
            return false;
        }
        const int channels = (int) std::min<unsigned> (reader->numChannels, 2), n = (int) reader->lengthInSamples;
        audio.setSize (channels, n);
        reader->read (&audio, 0, n, 0, true, channels > 1);
        for (int ch = 0; ch < channels; ++ch) // a float file can hold NaN or infinity, which would spoil every number after it
            for (auto* x = audio.getWritePointer (ch), *end = x + n; x != end; ++x)
                if (! std::isfinite (*x)) *x = 0.0f;
        rate = reader->sampleRate;
        return true;
    }

    // read, then adoptAudio. Resets the session (only if the file could be read).
    bool load (const juce::File& f, juce::String& error)
    {
        juce::AudioBuffer<float> in;
        double rate = 0.0;
        if (! read (f, in, rate, error))
            return false;
        adoptAudio (std::move (in), rate, f);
        return true;
    }

    // The channels averaged: what is analysed.
    static std::vector<float> mixDown (const juce::AudioBuffer<float>& audio)
    {
        const int n = audio.getNumSamples(), channels = audio.getNumChannels();
        std::vector<float> mixed ((size_t) n, 0.0f);
        for (int ch = 0; ch < channels; ++ch)
            juce::FloatVectorOperations::addWithMultiply (mixed.data(), audio.getReadPointer (ch), 1.0f / (float) channels, n);
        return mixed;
    }

    // A cheap identity of a recording, written into the project: the length and 4096 samples spread evenly over it, hashed (FNV-1a). A
    // project made for another take, or for the same file after it was edited, does not match; reading the file again gives the same text.
    static juce::String fingerprintOf (const std::vector<float>& monoSamples)
    {
        std::uint64_t h = 1469598103934665603ull;
        const auto mix = [&h] (std::uint64_t v)
        {
            for (int k = 0; k < 8; ++k)
            {
                h ^= (v >> (8 * k)) & 0xffu;
                h *= 1099511628211ull;
            }
        };
        const std::uint64_t n = monoSamples.size();
        mix (n);
        constexpr std::uint64_t probes = 4096;
        for (std::uint64_t i = 0; n > 0 && i < probes; ++i)
            mix ((std::uint64_t) (std::int64_t) std::llround ((double) monoSamples[(size_t) (n * i / probes)] * 1048576.0));
        return juce::String::toHexString ((juce::int64) h);
    }

    // For tests and for anything that already has samples.
    void adoptAudio (juce::AudioBuffer<float>&& audio, double rate, const juce::File& from = {})
    {
        const int n = audio.getNumSamples();
        auto mixed = mixDown (audio);
        const int blocks = (n + kPeakBlock - 1) / kPeakBlock;
        std::vector<float> lows ((size_t) blocks, 0.0f), highs ((size_t) blocks, 0.0f);
        for (int b = 0; b < blocks; ++b)
        {
            const int begin = b * kPeakBlock, end = std::min (n, begin + kPeakBlock);
            float lo = 0.0f, hi = 0.0f;
            for (int i = begin; i < end; ++i)
            {
                lo = std::min (lo, mixed[(size_t) i]);
                hi = std::max (hi, mixed[(size_t) i]);
            }
            lows[(size_t) b] = lo;
            highs[(size_t) b] = hi;
        }
        juce::AudioBuffer<float> copy; // made before the lock: a whole-file copy would hold the audio thread up
        copy.makeCopyOf (audio);
        {
            // the player reads source and output on the audio thread: only the swap is done under its lock
            const juce::SpinLock::ScopedLockType lock (outputLock);
            source = std::move (audio);
            output = std::move (copy);
        }
        sampleRate = rate;
        file = from;
        contour = {};
        marks.clear();
        detected = {};
        detectedMarks.clear();
        pieces.clear();
        found.clear();
        notes.clear();
        plan = {};
        undoStack.clear();
        held.reset();
        redoStack.clear();
        key = {};
        glideMs = 30.0;
        correction.reset();
        markSaved();
        mono = std::move (mixed);
        peakMin = std::move (lows);
        peakMax = std::move (highs);
        ++version;
    }

    // ---- analysis ---------------------------------------------------------------------------------------------------
    // The heavy part, a pure function of the samples: safe to run on another thread. `progress` returns false to cancel.
    static Analysis analyse (const std::vector<float>& monoSamples, double rate, const std::function<bool (float)>& progress = {}, int range = 0)
    {
        Analysis a;
        a.range = range;
        a.contour = PitchAnalyzer::analyse (monoSamples.data(), (int) monoSamples.size(), rate, analysisSettingsFor (range), progress);
        if (a.contour.numFrames() == 0)
            return a;
        a.marks = Psola::findMarks (monoSamples.data(), (int) monoSamples.size(), a.contour);
        // the fit is quadratic in the length of a voiced stretch: it checks for a cancel as well (progress returns false to cancel)
        const Segmenter::Cancel cancelled = progress ? Segmenter::Cancel ([&progress] { return ! progress (1.0f); }) : Segmenter::Cancel();
        for (const auto& span : Segmenter::segment (a.contour, {}, cancelled))
            a.notes.push_back (makeNote (a.contour, span.start, span.end));
        const auto guess = detectKeyAuto (a.notes);
        a.key.root = guess.root;
        a.key.scale = guess.minor ? kMinor : kMajor;
        a.key.a4Hz = 440.0; // detected, not applied: the singer decides whether the song is tuned to 440
        return a;
    }

    void adopt (Analysis&& a)
    {
        contour = std::move (a.contour);
        marks = std::move (a.marks);
        detected = contour;
        detectedMarks = marks;
        pieces.clear();
        found.clear();
        notes = std::move (a.notes);
        key = a.key;
        glideMs = 30.0;
        analysedRange = a.range;
        correction.reset();
        undoStack.clear();
        held.reset();
        redoStack.clear();
        changedAll();
        markSaved();
    }

    // ---- editing ----------------------------------------------------------------------------------------------------
    EditState state() const { return { notes, found, key, glideMs, correction }; }

    // The last Correct all is live while the notes are still exactly what it made and the key is still the one it was made with. A hand
    // edit (any change to a note, a split, a key or tuning change) ends it, and undoing that edit brings it back.
    bool correctLive() const
    {
        if (correction == nullptr || correction->result.size() != notes.size() || correction->key.root != key.root || correction->key.scale != key.scale
            || correction->key.a4Hz != key.a4Hz)
            return false;
        for (size_t i = 0; i < notes.size(); ++i)
            if (! notes[i].identicalTo (correction->result[i]))
                return false;
        return true;
    }

    // The amount of the last Correct all while it is live (above).
    std::optional<float> liveAmount() const { return correctLive() ? std::optional<float> (correction->amount) : std::nullopt; }

    // Call before changing anything: what undo returns to. A change in several steps (a drag) calls it once, at the start.
    void pushUndo()
    {
        endHold();
        recordUndo (state());
    }

    // A knob's move is one undo step, and none when it changes nothing (a click, or a drag back to where it was). holdUndo() before every change of the move
    // keeps the state before the first; endHold() puts it on the stack when the move ends. Any other edit, an undo or a redo that comes in between ends it
    // first, so the steps stay in order, and new notes (a file, an analysis) drop it with the rest of the history.
    void holdUndo()
    {
        if (! held.has_value())
            held = state();
    }
    void endHold()
    {
        if (const auto before = std::exchange (held, std::nullopt); before.has_value() && ! (state() == *before))
            recordUndo (*before);
    }

    // The same for a change made in one go: one that changed nothing leaves no step and keeps redo.
    void recordIfChanged (const EditState& before)
    {
        if (! (state() == before))
            recordUndo (before);
    }

    // Puts `before` on the undo stack (and clears redo): for a change that is made in steps, where the state before it is taken first.
    void recordUndo (const EditState& before)
    {
        undoStack.push_back (before);
        if (undoStack.size() > 200)
            undoStack.erase (undoStack.begin());
        redoStack.clear();
    }

    // "Unsaved": the notes, key or glide differ from what was last saved or loaded (markSaved). Undoing back to it is clean again.
    void markSaved() { saved = state(); }
    void markUnsaved() { saved.glideMs = -1.0; } // no real state has this glide: the session counts as changed until the next markSaved
    bool dirty() const { return isAnalysed() && ! (state() == saved); }

    bool canUndo() const noexcept { return ! undoStack.empty(); }
    bool canRedo() const noexcept { return ! redoStack.empty(); }

    bool undo()
    {
        endHold();
        return step (undoStack, redoStack);
    }
    bool redo()
    {
        endHold();
        return step (redoStack, undoStack);
    }

    // The notes (or the key) have been changed by the caller: rebuild the plan and the audio for frames [first, last].
    void changed (int firstFrame, int lastFrame)
    {
        if (! isAnalysed())
            return;
        plan = Plan::build (contour, notes, glideMs);
        const int margin = (int) std::lround (std::max (glideMs / 2.0, Plan::transitionMs) * 0.001 * sampleRate / contour.hop) + 3; // TRANSITION reaches back into the note before
        const double hop = contour.hop;
        const int a = (int) std::max (0.0, (firstFrame - margin) * hop - hop), b = (int) std::min ((double) numSamples(), (lastFrame + margin) * hop + hop);
        renderRange (a, b);
        ++version;
    }

    void changedAll() { changed (0, contour.numFrames()); }

    // Frames touched by notes[i], for `changed`.
    void changedNote (size_t i) { changed (notes[i].start, notes[i].end); }

    // Adds a note the detector missed, in the gap between notes at `frame`: the tracker looks again there with laxer limits (Missed.h). The note is
    // an ordinary one from then on. Returns its index, or -1, and nothing changes, when a note is there already or no pitch can be found.
    int addMissedNote (int frame)
    {
        if (! isAnalysed() || frame < 0 || frame >= contour.numFrames() || edit::noteAt (notes, frame) >= 0)
            return -1;
        size_t at = 0;
        while (at < notes.size() && notes[at].start <= frame)
            ++at;
        int gapStart = at > 0 ? notes[at - 1].end : 0, gapEnd = at < notes.size() ? notes[at].start : contour.numFrames();
        // A stretch that another note still uses (a piece of an added note was removed) keeps its frames and its pitch: pointed at, it gives the note back; else it bounds
        // the search.
        for (const auto& s : found)
            if (isUsed (s, notes))
            {
                if (frame >= s.start && frame < s.end)
                    return addPiece (at, std::max (gapStart, s.start), std::min (gapEnd, s.end));
                if (s.end <= frame)
                    gapStart = std::max (gapStart, s.end);
                else
                    gapEnd = std::min (gapEnd, s.start);
            }
        const auto span = missed::findAt (mono.data(), (int) mono.size(), contour, gapStart, gapEnd, frame, analysisSettingsFor (analysedRange));
        if (span.end <= span.start)
            return -1;
        endHold();
        const auto before = state();
        auto spans = found;
        // a project written by hand can hold a stretch without a note: the new one replaces what it touches
        spans.erase (std::remove_if (spans.begin(), spans.end(), [&span] (const NoteSpan& s) { return s.start < span.end && s.end > span.start; }), spans.end());
        spans.insert (std::find_if (spans.begin(), spans.end(), [&span] (const NoteSpan& s) { return s.start > span.start; }), span);
        setFound (std::move (spans));
        int voiced = 0;
        for (int f = span.start; f < span.end; ++f)
            voiced += contour.isVoiced (f) ? 1 : 0;
        if (voiced < missed::kMinFrames) // seen from the wider search, gone when measured on its own
        {
            setFound (before.found);
            return -1;
        }
        recordUndo (before);
        notes.insert (notes.begin() + (long) at, makeNote (contour, span.start, span.end));
        changedNote (at);
        return (int) at;
    }

    // Whether a note was added by hand (addMissedNote), is a piece of one, or several such merged: it begins and ends in stretches of `found`, and nothing was
    // sung between them. Merged with a detected note it is that one's.
    bool isAddedNote (size_t i) const
    {
        if (i >= notes.size())
            return false;
        const auto& n = notes[i];
        const auto inStretch = [this] (int f) { return std::any_of (found.begin(), found.end(), [f] (const NoteSpan& s) { return f >= s.start && f < s.end; }); };
        if (! inStretch (n.start) || ! inStretch (n.end - 1))
            return false;
        for (int f = n.start; f < n.end; ++f)
            if (contour.isVoiced (f) && ! inStretch (f))
                return false;
        return true;
    }

    // Takes those of the notes that were added by hand away again, as one step to undo, and with the last note in a stretch the pitch found for it; detected notes
    // among `which` are left alone. False, and nothing changes, when none was added by hand.
    bool removeAddedNotes (const std::vector<size_t>& which)
    {
        std::vector<Note> gone, left;
        for (size_t i = 0; i < notes.size(); ++i)
            (std::find (which.begin(), which.end(), i) != which.end() && isAddedNote (i) ? gone : left).push_back (notes[i]);
        if (gone.empty())
            return false;
        pushUndo();
        int first = gone.front().start, last = gone.back().end;
        auto spans = found;
        spans.erase (std::remove_if (spans.begin(), spans.end(), [&] (const NoteSpan& s)
                                     {
                                         const bool touched = std::any_of (gone.begin(), gone.end(), [&s] (const Note& n) { return overlap (n, s); });
                                         if (! touched || isUsed (s, left))
                                             return false;
                                         first = std::min (first, s.start);
                                         last = std::max (last, s.end);
                                         return true;
                                     }),
                     spans.end());
        notes = std::move (left);
        setFound (std::move (spans));
        changed (first, last);
        return true;
    }

    static std::vector<Note> snappedTo (const std::vector<Note>& source, const Key& key, float amount)
    {
        auto out = source;
        for (auto& n : out)
            edit::snap (n, key, amount);
        return out;
    }

    // Applies amount (0..1) of the pull towards the scale to every note, keeping the rest of what was done to them; or, given notes, to those.
    // Correct all (no notes given) is kept as a CorrectAll so that AMOUNT can re-apply it. While the last one is still live, it works from the
    // notes before that one, so pressing it again replaces the result rather than pulling the already-corrected notes further.
    void correct (float amount, const std::vector<size_t>& which = {})
    {
        endHold();
        const auto before = state();
        if (which.empty())
        {
            auto c = std::make_shared<CorrectAll>();
            c->source = correctLive() ? correction->source : notes;
            c->key = key;
            c->amount = amount;
            c->result = snappedTo (c->source, key, amount);
            notes = c->result;
            correction = std::move (c);
            changedAll();
            recordIfChanged (before);
            return;
        }
        correction.reset();
        for (const auto i : which)
            edit::snap (notes[i], key, amount);
        changedAll();
        recordIfChanged (before);
    }

    // AMOUNT moved while the last Correct all is live: it is applied again from the notes before it. Each call is one change of the notes; the
    // caller takes one undo step for a drag (holdUndo before each call, endHold after the last). False, and nothing changes, when not live.
    bool recorrect (float amount)
    {
        if (! correctLive())
            return false;
        auto c = std::make_shared<CorrectAll> (*correction);
        c->amount = amount;
        c->result = snappedTo (c->source, key, amount);
        int first = 0, last = 0;
        const bool differ = differingFrames (notes, c->result, first, last);
        notes = c->result;
        correction = std::move (c);
        if (differ)
            changed (first, last);
        else
            ++version;
        return true;
    }

    void resetNotes (const std::vector<size_t>& which = {})
    {
        endHold();
        const auto before = state();
        if (which.empty())
            for (auto& n : notes)
                n.reset();
        else
            for (const auto i : which)
                notes[i].reset();
        changedAll();
        recordIfChanged (before);
    }

    // The frame range in which two note lists differ (both lists' notes), or false if they are equal.
    static bool differingFrames (const std::vector<Note>& a, const std::vector<Note>& b, int& first, int& last)
    {
        const auto same = [] (const Note& x, const Note& y) { return x.identicalTo (y); };
        size_t head = 0;
        while (head < a.size() && head < b.size() && same (a[head], b[head]))
            ++head;
        if (head == a.size() && head == b.size())
            return false;
        size_t tail = 0;
        while (tail < a.size() - head && tail < b.size() - head && same (a[a.size() - 1 - tail], b[b.size() - 1 - tail]))
            ++tail;
        first = std::numeric_limits<int>::max();
        last = 0;
        for (const auto* list : { &a, &b })
            for (size_t i = head; i + tail < list->size(); ++i)
            {
                first = std::min (first, (*list)[i].start);
                last = std::max (last, (*list)[i].end);
            }
        if (first > last)
        {
            first = last = (head < a.size() ? a[head].start : (a.empty() ? 0 : a.back().end));
        }
        return true;
    }

    // ---- output -----------------------------------------------------------------------------------------------------
    // Rebuilds the stretches of the output that overlap [a, b) samples from the plan.
    void renderRange (int a, int b)
    {
        if (! isAnalysed())
            return;
        std::vector<const float*> src;
        for (int ch = 0; ch < source.getNumChannels(); ++ch)
            src.push_back (source.getReadPointer (ch));
        auto r = Psola::render (src, numSamples(), contour, marks, plan, a, b);
        const juce::SpinLock::ScopedLockType lock (outputLock);
        for (int ch = 0; ch < output.getNumChannels(); ++ch)
            std::copy (r.data[(size_t) ch].begin(), r.data[(size_t) ch].end(), output.getWritePointer (ch) + r.start);
    }

    // The highest sample of the corrected audio, linear (1.0 = 0 dBFS). Gain up to +12 dB and the re-spaced grains can take it past full scale;
    // a WAV cannot hold that. Cached until the session changes: the window asks on every repaint. Message thread only.
    float outputPeak() const
    {
        const int v = version.load();
        if (peakVersion != v)
        {
            float peak = 0.0f;
            for (int ch = 0; ch < output.getNumChannels(); ++ch)
            {
                const auto range = juce::FloatVectorOperations::findMinAndMax (output.getReadPointer (ch), output.getNumSamples());
                peak = std::max ({ peak, std::fabs (range.getStart()), std::fabs (range.getEnd()) });
            }
            peakCache = peak;
            peakVersion = v;
        }
        return peakCache;
    }

    // ---- files ------------------------------------------------------------------------------------------------------
    // The corrected audio as a 24-bit WAV at the rate of the source. It is written to a temporary file next to the target and moved
    // over it when complete, so a failure (a full disk, a lost volume) leaves an existing file as it was. `output` is read without
    // `outputLock`: only this thread writes it, and the audio thread only reads, so there is nothing to exclude and the audio is not held up.
    bool exportWav (const juce::File& to, juce::String& error)
    {
        juce::TemporaryFile temp (to);
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream (temp.getFile().createOutputStream());
            if (stream == nullptr)
            {
                error = "Cannot write " + to.getFullPathName();
                return false;
            }
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (sampleRate).withNumChannels (output.getNumChannels()).withBitsPerSample (24));
            if (writer == nullptr)
            {
                error = "Cannot create a WAV writer.";
                return false;
            }
            if (! writer->writeFromAudioSampleBuffer (output, 0, output.getNumSamples()))
            {
                error = "Writing failed.";
                return false;
            }
        } // the writer is gone here: the file is complete
        if (! temp.overwriteTargetFileWithTemporary())
        {
            error = "Cannot replace " + to.getFullPathName();
            return false;
        }
        return true;
    }

    // The edit, as XML: the notes and the key. The audio is not in it, only where to find it (the absolute path, the path relative to the
    // project's folder when `projectFile` is given, since a project and its audio are usually moved together) and a fingerprint of it.
    std::unique_ptr<juce::XmlElement> toXml (const juce::File& projectFile = {}) const
    {
        auto xml = std::make_unique<juce::XmlElement> ("Orpheus");
        xml->setAttribute ("version", 1);
        xml->setAttribute ("source", file.getFullPathName());
        if (projectFile != juce::File())
            xml->setAttribute ("sourceRelative", file.getRelativePathFrom (projectFile.getParentDirectory()));
        xml->setAttribute ("fingerprint", fingerprintOf (mono));
        xml->setAttribute ("frames", contour.numFrames());
        xml->setAttribute ("range", analysedRange);
        xml->setAttribute ("root", key.root);
        xml->setAttribute ("scale", key.scale);
        xml->setAttribute ("a4", key.a4Hz);
        xml->setAttribute ("glide", glideMs);
        for (const auto& s : found)
        {
            auto* e = xml->createNewChildElement ("Found");
            e->setAttribute ("start", s.start);
            e->setAttribute ("end", s.end);
        }
        for (const auto& n : notes)
        {
            auto* e = xml->createNewChildElement ("Note");
            e->setAttribute ("start", n.start);
            e->setAttribute ("end", n.end);
            e->setAttribute ("target", (double) n.target);
            e->setAttribute ("drift", (double) n.drift);
            e->setAttribute ("vibrato", (double) n.vibrato);
            e->setAttribute ("formant", (double) n.formant);
            e->setAttribute ("gain", (double) n.gainDb);
            e->setAttribute ("transition", (double) n.transition);
        }
        return xml;
    }

    // Where the audio of a project is: next to the project (by the relative path) if it is there, else where it was.
    static juce::File sourceOf (const juce::XmlElement& xml, const juce::File& projectFile)
    {
        const auto relative = xml.getStringAttribute ("sourceRelative");
        if (relative.isNotEmpty() && projectFile != juce::File())
            if (const auto moved = projectFile.getParentDirectory().getChildFile (relative); moved.existsAsFile())
                return moved;
        return juce::File (xml.getStringAttribute ("source"));
    }

    // Puts a saved edit onto the analysed recording. The notes are the saved ones (their centres are measured again from the
    // contour, so a target that was an exact pitch stays one). Returns false if the project is not for this recording: another
    // frame count, or another fingerprint (a project from before the fingerprint has none and is checked by the frame count alone).
    // Notes are put in order and a note that overlaps the one before it is dropped; values are held to what the editor can make.
    bool applyXml (const juce::XmlElement& xml)
    {
        if (! xml.hasTagName ("Orpheus") || xml.getIntAttribute ("frames") != contour.numFrames())
            return false;
        if (const auto fingerprint = xml.getStringAttribute ("fingerprint"); fingerprint.isNotEmpty() && fingerprint != fingerprintOf (mono))
            return false;
        const auto number = [] (const juce::XmlElement& e, const char* name, double fallback, double lo, double hi)
        {
            const double v = e.getDoubleAttribute (name, fallback);
            return std::isfinite (v) ? juce::jlimit (lo, hi, v) : fallback;
        };
        for (const auto* e : xml.getChildWithTagNameIterator ("Note"))
            if (const int s = e->getIntAttribute ("start"), t = e->getIntAttribute ("end"); s < 0 || t <= s || t > contour.numFrames())
                return false; // before anything is changed
        std::vector<NoteSpan> spans; // a project from before notes could be added has none
        for (const auto* e : xml.getChildWithTagNameIterator ("Found"))
            if (const int s = e->getIntAttribute ("start"), t = e->getIntAttribute ("end"); s >= (spans.empty() ? 0 : spans.back().end) && t - s >= missed::kMinFrames && t - s <= 2 * missed::reachFrames (contour)
                                                                                                && t <= contour.numFrames()) // what findAt can give
                spans.push_back ({ s, t });
        setFound (std::move (spans)); // first: the centre of a note is measured on the contour
        std::vector<Note> loaded;
        for (const auto* e : xml.getChildWithTagNameIterator ("Note"))
        {
            const int s = e->getIntAttribute ("start"), t = e->getIntAttribute ("end");
            bool sung = false;
            for (int f = s; f < t && ! sung; ++f)
                sung = contour.isVoiced (f);
            if (! sung)
                continue; // an added note whose <Found> is lost: there is nothing to play
            Note n = makeNote (contour, s, t);
            n.target = (float) number (*e, "target", n.centre, -1.0e6, 1.0e6);
            n.clampTarget();
            n.drift = (float) number (*e, "drift", 0.0, 0.0, 1.0);
            n.vibrato = (float) number (*e, "vibrato", 1.0, 0.0, 2.0);
            n.formant = (float) number (*e, "formant", 0.0, -12.0, 12.0);
            n.gainDb = (float) number (*e, "gain", 0.0, -12.0, 12.0);
            n.transition = (float) number (*e, "transition", 0.0, 0.0, 1.0); // a project from before the attribute opens at 0
            loaded.push_back (n);
        }
        std::stable_sort (loaded.begin(), loaded.end(), [] (const Note& a, const Note& b) { return a.start < b.start; });
        loaded.erase (std::remove_if (loaded.begin(), loaded.end(), [last = 0] (const Note& n) mutable
                                      {
                                          if (n.start < last)
                                              return true;
                                          last = n.end;
                                          return false;
                                      }),
                      loaded.end());
        notes = std::move (loaded);
        key.root = juce::jlimit (0, 11, xml.getIntAttribute ("root"));
        key.scale = juce::jlimit (0, kNumScales - 1, xml.getIntAttribute ("scale"));
        key.a4Hz = number (xml, "a4", 440.0, kMinA4Hz, kMaxA4Hz);
        glideMs = number (xml, "glide", 30.0, 0.0, 200.0);
        correction.reset();
        undoStack.clear();
        held.reset();
        redoStack.clear();
        changedAll();
        markSaved();
        return true;
    }

private:
    int addPiece (size_t at, int start, int end)
    {
        int voiced = 0;
        for (int f = start; f < end; ++f)
            voiced += contour.isVoiced (f) ? 1 : 0;
        if (voiced < missed::kMinFrames)
            return -1;
        pushUndo();
        notes.insert (notes.begin() + (long) at, makeNote (contour, start, end));
        changedNote (at);
        return (int) at;
    }
    static bool overlap (const Note& n, const NoteSpan& s) { return n.start < s.end && n.end > s.start; }
    static bool isUsed (const NoteSpan& s, const std::vector<Note>& by)
    {
        return std::any_of (by.begin(), by.end(), [&s] (const Note& n) { return overlap (n, s); });
    }
    // The contour and the marks are the detected ones with these stretches laid over them.
    void setFound (std::vector<NoteSpan> spans)
    {
        if (EditState::sameSpans (spans, found))
            return;
        found = std::move (spans);
        contour = detected;
        marks = detectedMarks;
        for (const auto& s : found)
        {
            auto it = pieces.find ({ s.start, s.end });
            if (it == pieces.end())
                it = pieces.emplace (std::pair { s.start, s.end }, missed::measure (mono.data(), (int) mono.size(), detected, s, analysisSettingsFor (analysedRange))).first;
            missed::overlay (it->second, s, contour, marks);
        }
    }

    bool step (std::vector<EditState>& from, std::vector<EditState>& to)
    {
        if (from.empty())
            return false;
        to.push_back (state());
        const EditState target = std::move (from.back());
        from.pop_back();
        int first = 0, last = 0;
        const bool differ = differingFrames (notes, target.notes, first, last);
        notes = target.notes;
        setFound (target.found);
        key = target.key;
        correction = target.correction;
        const bool glideMoved = std::fabs (glideMs - target.glideMs) > 1.0e-9;
        glideMs = target.glideMs;
        if (differ || glideMoved)
        {
            if (glideMoved)
                changedAll();
            else
                changed (first, last);
        }
        else
            ++version;
        return true;
    }

    Contour detected;                   // as the analysis found it, before `found`
    std::vector<double> detectedMarks;
    std::map<std::pair<int, int>, missed::Piece> pieces; // what each span of this analysis gave: measured once, so adding or undoing one does not read the others again
    std::vector<EditState> undoStack, redoStack;
    std::optional<EditState> held; // holdUndo
    std::shared_ptr<const CorrectAll> correction; // the last Correct all; see EditState::correction
    EditState saved;                    // what the notes were when last saved or loaded
    mutable float peakCache = 0.0f;
    mutable int peakVersion = -1;
};
} // namespace orpheus
