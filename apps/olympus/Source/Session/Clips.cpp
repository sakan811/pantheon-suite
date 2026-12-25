// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Session: mixing a track's clips, its notes and controllers, and the session's sample rate.

#include "../Session.h"

namespace olympus
{
juce::int64 Session::length() const
{
    juce::int64 n = 0;
    for (auto& t : tracks) n = juce::jmax (n, t->length());
    return n;
}

int Session::maxLatency() const
{
    std::vector<int> order, inLat, outLat;
    computeRoutingLocked (order, inLat, outLat);
    int m = 0;
    for (int lat : outLat) m = juce::jmax (m, lat);
    return m;
}

bool Session::audible (const Track& t) const
{
    bool anySolo = false;
    for (auto& o : tracks) anySolo = anySolo || o->solo;
    return audible (t, anySolo);
}

void Session::panGains (float pan, float& left, float& right)
{
    pan = juce::jlimit (-1.0f, 1.0f, pan);
    left = pan > 0.0f ? 1.0f - pan : 1.0f;
    right = pan < 0.0f ? 1.0f + pan : 1.0f;
}

void Session::widthGains (float width, float& same, float& cross)
{
    width = juce::jlimit (-1.0f, 1.0f, width);
    same = 0.5f * (1.0f + width);
    cross = 0.5f * (1.0f - width);
}

float Session::coverAt (const Clip& u, juce::int64 s, int crossfadeSamples)
{
    const juce::int64 p = s - u.start;
    if (p < 0 || p >= u.length)
        return 1.0f;
    const juce::int64 rIn = edgeLength (u.fadeIn, crossfadeSamples, u.length);
    const juce::int64 rOut = edgeLength (u.fadeOut, crossfadeSamples, u.length);
    if (p < rIn)
        return (float) std::cos (juce::MathConstants<double>::halfPi * (double) p / (double) rIn);
    const juce::int64 remaining = u.length - p;
    if (remaining < rOut)
        return (float) std::cos (juce::MathConstants<double>::halfPi * (double) remaining / (double) rOut);
    return 0.0f;
}

float Session::gainLineDbAt (const std::vector<ClipGainPoint>& pts, juce::int64 at)
{
    if (pts.empty())
        return 0.0f;
    if (at <= pts.front().at)
        return pts.front().db;
    if (at >= pts.back().at)
        return pts.back().db;
    const auto next = std::upper_bound (pts.begin(), pts.end(), at,
                                        [] (juce::int64 a, const ClipGainPoint& p) { return a < p.at; });
    const auto& a = *(next - 1);
    const auto& b = *next;
    const double t = (double) (at - a.at) / (double) (b.at - a.at);
    return (float) (a.db + t * (b.db - a.db));
}

Session::Edges Session::edgesOf (const std::vector<Clip>& clips, size_t ci, int crossfadeSamples)
{
    const Clip& c = clips[ci];
    Edges e;
    e.rIn = edgeLength (c.fadeIn, crossfadeSamples, c.length);
    e.rOut = edgeLength (c.fadeOut, crossfadeSamples, c.length);
    for (size_t j = 0; j < clips.size(); ++j)
    {
        const Clip& l = clips[j];
        if (j == ci || ! clipPlays (l) || isUpperOf (l, j, c, ci))
            continue;
        if (e.rIn > 0 && l.start < c.start + e.rIn && l.end() > c.start)
            e.in = true;
        if (e.rOut > 0 && l.start < c.end() && l.end() > c.end() - e.rOut)
            e.out = true;
    }
    return e;
}

void Session::mixClipPerSample (const std::vector<Clip>& clips, size_t ci, juce::int64 start, juce::int64 from, juce::int64 to,
                              juce::int64 sFrom, juce::int64 sTo, float gain, bool layered, int crossfadeSamples,
                              const Edges& edges, juce::AudioBuffer<float>& dest, int channels)
{
    const Clip& c = clips[ci];
    const auto& src = *c.audio;
    const int srcChannels = src.getNumChannels();
    std::array<size_t, kMaxCover> upper {};
    int count = 0;
    bool scanAll = false;
    if (layered)
        for (size_t j = 0; j < clips.size(); ++j)
        {
            const Clip& u = clips[j];
            if (j == ci || ! clipPlays (u) || ! isUpperOf (u, j, c, ci) || u.end() <= from || u.start >= to)
                continue;
            if (count < (int) kMaxCover)
                upper[(size_t) count++] = j;
            else
                scanAll = true;
        }
    const double halfPi = juce::MathConstants<double>::halfPi;
    for (juce::int64 s = sFrom; s < sTo; ++s)
    {
        const juce::int64 local = s - c.start;
        const juce::int64 index = c.offset + local;
        const juce::int64 remaining = c.length - local;
        float env = gain * gainLineAt (c.gainEnv, index);
        if (edges.in && local < edges.rIn)
            env *= (float) std::sin (halfPi * (double) local / (double) edges.rIn);
        else if (! edges.in && local < c.fadeIn)
            env *= (float) local / (float) c.fadeIn;
        if (edges.out && remaining < edges.rOut)
            env *= (float) std::sin (halfPi * (double) remaining / (double) edges.rOut);
        else if (! edges.out && remaining < c.fadeOut)
            env *= (float) remaining / (float) c.fadeOut;
        if (layered)
        {
            float cover = 1.0f;
            if (! scanAll)
            {
                for (int i = 0; i < count; ++i)
                    cover *= coverAt (clips[upper[(size_t) i]], s, crossfadeSamples);
            }
            else
            {
                for (size_t j = 0; j < clips.size(); ++j)
                    if (j != ci && clipPlays (clips[j]) && isUpperOf (clips[j], j, c, ci))
                        cover *= coverAt (clips[j], s, crossfadeSamples);
            }
            env *= cover;
        }
        const int destIdx = (int) (s - start);
        const int srcIdx = (int) index;
        for (int ch = 0; ch < channels; ++ch)
            dest.getWritePointer (ch)[destIdx] += src.getReadPointer (juce::jmin (ch, srcChannels - 1))[srcIdx] * env;
    }
}

void Session::mixClipList (const std::vector<Clip>& clips, juce::int64 start, int n, juce::AudioBuffer<float>& dest,
                         bool layered, int crossfadeSamples)
{
    dest.clear (0, n);
    const int channels = juce::jmin (2, dest.getNumChannels());
    if (channels <= 0 || n <= 0)
        return;
    for (size_t ci = 0; ci < clips.size(); ++ci)
    {
        const auto& c = clips[ci];
        if (c.mute || c.audio == nullptr || c.length <= 0)
            continue;
        const juce::int64 from = juce::jmax (start, c.start), to = juce::jmin (start + n, c.end());
        if (from >= to)
            continue;
        const auto& src = *c.audio;
        const int srcChannels = src.getNumChannels();
        const juce::int64 srcSamples = (juce::int64) src.getNumSamples();
        if (srcChannels <= 0 || srcSamples <= 0)
            continue;
        const juce::int64 sFrom = juce::jmax (from, c.start - c.offset);
        const juce::int64 sTo = juce::jmin (to, c.start - c.offset + srcSamples);
        if (sFrom >= sTo)
            continue;
        const float gain = juce::Decibels::decibelsToGain (c.gainDb, -100.0f);

        const Edges edges = layered ? edgesOf (clips, ci, crossfadeSamples) : Edges {};
        bool slow = ! c.gainEnv.empty() || (edges.in && from < c.start + edges.rIn) || (edges.out && to > c.end() - edges.rOut);
        for (size_t j = 0; layered && ! slow && j < clips.size(); ++j)
            slow = j != ci && clipPlays (clips[j]) && isUpperOf (clips[j], j, c, ci) && clips[j].end() > from && clips[j].start < to;
        if (slow)
        {
            mixClipPerSample (clips, ci, start, from, to, sFrom, sTo, gain, layered, crossfadeSamples, edges, dest, channels);
            continue;
        }

        const juce::int64 flatStart = c.fadeIn > 0 ? juce::jlimit (sFrom, sTo, c.start + c.fadeIn) : sFrom;
        const juce::int64 flatEnd = c.fadeOut > 0 ? juce::jlimit (flatStart, sTo, c.end() - c.fadeOut + 1) : sTo;

        auto addFadeSample = [&] (juce::int64 s)
        {
            const juce::int64 local = s - c.start;
            const int index = (int) (c.offset + local);
            float env = gain;
            if (local < c.fadeIn)
                env *= (float) local / (float) c.fadeIn;
            const juce::int64 remaining = c.length - local;
            if (remaining < c.fadeOut)
                env *= (float) remaining / (float) c.fadeOut;
            const int destIdx = (int) (s - start);
            for (int ch = 0; ch < channels; ++ch)
                dest.getWritePointer (ch)[destIdx] += src.getReadPointer (juce::jmin (ch, srcChannels - 1))[index] * env;
        };

        for (juce::int64 s = sFrom; s < flatStart; ++s)
            addFadeSample (s);

        if (flatEnd > flatStart)
        {
            const int count = (int) (flatEnd - flatStart);
            const int destStart = (int) (flatStart - start);
            const int srcStart = (int) (c.offset + (flatStart - c.start));
            for (int ch = 0; ch < channels; ++ch)
            {
                const int srcCh = juce::jmin (ch, srcChannels - 1);
                juce::FloatVectorOperations::addWithMultiply (dest.getWritePointer (ch, destStart),
                                                              src.getReadPointer (srcCh, srcStart),
                                                              gain, count);
            }
        }

        for (juce::int64 s = flatEnd; s < sTo; ++s)
            addFadeSample (s);
    }
}

Session::HeldControllers Session::heldControllers (const std::vector<MidiClip>& midiClips, const TempoMap& map, juce::int64 at)
{
    HeldControllers held;
    std::array<double, 48> latest;   // when each was set: 16 pedals, 16 bends, 16 pressures
    latest.fill (-1.0);
    for (const auto& mc : midiClips)
    {
        if (mc.mute || mc.length <= 0 || mc.start >= at || mc.controllers.empty()) continue;
        const double clipStartBeats = map.samplesToBeats ((double) mc.start);
        // the list is in order of time, so the last one of each before `at` is what holds; only those are worked out in samples
        std::array<const MidiController*, 48> last {};
        const auto end = firstControllerFrom (mc, map, clipStartBeats, (double) juce::jmin (mc.end(), at));
        for (auto c = firstControllerFrom (mc, map, clipStartBeats, (double) mc.start); c < end; ++c)
        {
            const int slot = c->kind == MidiController::Kind::Cc && c->number == 64 ? 0 : c->kind == MidiController::Kind::Bend ? 16 : c->kind == MidiController::Kind::Pressure ? 32 : -1;
            if (slot >= 0 && c->channel >= 1 && c->channel <= 16) last[(size_t) (slot + c->channel - 1)] = &*c;
        }
        for (size_t i = 0; i < last.size(); ++i)
        {
            if (last[i] == nullptr) continue;
            const double when = map.beatsToSamples (clipStartBeats + last[i]->beat);
            if (when < latest[i]) continue;
            latest[i] = when;
            (i < 16 ? held.pedal : i < 32 ? held.bend : held.pressure)[i % 16] = last[i]->value;
        }
    }
    return held;
}

void Session::restateControllers (const std::vector<MidiClip>& midiClips, const TempoMap& map, juce::int64 at, juce::uint16 channels, const LiveHeld& live, juce::MidiBuffer& dest)
{
    if (channels == 0) return;
    const auto held = heldControllers (midiClips, map, at);
    for (int ch = 1; ch <= 16; ++ch)
    {
        if ((channels & (1u << (ch - 1))) == 0) continue;
        const auto i = (size_t) ch - 1;
        const int pedal = live.pedal[i] != 0 ? live.pedal[i] : held.pedal[i], bend = live.bend[i] != 0 ? live.bend[i] : held.bend[i];
        const int pressure = live.pressure[i] != 0 ? live.pressure[i] : held.pressure[i];
        dest.addEvent (juce::MidiMessage::controllerEvent (ch, 64, juce::jlimit (0, 127, pedal)), 0);
        dest.addEvent (juce::MidiMessage::pitchWheel (ch, juce::jlimit (0, 16383, bend + 8192)), 0);
        dest.addEvent (juce::MidiMessage::channelPressureChange (ch, juce::jlimit (0, 127, pressure)), 0);
    }
}

void Session::collectMidiEvents (const std::vector<MidiClip>& midiClips, const TempoMap& map,
                               juce::int64 start, int n, juce::MidiBuffer& dest,
                               bool triggerSpanning, const BasicSynth* activeSynth, const ActiveNoteMask* resume)
{
    if (n <= 0 || ! std::isfinite (map.sampleRate) || map.sampleRate <= 0.0)
        return;

    const juce::int64 blockEnd = start + n;
    auto forEachValidNote = [&] (auto&& fn)
    {
        for (const auto& mc : midiClips)
        {
            if (mc.mute || mc.length <= 0)
                continue;
            if (mc.end() < start || mc.start >= blockEnd)
                continue;
            forEachPlayedNote (mc, map, fn);
        }
    };

    // Controllers: each inside its clip and the block, after the note-offs of its sample and before the note-ons
    for (const auto& mc : midiClips)
    {
        if (mc.mute || mc.length <= 0 || mc.controllers.empty() || mc.end() < start || mc.start >= blockEnd)
            continue;
        const double clipStartBeats = map.samplesToBeats ((double) mc.start);
        for (auto it = firstControllerFrom (mc, map, clipStartBeats, (double) start - 1.0); it != mc.controllers.end(); ++it)
        {
            const auto& c = *it;
            if (! std::isfinite (c.beat)) continue;
            const double at = map.beatsToSamples (clipStartBeats + c.beat);
            if (at > (double) blockEnd) break;
            if (! std::isfinite (at) || at < (double) mc.start || at >= (double) mc.end()) continue;
            const juce::int64 sample = (juce::int64) std::llround (at);
            if (sample < start || sample >= blockEnd) continue;
            dest.addEvent (c.message(), (int) (sample - start));
        }
    }

    // Pass 1: emit all noteOff events in [start, start + n) before any noteOn at the same sample offset.
    forEachValidNote ([&] (juce::int64, juce::int64 offSample, int ch, int pitch, juce::uint8)
    {
        if (offSample >= start && offSample < start + n)
            dest.addEvent (juce::MidiMessage::noteOff (ch, pitch), (int) (offSample - start));
    });

    // Pass 2: emit all noteOn (and spanning) events in [start, start + n).
    forEachValidNote ([&] (juce::int64 onSample, juce::int64 offSample, int ch, int pitch, juce::uint8 vel)
    {
        if (onSample >= start && onSample < start + n)
            dest.addEvent (juce::MidiMessage::noteOn (ch, pitch, vel), (int) (onSample - start));
        else if ((triggerSpanning || (resume != nullptr && resume->isActive (ch, pitch))) && onSample < start && offSample > start
                 && (activeSynth == nullptr || ! activeSynth->isNoteActive (ch, pitch)))
            dest.addEvent (juce::MidiMessage::noteOn (ch, pitch, vel), 0);
    });
}

void Session::appendLiveMidiSlice (const juce::MidiBuffer& live, int offset, int count, juce::MidiBuffer& dest)
{
    if (live.isEmpty() || count <= 0)
        return;
    for (const auto metadata : live)
    {
        if (metadata.samplePosition >= offset && metadata.samplePosition < offset + count)
            dest.addEvent (metadata.data, metadata.numBytes, metadata.samplePosition - offset);
    }
}

bool Session::canResampleTracks (const std::vector<std::unique_ptr<Track>>& list, double old, double rate, juce::String& error)
{
    for (const auto& t : list)
    {
        for (auto* clipList : t->clipLists())
        for (auto& c : *clipList)
        {
            const auto& resampledBuffer = c.source != nullptr ? c.source : c.audio; // a stretched clip's source is what is resampled
            if (resampledBuffer == nullptr)
                continue;
            const double wanted = std::ceil ((double) resampledBuffer->getNumSamples() / (old / rate)); // the length resampled() would want
            if (! std::isfinite (wanted) || wanted > (double) (std::numeric_limits<int>::max() - 16))
            {
                error = "Clip '" + c.name + "' on track '" + t->name + "' cannot be resampled to " + juce::String (rate)
                        + " Hz; the rate is unchanged.";
                return false;
            }
        }
        if (t->frozen && t->frozenAudio != nullptr)
        {
            const double wanted = std::ceil ((double) t->frozenAudio->getNumSamples() / (old / rate));
            if (! std::isfinite (wanted) || wanted > (double) (std::numeric_limits<int>::max() - 16))
            {
                error = "Frozen audio on track '" + t->name + "' cannot be resampled to " + juce::String (rate)
                        + " Hz; the rate is unchanged.";
                return false;
            }
        }
    }
    return true;
}

bool Session::adoptRate (double rate, juce::String& error)
{
    if (! (rate > 0.0) || ! std::isfinite (rate)) { error = "The sample rate must be above zero."; return false; }
    const juce::ScopedLock sl (lock);
    if (std::abs (rate - sampleRate) < 0.5)
        return true;
    const double old = sampleRate;
    const double k = old > 0.0 ? rate / old : 1.0;

    // pre-flight: every clip's buffer must fit the resampler's length guard before anything changes, so a refused rate leaves the
    // whole session as it was (a buffer kept at the old rate under a new one would be resampled down by the next adoptRate)
    if (old > 0.0 && ! canResampleTracks (tracks, old, rate, error))
        return false;

    // every distinct buffer of the clips, converted once; the old ones are kept alive until the clips are changed
    std::map<const juce::AudioBuffer<float>*, std::shared_ptr<const juce::AudioBuffer<float>>> converted;
    std::vector<std::shared_ptr<const juce::AudioBuffer<float>>> keepAlive;
    for (auto& t : tracks)
    {
        for (auto* clipList : t->clipLists())
        for (auto& c : *clipList)
        {
            if (c.source != nullptr && old > 0.0)
            {
                // a stretched clip: the source is resampled (shared like the pool's buffers), its anchors scale with the rate, and the
                // audio is rendered again from it; the position scaling below then applies to that audio as to any other
                keepAlive.push_back (c.source);
                auto found = converted.find (c.source.get());
                if (found == converted.end())
                    found = converted.emplace (c.source.get(), std::make_shared<const juce::AudioBuffer<float>> (resampled (*c.source, old, rate))).first;
                c.source = found->second;
                for (auto& w : c.warp)
                {
                    w.source = (juce::int64) std::llround ((double) w.source * k);
                    w.out = (juce::int64) std::llround ((double) w.out * k);
                }
                if (stretchProblem (c.source->getNumSamples(), rate, c.stretch, c.pitch, c.warp).isNotEmpty())
                {
                    // the anchors collided at the new rate: the clip keeps its resampled file, unstretched
                    c.audio = c.source;
                    c.source = nullptr;
                    c.stretch = 1.0;
                    c.pitch = 0.0;
                    c.stretchFast = false;
                    c.warp.clear();
                }
                else
                {
                    c.audio = stretchedAudioLocked (c, rate);
                }
                continue;
            }
            if (c.audio == nullptr && old > 0.0)
                for (auto& w : c.warp) // a missing file's anchors move with the clip's positions, ready for when it is back
                {
                    w.source = (juce::int64) std::llround ((double) w.source * k);
                    w.out = (juce::int64) std::llround ((double) w.out * k);
                }
            if (c.audio == nullptr || old <= 0.0)
                continue;
            keepAlive.push_back (c.audio);
            auto found = converted.find (c.audio.get());
            if (found == converted.end())
                found = converted.emplace (c.audio.get(), std::make_shared<const juce::AudioBuffer<float>> (resampled (*c.audio, old, rate))).first;
            c.audio = found->second;
        }
        if (t->frozen && t->frozenAudio != nullptr && old > 0.0)
        {
            keepAlive.push_back (t->frozenAudio);
            auto found = converted.find (t->frozenAudio.get());
            if (found == converted.end())
                found = converted.emplace (t->frozenAudio.get(), std::make_shared<const juce::AudioBuffer<float>> (resampled (*t->frozenAudio, old, rate))).first;
            t->frozenAudio = found->second;
        }
    }
    for (auto it = pool.begin(); it != pool.end();)
    {
        const auto alive = it->second.lock();
        const auto found = alive != nullptr ? converted.find (alive.get()) : converted.end();
        if (found != converted.end()) { it->second = found->second; ++it; }
        else it = pool.erase (it);
    }

    // bounded: a saved position at the limit times a large k (8 kHz to 48 kHz) would not fit in int64, so it lands on the limit
    const auto scale = [k] (juce::int64 v)
    {
        const double scaled = (double) v * k;
        if (! (scaled > 0.0)) return (juce::int64) 0;
        if (scaled >= (double) kMaxSafeSample) return kMaxSafeSample;
        return (juce::int64) std::llround (scaled);
    };
    for (auto& t : tracks)
    {
        for (auto* clipList : t->clipLists())
        for (auto& c : *clipList)
        {
            c.start = scale (c.start);
            c.offset = scale (c.offset);
            for (auto& p : c.gainEnv) p.at = scale (p.at); // the gain line is at source samples, so it moves with the audio
            c.length = juce::jmax ((juce::int64) 1, scale (c.length));
            if (c.audio != nullptr)
            {
                const juce::int64 n = c.audio->getNumSamples();
                c.offset = juce::jmin (c.offset, juce::jmax ((juce::int64) 0, n - 1));
                c.length = juce::jmax ((juce::int64) 1, juce::jmin (c.length, n - c.offset));
            }
            c.fadeIn = juce::jmin (scale (c.fadeIn), c.length);
            c.fadeOut = juce::jmin (scale (c.fadeOut), c.length - c.fadeIn); // the two fades never overlap (Edit.h keeps the same rule)
        }
        if (old > 0.0)
            for (auto* midiList : t->midiClipLists())
            for (auto& mc : *midiList)
            {
                mc.start = scale (mc.start);
                mc.length = juce::jmax ((juce::int64) 1, scale (mc.length));
            }
        if (old > 0.0)
            for (auto& lane : t->automation)
            {
                for (auto& pt : lane.points)
                    pt.sample = scale (pt.sample);
                std::stable_sort (lane.points.begin(), lane.points.end(),
                                  [] (const AutoPoint& a, const AutoPoint& b) { return a.sample < b.sample; });
            }
    }
    for (auto& m : markers)
        m.start = scale (m.start);
    loopStart = scale (loopStart);
    loopEnd = scale (loopEnd);
    loopOn = loopOn && loopEnd > loopStart; // a narrow loop can scale to equal ends: off then, as load() and Editor::setLoop keep it
    punchStart = scale (punchStart);
    punchEnd = scale (punchEnd);

    setSampleRateLocked (rate);  // also the tempo's rate, and the monitor chain
    relockBeats (tempo, true);   // a beat-locked start is its beat at the new rate, not the scaled sample (the ticks do not change)
    prepareLocked (false);       // every plugin of every track
    publishPlaybackSnapshotLocked();
    if (old > 0.0) dirty = true;
    return true;
}
} // namespace olympus
