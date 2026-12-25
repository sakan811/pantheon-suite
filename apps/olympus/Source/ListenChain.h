// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Listen.h"
#include "SessionTypes.h"

#include <functional>

// What a plugin does to the song while the song plays through it: how far it turns down, when, in which bands, and what comes out. Every plugin
// is heard the same way, from its input and output, so it needs nothing from the plugin: no meter, no parameter, no licence to its insides.
// (measure_plugin asks what a plugin does to test signals; this asks what it did here, with its side input and its automation.)
namespace olympus::listen
{
// Listens at one slot during a render. The two sides are lined up by the plugin's latency and read in frames of about 21 ms, 11 ms apart; only
// a few numbers a frame are kept, so a long song through a long chain stays small. One thread at a time calls it (the slot's own).
class SlotHearing : public SlotTap
{
public:
    // Finer than the six bands of the analysis: a plugin's fixed tone has to be told from its movement.
    static constexpr std::array<double, 12> kEdges { 20.0, 90.0, 180.0, 350.0, 700.0, 1400.0, 2500.0, 4000.0, 6000.0, 8500.0, 12000.0, 20000.0 };
    static constexpr size_t kBandCount = kEdges.size() - 1;
    using Fine = std::array<float, kBandCount>;

    // [from, to): the samples of the song that count. `latencies` gives the latency in front of the slot, so a time is the song's and not the chain's,
    // and the slot's own. It is asked at the first block: a plugin may report another one once it is prepared for the render.
    SlotHearing (double sampleRate, juce::int64 from, juce::int64 to, std::function<std::pair<int, int>()> latencies)
        : rate (sampleRate), first (from), last (to), ask (std::move (latencies)),
          fast (sampleRate > 128000.0 ? 12 : sampleRate > 64000.0 ? 11 : 10), slow (fast.order + 2), hop (fast.size / 2) {}

    void input (const juce::AudioBuffer<float>& b) override
    {
        if (ask != nullptr)
        {
            const auto [before, own] = std::exchange (ask, nullptr)();
            ahead = before;
            latency = juce::jmax (0, own);
        }
        append (in, b, 0);
    }
    void output (const juce::AudioBuffer<float>& b) override
    {
        const int skip = juce::jmin (latency - skipped, b.getNumSamples());
        skipped += skip;
        append (out, b, skip);
        while ((juce::int64) in[0].size() >= slow.size && (juce::int64) out[0].size() >= slow.size) frame();
    }

    // After the render: the end that did not fill a frame, with silence after it. It counts for level and peaks; a cut edge is no movement of the
    // plugin's, so it makes no frame, unless the range is so short that there is no other.
    void finish()
    {
        const auto left = (juce::int64) in[0].size();
        for (auto* side : { &in, &out })
            for (auto& x : *side) x.resize ((size_t) (left + slow.size + hop), 0.0f);
        for (juce::int64 done = 0; done < left; done += hop) frame (frames.empty());
    }

    struct Frame { Fine in {}, out {}; };
    double rate;
    std::vector<Frame> frames;        // of the range
    double samples = 0.0;             // of the range, both channels: what the powers are sums of
    Bands bandsIn {}, bandsOut {};    // summed power in the six named bands
    double powerIn = 0.0, powerOut = 0.0, cross = 0.0, midIn = 0.0, sideIn = 0.0, midOut = 0.0, sideOut = 0.0, peakIn = 0.0, peakOut = 0.0;

    double secondsOf (size_t frameIndex) const { return (double) (std::max<juce::int64> (0, first) + (juce::int64) frameIndex * hop + hop) / rate; }

private:
    juce::int64 first, last;
    std::function<std::pair<int, int>()> ask;
    int ahead = 0, latency = 0, skipped = 0;
    Spectrum fast, slow;
    int hop;
    juce::int64 position = 0;
    std::array<std::vector<float>, 2> in, out;

    static void append (std::array<std::vector<float>, 2>& to, const juce::AudioBuffer<float>& b, int skip)
    {
        for (int c = 0; c < 2; ++c)
        {
            const float* x = b.getReadPointer (juce::jmin (c, b.getNumChannels() - 1));
            for (int i = skip; i < b.getNumSamples(); ++i) to[(size_t) c].push_back (std::isfinite (x[i]) ? x[i] : 0.0f);
        }
    }

    void frame (bool whole = true)
    {
        const juce::int64 at = position - ahead;
        if (at >= first && at < last)
        {
            Frame f;
            for (size_t c = 0; whole && c < 2; ++c)
            {
                spread (fast.power (in[c].data(), fast.size, 0), f.in);
                spread (fast.power (out[c].data(), fast.size, 0), f.out);
                if (frames.size() % 4 == 0)
                {
                    named (slow.power (in[c].data(), slow.size, 0), bandsIn);
                    named (slow.power (out[c].data(), slow.size, 0), bandsOut);
                }
            }
            for (size_t i = 0; i < (size_t) hop; ++i)
            {
                const double a = in[0][i], b = in[1][i], x = out[0][i], y = out[1][i];
                powerIn += a * a + b * b;
                powerOut += x * x + y * y;
                cross += a * x + b * y;
                midIn += (a + b) * (a + b);
                sideIn += (a - b) * (a - b);
                midOut += (x + y) * (x + y);
                sideOut += (x - y) * (x - y);
                peakIn = std::max ({ peakIn, std::abs (a), std::abs (b) });
                peakOut = std::max ({ peakOut, std::abs (x), std::abs (y) });
            }
            samples += 2.0 * hop;
            if (whole) frames.push_back (f);
        }
        position += hop;
        for (auto* side : { &in, &out })
            for (auto& x : *side) x.erase (x.begin(), x.begin() + hop);
    }
    void spread (const std::vector<double>& p, Fine& to) const
    {
        for (int k = 1; k < fast.size / 2; ++k)
        {
            const double hz = k * rate / fast.size;
            if (hz >= kEdges.back()) break;
            size_t b = 0;
            while (b + 1 < kBandCount && hz >= kEdges[b + 1]) ++b;
            to[b] += (float) p[(size_t) k];
        }
    }
    void named (const std::vector<double>& p, Bands& to) const
    {
        for (int k = 1; k < slow.size / 2; ++k)
            if (const double hz = k * rate / slow.size; hz >= 20.0 && hz < 20000.0) to[(size_t) pdsp::bands::bandAt (hz)] += p[(size_t) k];
    }
};

// How far a gain that moves is below where it stands when the plugin leaves the sound alone (its 95th percentile: the rare moment above it is a
// transient that got through, not the resting gain).
struct Movement
{
    double typical = 0.0, deep = 0.0, deepest = 0.0, share = 0.0, follows = 0.0; // dB below rest: median, 95 %, most; the share of time over 1 dB; correlation with the input level
    std::vector<size_t> moments;                                                // the deepest frames, half a second apart at least
    bool moves() const { return deep >= 1.0; }
};

inline Movement movementOf (const std::vector<std::pair<size_t, double>>& gains, const std::vector<double>& levels, double framesPerSecond)
{
    Movement m;
    if (gains.size() < 20) return m;
    std::vector<double> sorted;
    for (const auto& g : gains) sorted.push_back (g.second);
    std::sort (sorted.begin(), sorted.end());
    const auto at = [&] (double q) { return sorted[(size_t) (q * (double) (sorted.size() - 1))]; };
    const double rest = at (0.95);
    m.typical = rest - at (0.5);
    m.deep = rest - at (0.05);
    m.deepest = rest - sorted.front();
    double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
    for (const auto& [f, g] : gains)
    {
        m.share += rest - g >= 1.0 ? 1.0 / (double) gains.size() : 0.0;
        const double x = levels[f];
        sx += x; sy += g; sxx += x * x; syy += g * g; sxy += x * g;
    }
    const double n = (double) gains.size(), v = (n * sxx - sx * sx) * (n * syy - sy * sy);
    m.follows = v > 1e-9 ? (n * sxy - sx * sy) / std::sqrt (v) : 0.0;
    auto order = gains;
    std::sort (order.begin(), order.end(), [] (const auto& a, const auto& b) { return a.second < b.second; });
    for (const auto& [f, g] : order)
    {
        if (m.moments.size() >= 5 || rest - g < 1.0) break;
        if (std::none_of (m.moments.begin(), m.moments.end(), [&, frame = f] (size_t o) { return std::abs ((double) o - (double) frame) < 0.5 * framesPerSecond; })) m.moments.push_back (f);
    }
    return m;
}

inline juce::String hzRange (size_t band)
{
    const auto one = [] (double hz) { return hz >= 1000.0 ? num (hz / 1000.0, std::fmod (hz, 1000.0) > 0.0 ? 1 : 0) + "k" : num (hz, 0); };
    return one (SlotHearing::kEdges[band]) + "-" + one (SlotHearing::kEdges[band + 1]) + " Hz";
}

// One plugin's line: words first, then the numbers. `place` names a second of the song.
inline juce::var describeSlot (const juce::String& name, const SlotHearing& h, const std::function<juce::String (double)>& place)
{
    const double hopSeconds = h.frames.size() > 1 ? h.secondsOf (1) - h.secondsOf (0) : 0.01, samples = std::max (1.0, h.samples);
    const double levelIn = toDb (h.powerIn / samples), levelOut = toDb (h.powerOut / samples), peakIn = toDb (h.peakIn * h.peakIn), peakOut = toDb (h.peakOut * h.peakOut);
    auto out = object ({ { "plugin", name }, { "in_words", "" } });
    auto* o = out.getDynamicObject();
    juce::StringArray words, look;
    const auto finish = [&]
    {
        o->setProperty ("in_words", name + ": " + words.joinIntoString ("; ") + ".");
        if (! look.isEmpty())
        {
            juce::Array<juce::var> list;
            for (const auto& l : look) list.add (l);
            o->setProperty ("look_at", list);
        }
        return out;
    };
    if (levelIn < -90.0)
    {
        words.add (levelOut < -90.0 ? "nothing goes in and nothing comes out" : "nothing goes in, but something comes out at " + num (levelOut) + " dB");
        return finish();
    }
    o->setProperty ("level_change_db", r1 (levelOut - levelIn));
    o->setProperty ("peak_in_dbfs", r1 (peakIn));
    o->setProperty ("peak_out_dbfs", r1 (peakOut));
    if (levelOut < -90.0) { words.add ("silences the sound"); look.add ("Nothing comes out of it."); return finish(); }

    // what is left of the output when the input at its best level is taken away: 0 means that only the level changed
    const double same = h.cross * h.cross / std::max (1e-30, h.powerIn * h.powerOut), left = toDb (std::max (0.0, 1.0 - same));
    const double level = levelOut - levelIn;
    o->setProperty ("changed_apart_from_level_db", r1 (std::max (-100.0, left)));
    if (left <= -70.0)
    {
        if (std::abs (level) < 0.05) { words.add (h.cross < 0.0 ? "only turns the polarity over" : "changes nothing here"); if (h.cross >= 0.0) look.add ("It leaves this sound as it is: its threshold is not reached, or it is set flat."); }
        else words.add ("only changes the level, by " + signedDb (level));
        return finish();
    }

    // the fixed tone: the gain of each band over the whole range
    juce::StringArray tone;
    auto bands = object ({});
    double loudest = 0.0;
    for (size_t b = 0; b < h.bandsIn.size(); ++b) loudest = std::max ({ loudest, h.bandsIn[b], h.bandsOut[b] });
    for (size_t b = 0; b < h.bandsIn.size(); ++b)
    {
        if (std::max (h.bandsIn[b], h.bandsOut[b]) < loudest * 1e-4) continue; // 40 dB under: what a gain that moves splashes there, not a tone
        const double change = juce::jlimit (-60.0, 60.0, toDb (h.bandsOut[b]) - toDb (h.bandsIn[b]));
        bands.getDynamicObject()->setProperty (pdsp::bands::kBands[b].name, r1 (change));
        if (std::abs (change - level) >= 1.0) tone.add (juce::String (pdsp::bands::kBands[b].name).toLowerCase() + " " + signedDb (change));
    }
    o->setProperty ("band_change_db", bands);

    // the movement: each frame against what the fixed tone alone would have made of it
    std::array<double, SlotHearing::kBandCount> sumIn {}, sumOut {}, gain {}, top {};
    std::vector<double> levels;
    double most = 0.0, mostOut = 0.0, everything = 0.0;
    for (const auto& f : h.frames)
    {
        double all = 0.0, allOut = 0.0;
        for (size_t b = 0; b < sumIn.size(); ++b)
        {
            sumIn[b] += f.in[b]; sumOut[b] += f.out[b];
            top[b] = std::max<double> (top[b], f.in[b]);
            all += f.in[b]; allOut += f.out[b];
        }
        levels.push_back (toDb (all));
        most = std::max (most, all);
        mostOut = std::max (mostOut, allOut);
    }
    for (size_t b = 0; b < gain.size(); ++b) { gain[b] = sumOut[b] / std::max (1e-30, sumIn[b]); everything += sumIn[b]; }
    std::vector<std::pair<size_t, double>> whole;
    std::array<std::vector<std::pair<size_t, double>>, SlotHearing::kBandCount> parts;
    double ring = 0.0;
    for (size_t i = 0; i < h.frames.size(); ++i)
    {
        const auto& f = h.frames[i];
        double all = 0.0, expected = 0.0, got = 0.0;
        for (size_t b = 0; b < gain.size(); ++b)
        {
            all += f.in[b]; expected += gain[b] * f.in[b]; got += f.out[b];
            if (f.in[b] > top[b] * 1e-3 && sumIn[b] > everything * 1e-5) parts[b].push_back ({ i, toDb (f.out[b]) - toDb (gain[b] * f.in[b]) });
        }
        if (all > most * 1e-4) whole.push_back ({ i, toDb (got) - toDb (expected) });
        else if (i > 3 && all < most * 1e-6) ring = std::max (ring, got);
    }
    const double perSecond = 1.0 / hopSeconds;
    const auto move = movementOf (whole, levels, perSecond);
    const double ringDb = toDb (ring) - toDb (mostOut);
    const auto momentsVar = [&] (const Movement& m)
    {
        juce::Array<juce::var> list;
        for (const size_t f : m.moments) list.add (place (h.secondsOf (f)));
        return list;
    };
    std::vector<std::pair<size_t, Movement>> moving;
    size_t usable = 0;
    for (size_t b = 0; b < parts.size(); ++b)
    {
        usable += parts[b].size() >= 20 ? 1 : 0;
        if (auto m = movementOf (parts[b], levels, perSecond); m.deep >= 1.5) moving.push_back ({ b, m });
    }
    if (move.moves())
    {
        const char* how = move.follows < -0.3 ? "turns the loud moments down" : move.follows > 0.3 ? "turns the quiet moments down" : "moves the level, not following the sound's own level (a side input, one band, or modulation)";
        words.add (juce::String (how) + ", " + num (move.typical) + " dB typically and " + num (move.deepest) + " dB at most" + (move.moments.empty() ? juce::String() : " (" + place (h.secondsOf (move.moments.front())) + ")") + ", over 1 dB for "
                   + num (100.0 * move.share, 0) + " % of the time");
        o->setProperty ("turns_down", object ({ { "typical_db", r1 (move.typical) }, { "deep_db", r1 (move.deep) }, { "deepest_db", r1 (move.deepest) }, { "percent_of_time_over_1_db", r1 (100.0 * move.share) }, { "deepest_at", momentsVar (move) } }));
        if (move.typical > 6.0 && move.follows < -0.3) look.add ("It works all the time and deeply: the threshold may be too low.");
        else if (move.deepest > 12.0 && move.follows < -0.3) look.add ("It turns down by " + num (move.deepest) + " dB at one point: listen for pumping there, or tame that peak first.");
    }
    if (! moving.empty() && (moving.size() < usable || ! move.moves()))
    {
        std::sort (moving.begin(), moving.end(), [] (const auto& a, const auto& b) { return a.second.deep > b.second.deep; });
        juce::Array<juce::var> list;
        for (const auto& [b, m] : moving)
            list.add (object ({ { "band", hzRange (b) }, { "typical_db", r1 (m.typical) }, { "deep_db", r1 (m.deep) }, { "deepest_db", r1 (m.deepest) }, { "deepest_at", momentsVar (m) } }));
        o->setProperty ("bands_that_move", list);
        words.add ("moves most at " + hzRange (moving.front().first) + " (" + num (moving.front().second.deep) + " dB)");
    }
    if (! tone.isEmpty()) words.add ("tone: " + tone.joinIntoString (", "));
    if (ringDb > -60.0) { words.add ("rings on in the gaps, " + num (-ringDb, 0) + " dB under its loudest"); o->setProperty ("rings_on_db", r1 (ringDb)); }

    const auto widthOf = [] (double mid, double side) { return std::max (-60.0, toDb (side / std::max (1e-30, mid))); };
    if (const double width = widthOf (h.midOut, h.sideOut) - widthOf (h.midIn, h.sideIn); std::abs (width) >= 1.0)
    {
        o->setProperty ("width_change_db", r1 (width));
        words.add (width > 0.0 ? "wider" : "narrower");
    }
    const double punch = (peakOut - levelOut) - (peakIn - levelIn);
    o->setProperty ("crest_change_db", r1 (punch));
    if (words.isEmpty()) words.add ("a small change, " + num (-left, 0) + " dB under the sound");
    words.add ((std::abs (level) < 0.1 ? juce::String ("no change of level") : signedDb (level) + " in level") + ", peaks " + num (peakIn) + " to " + num (peakOut) + " dBFS");
    if (peakOut > 0.0) look.add ("It leaves above full scale (" + signedDb (peakOut) + "): what comes after may distort. Lower its output.");
    if (level >= 3.0) look.add ("It makes the sound " + num (level) + " dB louder, which seems better by itself: use its output gain, or judge with compare_audio.");
    return finish();
}
} // namespace olympus::listen
