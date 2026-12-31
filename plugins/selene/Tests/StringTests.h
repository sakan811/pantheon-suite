// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"
#include "DSP/Engine.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

// Checks of the plucked and bowed strings: tuning, decay, where the string is touched, the bow's motion, and that they are gone when off.
namespace stringtests
{
using namespace selene;
using test::check;
using test::fmt;

struct Instrument { StringType type; const char* name; int low, high; bool bowed; };
inline constexpr Instrument kInstruments[] {
    { StringType::nylon, "nylon", 40, 83, false }, { StringType::steel, "steel", 40, 88, false }, { StringType::electric, "electric", 40, 88, false },
    { StringType::electricBass, "electric bass", 28, 67, false }, { StringType::uprightBass, "upright bass", 28, 60, false },
    { StringType::violin, "violin", 55, 96, true }, { StringType::viola, "viola", 48, 86, true }, { StringType::cello, "cello", 36, 79, true },
    { StringType::doubleBass, "double bass", 28, 62, true }, { StringType::pizzicato, "pizzicato", 55, 88, false }
};

inline bool near (double a, double b, double within) { return std::fabs (a - b) <= within; }
inline double hzOf (double note) { return 440.0 * std::exp2 ((note - 69.0) / 12.0); }

inline std::vector<double> play (double fs, StringParams p, double note, double seconds, double heldSeconds = 1.0e9, double velocity = 0.8)
{
    StringVoice v;
    v.prepare (fs);
    v.trigger (velocity, false);
    std::vector<double> x ((size_t) (seconds * fs));
    for (size_t i = 0; i < x.size(); ++i)
        x[i] = v.next (hzOf (note), p, (double) i < heldSeconds * fs);
    return x;
}

inline double levelDb (const std::vector<double>& x, double fs, double from, double to)
{
    double sum = 0.0;
    const auto a = (size_t) (from * fs), b = std::min (x.size(), (size_t) (to * fs));
    for (size_t i = a; i < b; ++i)
        sum += x[i] * x[i];
    return 10.0 * std::log10 (sum / (double) (b - a) + 1.0e-30);
}

// The level of one frequency over 0.2 s, dB.
inline double partialDb (const std::vector<double>& x, double fs, double hz, double from, double seconds = 0.2)
{
    double re = 0.0, im = 0.0;
    const auto a = (size_t) (from * fs), n = (size_t) (seconds * fs);
    for (size_t i = 0; i < n; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos (kTwoPi * (double) i / (double) n), at = kTwoPi * hz * (double) i / fs;
        re += w * x[a + i] * std::cos (at);
        im += w * x[a + i] * std::sin (at);
    }
    return 20.0 * std::log10 (4.0 * std::hypot (re, im) / (double) n + 1.0e-12);
}

// How far the note is from `hz`, in cents: the delay, some periods long, at which the sound is most like itself.
inline double centsOff (const std::vector<double>& x, double fs, double hz, double from)
{
    const auto a = (size_t) (from * fs), n = (size_t) (0.08 * fs);
    const auto likeness = [&] (double lag)
    {
        const auto whole = (size_t) lag;
        const double f = lag - (double) whole;
        double xy = 0.0, xx = 0.0, yy = 0.0;
        for (size_t i = a; i < a + n; ++i)
        {
            const double y = x[i + whole] * (1.0 - f) + x[i + whole + 1] * f;
            xy += x[i] * y; xx += x[i] * x[i]; yy += y * y;
        }
        return xy / std::sqrt (xx * yy + 1.0e-30);
    };
    const auto best = [&] (double centre, double reach, double step)
    {
        double at = centre, most = -2.0;
        for (double lag = centre - reach; lag <= centre + reach; lag += step)
            if (const double l = likeness (lag); l > most) { most = l; at = lag; }
        return at;
    };
    const double period = fs / hz, one = best (period, 0.05 * period, std::max (0.02, 0.002 * period));
    const double many = std::max (1.0, std::floor (0.04 * hz)), all = best (many * one, 0.15 * period, 0.05);
    return 1200.0 * std::log2 (many * period / all);
}

// The same of the first partial alone, from how far its phase runs in 0.1 s. A stiff string's others are sharp of it, as they should be.
inline double firstPartialCentsOff (const std::vector<double>& x, double fs, double hz, double from)
{
    const auto phase = [&] (double at)
    {
        double re = 0.0, im = 0.0;
        const auto a = (size_t) (at * fs), n = (size_t) (0.2 * fs);
        for (size_t i = 0; i < n; ++i)
        {
            const double w = 0.5 - 0.5 * std::cos (kTwoPi * (double) i / (double) n), angle = kTwoPi * hz * (double) (a + i) / fs;
            re += w * x[a + i] * std::cos (angle);
            im -= w * x[a + i] * std::sin (angle);
        }
        return std::atan2 (im, re);
    };
    const double apart = (double) (size_t) ((from + 0.1) * fs) / fs - (double) (size_t) (from * fs) / fs;
    const double off = std::remainder (phase (from + 0.1) - phase (from), kTwoPi) / (kTwoPi * apart);
    return 1200.0 * std::log2 (1.0 + off / hz);
}

// What of a tone lies above `hz`, in dB of the whole, from `from` seconds on: two second-order high-passes, so it does not matter where the partials are.
inline double aboveDb (const std::vector<double>& x, double fs, double hz, double from)
{
    const double w = 2.0 * 3.14159265358979 * hz / fs, alpha = std::sin (w) / 1.4142, c = std::cos (w), a0 = 1.0 + alpha;
    double top = 0.0, all = 0.0, in[2][2] {}, out[2][2] {};
    for (size_t i = 0; i < x.size(); ++i)
    {
        double v = x[i];
        for (int k = 0; k < 2; ++k)
        {
            const double y = ((1.0 + c) * 0.5 * (v - 2.0 * in[k][0] + in[k][1]) + 2.0 * c * out[k][0] - (1.0 - alpha) * out[k][1]) / a0;
            in[k][1] = in[k][0];
            in[k][0] = v;
            out[k][1] = out[k][0];
            out[k][0] = y;
            v = y;
        }
        if ((double) i > from * fs)
        {
            top += v * v;
            all += x[i] * x[i];
        }
    }
    return 10.0 * std::log10 (top / all + 1.0e-20);
}

inline void stringChecks()
{
    std::printf ("\n[16] Strings: in tune over each instrument's range, at any sample rate\n");
    for (const auto& in : kInstruments)
    {
        double worst = 0.0;
        for (const double fs : { 44100.0, 48000.0, 96000.0 })
            for (int k = 0; k < 4; ++k)
            {
                StringParams p;
                p.type = in.type;
                const int note = in.low + (in.high - in.low) * k / 3;
                const auto x = play (fs, p, note, 0.5);
                worst = std::max (worst, std::fabs (in.bowed ? centsOff (x, fs, hzOf (note), 0.2) : firstPartialCentsOff (x, fs, hzOf (note), 0.1)));
            }
        check (worst < (in.bowed ? 5.0 : 1.0), fmt ("%s, notes %d to %d: at most %.2f cents off", in.name, in.low, in.high, worst));
    }

    std::printf ("\n[17] Plucked: it rings and dies away, the highs first, and where it is plucked decides which partials are there\n");
    {
        constexpr double fs = 48000.0;
        StringParams p;
        p.type = StringType::steel;
        p.body = 0.0f;
        const auto x = play (fs, p, 52, 1.6);
        const double f = hzOf (52), low = partialDb (x, fs, f, 0.1) - partialDb (x, fs, f, 1.2), high = partialDb (x, fs, 12.0 * f, 0.1) - partialDb (x, fs, 12.0 * f, 1.2);
        check (low > 3.0 && high > low + 6.0, fmt ("in 1.1 s the fundamental falls %.1f dB and the 12th partial %.1f dB", low, high));

        std::vector<double> falls;
        for (const float ring : { 0.0f, 0.5f, 1.0f })
        {
            p.ring = ring;
            const auto r = play (fs, p, 52, 1.0);
            falls.push_back (levelDb (r, fs, 0.05, 0.15) - levelDb (r, fs, 0.6, 0.7));
        }
        // Four times in the string; less in what is heard, since a string's two ways of swinging beat whatever RING is.
        check (falls[0] > 2.5 * falls[1] && falls[1] > 2.5 * falls[2], fmt ("RING at 0, 50 and 100%% loses %.1f, %.1f and %.1f dB in half a second", falls[0], falls[1], falls[2]));

        p = {};
        p.type = StringType::nylon;
        p.body = 0.0f;
        const auto second = [&] (float place, int partial) { p.position = place; const auto y = play (fs, p, 45, 0.4); return partialDb (y, fs, partial * hzOf (45), 0.05) - partialDb (y, fs, hzOf (45), 0.05); };
        check (second (0.5f, 2) < second (0.14f, 2) - 25.0, fmt ("plucked in the middle the 2nd partial is missing: %.1f dB against %.1f near the bridge", second (0.5f, 2), second (0.14f, 2)));
        check (second (0.25f, 4) < second (0.14f, 4) - 15.0, fmt ("plucked at a quarter the 4th is: %.1f dB against %.1f", second (0.25f, 4), second (0.14f, 4)));

        // A stiff string's upper partials are sharp of whole multiples.
        const auto sharp = [&] (StringType type)
        {
            p = {};
            p.type = type;
            p.body = 0.0f;
            const auto y = play (fs, p, 45, 0.9);
            double at = 0.0, most = -200.0;
            for (double c = -10.0; c <= 60.0; c += 1.0)
                if (const double l = partialDb (y, fs, 14.0 * hzOf (45) * std::exp2 (c / 1200.0), 0.05, 0.8); l > most) { most = l; at = c; }
            return at;
        };
        const double steel = sharp (StringType::steel), nylon = sharp (StringType::nylon);
        check (steel > nylon + 5.0 && near (steel, 15.0, 3.0), fmt ("the 14th partial is %.0f cents sharp on steel and %.0f on nylon", steel, nylon));

        p = {};
        p.type = StringType::electricBass;
        const auto bright = [&] (float touch, double velocity) { p.touch = touch; const auto y = play (fs, p, 33, 0.4, 1.0e9, velocity); double h = 0.0; for (int k = 20; k <= 40; ++k) h += std::pow (10.0, partialDb (y, fs, k * hzOf (33), 0.02) / 10.0); return 10.0 * std::log10 (h) - levelDb (y, fs, 0.02, 0.22); };
        check (bright (1.0f, 0.8) > bright (0.0f, 0.8) + 6.0, fmt ("a plectrum is brighter than a finger (%.1f against %.1f dB of highs)", bright (1.0f, 0.8), bright (0.0f, 0.8)));
        check (bright (0.5f, 1.0) > bright (0.5f, 0.2) + 1.5, fmt ("so is a hard note than a soft one (%.1f against %.1f dB)", bright (0.5f, 1.0), bright (0.5f, 0.2)));
    }

    std::printf ("\n[18] Bowed: the tone lasts as long as the bow, and is the string's own motion wherever the knobs are\n");
    for (const auto& in : kInstruments)
    {
        if (! in.bowed) continue;
        constexpr double fs = 48000.0;
        int wrong = 0, all = 0;
        double steadiest = 0.0;
        for (int k = 0; k < 4; ++k)
            for (const float place : { 0.02f, 0.14f, 0.30f, 0.50f })
                for (const float press : { 0.0f, 0.5f, 1.0f })
                for (const float ring : { 0.0f, 0.5f, 1.0f })
                {
                    StringParams p;
                    p.type = in.type;
                    p.position = place;
                    p.touch = press;
                    p.ring = ring;
                    p.body = 0.0f; // the bare string: a body would weigh the partials
                    const int note = in.low + (in.high - in.low) * k / 3;
                    const auto x = play (fs, p, note, 0.75);
                    // Heard at the pitch the finger landed on: a few cents off, an upper partial falls beside the window and seems missing.
                    double f = hzOf (note), first = -1000.0;
                    for (double cents = -12.0; cents <= 12.0; cents += 1.0)
                        if (const double at = hzOf (note) * std::exp2 (cents / 1200.0), here = partialDb (x, fs, at, 0.5); here > first)
                        {
                            first = here;
                            f = at;
                        }
                    // The motion of a good stroke is one jump a period, a sawtooth: every partial is weaker than the first. A squeal is an octave up, a
                    // crack or a scrape has no fundamental to speak of.
                    bool good = first > -30.0;
                    for (int h = 2; h <= 4; ++h)
                        good = good && partialDb (x, fs, h * f, 0.5) < first - 3.0;
                    wrong += good ? 0 : 1;
                    ++all;
                    if (k == 1 && place == 0.14f && press == 0.5f && ring == 0.5f)
                        steadiest = std::fabs (levelDb (x, fs, 0.35, 0.5) - levelDb (x, fs, 0.6, 0.75));
                }
        check (wrong == 0 && steadiest < 3.5, fmt ("%s: %d of %d settings speak; held, the level moves by %.2f dB", in.name, all - wrong, all, steadiest));

        StringParams p;
        p.type = in.type;
        p.ring = 0.0f;
        const auto damped = play (fs, p, (in.low + in.high) / 2, 0.8, 0.6);
        p.ring = 0.5f;
        const auto y = play (fs, p, (in.low + in.high) / 2, 1.2, 0.6);
        check (levelDb (damped, fs, 0.70, 0.75) < levelDb (y, fs, 0.70, 0.75) - 6.0, fmt ("%s: RING at 0%% stops it sooner once the bow is off (%.1f against %.1f dB)", in.name, levelDb (damped, fs, 0.70, 0.75), levelDb (y, fs, 0.70, 0.75)));
        check (levelDb (y, fs, 0.4, 0.6) > levelDb (y, fs, 1.0, 1.2) + 20.0, fmt ("%s: with the bow off it dies away (%.1f to %.1f dB in half a second)", in.name, levelDb (y, fs, 0.4, 0.6), levelDb (y, fs, 1.0, 1.2)));
    }

    std::printf ("\n[19] The body colours the string, and the strings are gone when they are off\n");
    {
        constexpr double fs = 48000.0;
        StringParams p;
        p.type = StringType::doubleBass;
        p.body = 0.0f;
        const auto bare = play (fs, p, 31, 0.7);
        p.body = 1.0f;
        const auto full = play (fs, p, 31, 0.7);
        const double f = hzOf (31), at = partialDb (full, fs, 2.0 * f, 0.4) - partialDb (bare, fs, 2.0 * f, 0.4), away = partialDb (full, fs, 7.0 * f, 0.4) - partialDb (bare, fs, 7.0 * f, 0.4);
        check (at > away + 4.0, fmt ("a double bass lifts 98 Hz, where its body rings, %.1f dB more than 343 Hz", at - away));
    }

    const auto engineRender = [] (Engine& e, const EngineParams& p, int blocks, const std::vector<MidiEvent>& first)
    {
        std::vector<float> l (256), r (256), out;
        for (int b = 0; b < blocks; ++b)
        {
            e.process (l.data(), r.data(), 256, first.data(), b == 0 ? (int) first.size() : 0, p);
            out.insert (out.end(), l.begin(), l.end());
            out.insert (out.end(), r.begin(), r.end());
        }
        return out;
    };
    const auto same = [] (const std::vector<float>& a, const std::vector<float>& b) { return a.size() == b.size() && std::memcmp (a.data(), b.data(), a.size() * sizeof (float)) == 0; };
    const auto loudest = [] (const std::vector<float>& x, size_t from) { float m = 0.0f; for (size_t i = from; i < x.size(); ++i) m = std::max (m, std::isfinite (x[i]) ? std::fabs (x[i]) : 1.0e9f); return m; };
    const std::vector<MidiEvent> chord { { MidiEvent::Type::noteOn, 0, 0, 52, 0.8f }, { MidiEvent::Type::noteOn, 9, 0, 59, 0.8f } };
    {
        EngineParams plain, turned;
        turned.string = { StringType::off, 0.4f, 1.0f, 1.0f, 1.0f };
        Engine a, b;
        a.prepare (48000.0);
        b.prepare (48000.0);
        const auto before = engineRender (a, plain, 60, chord);
        check (same (before, engineRender (b, turned, 60, chord)), "with TYPE off the other four knobs change nothing, bit for bit");
        turned.string.type = StringType::cello;
        engineRender (b, turned, 60, chord);
        b.reset();
        check (same (before, engineRender (b, plain, 60, chord)), "after a cello and a reset() the oscillators are what they were, bit for bit");
    }

    std::printf ("\n[20] Strings in the synth: poly, slurs, a release, a change of instrument under a held note, extremes\n");
    {
        EngineParams p;
        p.string.type = StringType::steel;
        p.oscMix = 0.0f;
        p.subLevel = 0.0f;
        p.chorusMode = ChorusMode::off;
        p.echoMix = 0.0f;
        p.ampReleaseMs = 40.0f;
        Engine e;
        e.prepare (48000.0);
        const auto first = engineRender (e, p, 40, chord);
        const auto off = engineRender (e, p, 1600, { { MidiEvent::Type::noteOff, 0, 0, 52, 0.0f }, { MidiEvent::Type::noteOff, 0, 0, 59, 0.0f } });
        check (loudest (first, 0) > 0.03f && loudest (off, off.size() / 2) < 1.0e-5f && e.activeVoices.load() == 0, fmt ("a chord sounds (peak %.2f) and is silent after the release", loudest (first, 0)));
        e.reset();
        check (same (first, engineRender (e, p, 40, chord)), "the same chord after a reset() is the same, bit for bit");

        p.voiceMode = VoiceMode::mono;
        p.string.type = StringType::violin;
        p.ampSustain = 1.0f;
        e.reset();
        engineRender (e, p, 120, { { MidiEvent::Type::noteOn, 0, 0, 67, 0.8f } });
        const auto slur = engineRender (e, p, 12, { { MidiEvent::Type::noteOn, 0, 0, 69, 0.8f } });
        double quiet = 1.0e9;
        for (size_t block = 0; block + 512 <= slur.size(); block += 512) // 5 ms each: the bow never leaves the string
            quiet = std::min (quiet, (double) std::fabs (*std::max_element (slur.begin() + (long) block, slur.begin() + (long) block + 256)));
        check (quiet > 0.05, fmt ("a slur goes on sounding from note to note (never under %.2f)", quiet));

        p.string.type = StringType::nylon;
        e.reset();
        const auto rung = engineRender (e, p, 200, { { MidiEvent::Type::noteOn, 0, 0, 69, 0.8f } });
        const auto hammered = engineRender (e, p, 12, { { MidiEvent::Type::noteOn, 0, 0, 71, 0.8f } });
        check (loudest (hammered, 0) > 3.0f * loudest (rung, rung.size() - 6144) && loudest (hammered, 0) < 0.9f * loudest (rung, 0),
               fmt ("a hammer-on sounds the string again, softer than a pluck (%.3f, after it had rung down to %.3f from %.3f)", loudest (hammered, 0), loudest (rung, rung.size() - 6144), loudest (rung, 0)));

        const auto faded = engineRender (e, p, 200, {});
        const auto pulled = engineRender (e, p, 12, { { MidiEvent::Type::noteOff, 0, 0, 71, 0.0f } });
        check (loudest (pulled, 0) > 3.0f * loudest (faded, faded.size() - 6144), fmt ("letting the second note go is a pull-off: the first sounds again (%.3f, after %.3f)", loudest (pulled, 0), loudest (faded, faded.size() - 6144)));
        {
            auto released = p;
            released.ampReleaseMs = 3000.0f;
            engineRender (e, released, 80, { { MidiEvent::Type::noteOff, 0, 0, 69, 0.0f } });
            const float tail = loudest (engineRender (e, released, 8, {}), 0);
            released.string.type = StringType::steel;
            check (loudest (engineRender (e, released, 20, {}), 0) <= tail, "another instrument chosen after the key is up does not pluck the note again");
            e.reset();
            engineRender (e, p, 4, { { MidiEvent::Type::noteOn, 0, 0, 69, 0.8f } });
        }

        engineRender (e, p, 200, {});
        p.string.type = StringType::electric;
        const auto changed = engineRender (e, p, 30, {});
        check (loudest (changed, 0) > 0.03f && loudest (changed, 0) < 2.0f, fmt ("another instrument chosen under a held note sounds at once (peak %.2f)", loudest (changed, 0)));

        float most = 0.0f;
        for (int t = 1; t < kNumStringTypes; ++t)
            for (const float at : { 0.0f, 1.0f })
                for (const double fs : { 8000.0, 192000.0 })
                {
                    EngineParams x;
                    x.voiceMode = VoiceMode::unison;
                    x.string = { (StringType) t, at, at, 1.0f, 1.0f }; // PLACE outside its range is held inside it
                    x.lfoPitchCents = 100.0f;
                    x.masterGainDb = 0.0f;
                    x.echoMix = 0.0f;
                    Engine y;
                    y.prepare (fs);
                    most = std::max (most, loudest (engineRender (y, x, fs < 10000.0 ? 80 : 160, { { MidiEvent::Type::noteOn, 0, 0, 0, 1.0f }, { MidiEvent::Type::noteOn, 0, 0, 64, 1.0f }, { MidiEvent::Type::noteOn, 0, 0, 127, 1.0f } }), 0));
                }
        check (most < 8.0f, fmt ("notes 0 to 127 at 8 and 192 kHz, every knob at both ends: finite, peak %.2f", most));
    }

    {
        // The tone moves by itself: in a recorded note the dark and the bright part rise and fall apart from each other. No vibrato here.
        constexpr double fs = 48000.0;
        for (const auto type : { StringType::violin, StringType::cello })
        {
            StringParams p;
            p.type = type;
            const double hz = hzOf (type == StringType::violin ? 69 : 50);
            StringVoice v;
            v.prepare (fs);
            v.trigger (0.8, false);
            std::vector<double> x ((size_t) (6.0 * fs));
            for (auto& y : x) y = v.next (hz, p, true);
            const auto tilt = [&] (double at)
            {
                double low = 0.0, high = 0.0;
                for (int h = 1; h <= 12; ++h)
                    (h <= 3 ? low : high) += h <= 3 || h >= 7 ? std::pow (10.0, partialDb (x, fs, h * hz, at, 0.08) / 10.0) : 0.0;
                return 10.0 * std::log10 (high / low);
            };
            std::vector<double> t;
            double mean = 0.0, sum = 0.0;
            for (double at = 1.0; at < 5.8; at += 0.04) t.push_back (tilt (at));
            for (const double y : t) mean += y / (double) t.size();
            for (const double y : t) sum += (y - mean) * (y - mean) / (double) t.size();
            const char* name = type == StringType::violin ? "violin" : "cello";
            check (std::sqrt (sum) > 0.9 && std::sqrt (sum) < 4.0, fmt ("%s: held without vibrato, its brightness moves by %.1f dB (0.9 to 4)", name, std::sqrt (sum)));
        }

        // A slur: the bow gives way and comes back
        StringParams p;
        p.type = StringType::cello;
        p.body = 0.0f; // the room fills the gap, as it should
        StringVoice v;
        v.prepare (fs);
        v.trigger (0.8, false);
        std::vector<double> x ((size_t) (2.0 * fs));
        for (size_t i = 0; i < x.size(); ++i)
        {
            if (i == (size_t) fs) v.trigger (0.8, true);
            x[i] = v.next (hzOf (i < (size_t) fs ? 50 : 52), p, true);
        }
        double least = 100.0;
        for (double t = 1.0; t < 1.15; t += 0.01) least = std::min (least, levelDb (x, fs, t, t + 0.03));
        const double around = 0.5 * (levelDb (x, fs, 0.6, 0.95) + levelDb (x, fs, 1.4, 1.9));
        check (least < around - 3.0 && least > around - 14.0, fmt ("in a slur the bow gives way by %.1f dB (3 to 14)", around - least));

        // Four players come in one after the other
        Engine e;
        e.prepare (fs);
        EngineParams q;
        q.string.type = StringType::viola;
        q.voiceMode = VoiceMode::unison;
        q.subLevel = q.oscMix = q.noiseLevel = q.echoMix = q.filterEnvAmt = 0.0f;
        q.cutoffHz = 16000.0f;
        q.ampAttackMs = 1.0f;
        q.chorusMode = ChorusMode::off;
        std::array<float, 288> l {}, r {}; // 6 ms: only the first, on the left, plays
        const MidiEvent on { MidiEvent::Type::noteOn, 0, 0, 57, 0.8f };
        e.process (l.data(), r.data(), 288, &on, 1, q);
        double left = 0.0, right = 0.0;
        for (size_t i = 0; i < l.size(); ++i) { left += l[i] * l[i]; right += r[i] * r[i]; }
        check (left > 20.0 * right && left > 0.0, "a bowed section does not start on one instant: in its first 6 ms one player sounds");
    }

    std::printf ("\n[23] A guitar is plucked, not switched on: its partials beat, the wood knocks, the nail scrapes, and no two plucks are alike\n");
    for (const auto type : { StringType::nylon, StringType::steel, StringType::electric })
    {
        constexpr double fs = 48000.0;
        const char* name = type == StringType::nylon ? "nylon" : type == StringType::steel ? "steel" : "electric";
        StringParams p;
        p.type = type;
        p.position = 0.17f;
        double beats = 0.0;
        for (const int note : { 45, 50, 55 })
        {
            const auto x = play (fs, p, note, 1.6);
            for (int h = 1; h <= 8; ++h)
            {
                // how far the partial's level strays from the straight line of a string that swings one way only
                std::vector<double> t, l;
                for (double at = 0.1; at < 1.3; at += 0.02)
                {
                    t.push_back (at);
                    l.push_back (partialDb (x, fs, h * hzOf (note), at, 0.1));
                }
                double mt = 0.0, ml = 0.0, tt = 0.0, tl = 0.0, sum = 0.0;
                for (size_t i = 0; i < t.size(); ++i) { mt += t[i] / (double) t.size(); ml += l[i] / (double) t.size(); }
                for (size_t i = 0; i < t.size(); ++i) { tt += (t[i] - mt) * (t[i] - mt); tl += (t[i] - mt) * (l[i] - ml); }
                for (size_t i = 0; i < t.size(); ++i) sum += std::pow (l[i] - ml - tl / tt * (t[i] - mt), 2.0) / (double) t.size();
                beats += std::sqrt (sum) / 24.0;
            }
        }
        check (beats > 0.6 && beats < 4.0, fmt ("%s: the partials of the lower strings stray %.1f dB from a straight fall (0.6 to 4)", name, beats));

        if (type == StringType::electric)
            continue; // no wood to knock on

        // note by note: a partial in a hole of the body must not swallow the note
        double drop = 0.0;
        int where = 0;
        std::vector<double> levels;
        for (int note = 45; note <= 83; ++note)
            levels.push_back (levelDb (play (fs, p, note, 0.45), fs, 0.05, 0.4));
        for (size_t i = 1; i + 1 < levels.size(); ++i)
            if (const double d = 0.5 * (levels[i - 1] + levels[i + 1]) - levels[i]; d > drop)
            {
                drop = d;
                where = 45 + (int) i;
            }
        check (drop < 3.0, fmt ("%s: no note drops out between its neighbours (at most %.1f dB, note %d; limit 3)", name, drop, where));

        const auto high = play (fs, p, 76, 0.5);
        const double f = hzOf (76), wood = partialDb (high, fs, type == StringType::nylon ? 204.0 : 196.0, 0.0, 0.05) - partialDb (high, fs, f, 0.05);
        check (wood > -18.0 && wood < 10.0, fmt ("%s: under a high E the wood knocks at its own low note, %.1f dB against the string (-18 to 10, as recorded)", name, wood));

        const auto hiss = [&] (double from, double to)
        {
            double sum = 0.0;
            for (size_t i = (size_t) (from * fs) + 1; i < (size_t) (to * fs); ++i)
            {
                const double d = high[i] - 2.0 * high[i - 1] + (i > 1 ? high[i - 2] : 0.0); // twice differenced: the top of the range
                sum += d * d;
            }
            return 10.0 * std::log10 (sum / ((to - from) * fs) + 1.0e-20);
        };
        check (hiss (0.0, 0.006) > hiss (0.1, 0.2) + 12.0, fmt ("%s: the start has %.0f dB more hiss than the note that follows", name, hiss (0.0, 0.006) - hiss (0.1, 0.2)));

        StringVoice v;
        v.prepare (fs);
        std::array<std::vector<double>, 9> plucks;
        for (auto& x : plucks)
        {
            v.trigger (0.8, false);
            x.resize ((size_t) (0.6 * fs));
            for (auto& y : x) y = v.next (hzOf (55), p, true);
        }
        double apart = 0.0; // the mean: a partial that is plucked near its node changes by far more
        for (int h = 2; h <= 8; ++h)
            for (size_t i = 1; i < plucks.size(); ++i)
                apart += std::fabs (partialDb (plucks[i - 1], fs, h * hzOf (55), 0.05) - partialDb (plucks[i], fs, h * hzOf (55), 0.05)) / (7.0 * (double) (plucks.size() - 1));
        check (apart > 1.5 && apart < 6.0, fmt ("%s: the same note plucked again differs by %.1f dB a partial", name, apart));
    }

    std::printf ("\n[22] A bowed note is alive: recorded ones move their partials by 2 to 5 dB and their level by 1 to 3\n");
    for (const auto& in : kInstruments)
    {
        if (! in.bowed) continue;
        constexpr double fs = 48000.0;
        StringParams p;
        p.type = in.type;
        p.body = 0.7f;
        const auto spread = [] (const std::vector<double>& v)
        {
            double mean = 0.0, sum = 0.0;
            for (const double x : v) mean += x / (double) v.size();
            for (const double x : v) sum += (x - mean) * (x - mean) / (double) v.size();
            return std::sqrt (sum);
        };
        double moves = 0.0, level = 0.0, quietest = 100.0, loudestNote = -100.0;
        for (int k = 0; k < 6; ++k)
        {
            const double hz = hzOf (in.low + 12 + (in.high - in.low - 24) * k / 5);
            StringVoice v;
            v.prepare (fs);
            v.trigger (0.8, false);
            std::vector<double> x ((size_t) (3.0 * fs));
            for (auto& y : x)
                y = v.next (hz * std::exp2 (0.01 * v.vibrato (5.5)), p, true); // 12 cents
            const double window = std::max (0.05, 6.0 / hz);
            for (int h = 1; h <= 6; ++h)
            {
                std::vector<double> track;
                for (double t = 0.8; t < 2.8; t += 0.02)
                    track.push_back (partialDb (x, fs, h * hz, t, window));
                moves += spread (track) / 36.0;
            }
            std::vector<double> levels;
            for (double t = 0.8; t < 2.8; t += 0.1)
                levels.push_back (levelDb (x, fs, t, t + 0.1));
            level += spread (levels) / 6.0;
            const double whole = levelDb (x, fs, 0.8, 2.8);
            quietest = std::min (quietest, whole);
            loudestNote = std::max (loudestNote, whole);
        }
        check (moves > 1.0 && moves < 5.0, fmt ("%s: with vibrato the first six partials move by %.1f dB (1 to 5)", in.name, moves));
        check (level > 0.4 && level < 3.0, fmt ("%s: the bow is not even, the level wanders by %.1f dB (0.4 to 3)", in.name, level));
        check (loudestNote - quietest < 6.0, fmt ("%s: yet no note is lost in the body: %.1f dB from the weakest to the strongest (limit 6)", in.name, loudestNote - quietest));
    }
    {
        StringParams p;
        p.type = StringType::cello;
        const auto sing = [&] (StringVoice& v)
        {
            v.trigger (0.8, false);
            std::vector<double> x (24000);
            for (auto& y : x)
                y = v.next (147.0, p, true);
            return x;
        };
        StringVoice fresh, moved;
        moved.prepare (48000.0);
        moved.seed (1);
        sing (moved);
        moved.prepare (96000.0);
        moved.seed (1);
        fresh.prepare (96000.0);
        fresh.seed (1);
        const auto a = sing (fresh), b = sing (moved);
        double apart = 0.0;
        for (size_t i = 0; i < a.size(); ++i)
            apart = std::max (apart, std::fabs (a[i] - b[i]));
        check (apart < 1.0e-12, fmt ("after a change of sample rate a string is as if it had been new (%.3f apart)", apart));
    }
    {
        StringVoice one, two;
        one.prepare (48000.0);
        two.prepare (48000.0);
        one.seed (1);
        two.seed (99);
        StringParams p;
        p.type = StringType::violin;
        one.trigger (0.8, false);
        two.trigger (0.8, false);
        double early = 0.0, late = 0.0, apart = 0.0;
        for (int i = 0; i < 4 * 48000; ++i)
        {
            const double a = one.vibrato (5.5), b = two.vibrato (5.5);
            one.next (440.0, p, true);
            two.next (440.0, p, true);
            (i < 7200 ? early : late) = std::max (i < 7200 ? early : late, std::fabs (a));
            if (i > 3 * 48000)
                apart = std::max (apart, std::fabs (a - b));
        }
        check (early < 0.1 && late > 0.8, fmt ("vibrato grows in: %.2f of its depth in the first 0.15 s, %.2f later", early, late));
        check (apart > 0.5, fmt ("two players do not swing together (%.1f apart after 3 s)", apart));
    }

    {
        // Steel is not nylon: recorded, its band above 5 kHz is 15 to 40 dB stronger a third of a second after the pluck
        constexpr double fs = 48000.0;
        const auto topDb = [&] (StringType type, int note, double at)
        {
            StringParams p;
            p.type = type;
            p.play = type == StringType::nylon ? StringPlay::plucked : StringPlay::longNote; // each with the hand it is known for
            const auto x = play (fs, p, note, at + 0.2);
            return aboveDb (x, fs, 5000.0, at);
        };
        for (const int note : { 45, 57, 69 })
        {
            const double steel = topDb (StringType::steel, note, 0.33), nylon = topDb (StringType::nylon, note, 0.33);
            check (steel > nylon + 12.0 && steel > -45.0, fmt ("note %d: a third of a second on, steel has %.0f dB of its tone above 5 kHz, nylon %.0f (12 apart, steel over -45)", note, steel, nylon));
        }
    }

    std::printf ("\n[25] Bowed, against recordings: the tone's balance, and no two strokes alike\n");
    {
        constexpr double fs = 48000.0;
        // A stroke of a voice's own, as a phrase has them: `which` picks the voice.
        const auto stroke = [&] (StringType type, int note, uint32_t which)
        {
            StringVoice v;
            v.prepare (fs);
            v.seed (which * 2654435u + 1u);
            v.trigger (0.8, false);
            StringParams p;
            p.type = type;
            p.position = 0.14f;
            p.touch = 0.55f;
            p.body = 0.72f;
            std::vector<double> x ((size_t) (0.9 * fs));
            for (auto& y : x)
                y = v.next (hzOf (note), p, true);
            return x;
        };
        // Over notes a fourth apart, as a phrase uses them. Ten recordings by eight violinists have -9.7 to -1.5 dB there, half of them under -5; five recorded cello notes have -8.
        const auto above = [&] (StringType type, int low, int high, double hz)
        {
            double sum = 0.0;
            int notes = 0;
            for (int note = low; note <= high; note += 5, ++notes)
                sum += std::pow (10.0, aboveDb (stroke (type, note, (uint32_t) note), fs, hz, 0.4) / 10.0);
            return 10.0 * std::log10 (sum / notes);
        };
        const double violin = above (StringType::violin, 55, 80, 1400.0), cello = above (StringType::cello, 36, 61, 700.0);
        check (violin < -4.0 && violin > -9.0, fmt ("violin: %.1f dB of the tone is above 1.4 kHz (-9 to -4)", violin));
        check (cello < -6.5 && cello > -12.0, fmt ("cello: %.1f dB of the tone is above 700 Hz (-12 to -6.5)", cello));

        std::vector<double> level, landed, settled;
        for (uint32_t i = 0; i < 24; ++i)
        {
            const auto x = stroke (StringType::violin, 69, i);
            level.push_back (levelDb (x, fs, 0.2, 0.6));
            landed.push_back (firstPartialCentsOff (x, fs, hzOf (69), 0.0));
            settled.push_back (firstPartialCentsOff (x, fs, hzOf (69), 0.4));
        }
        const auto spread = [] (const std::vector<double>& v)
        {
            double mean = 0.0, sum = 0.0;
            for (const double y : v) mean += y / (double) v.size();
            for (const double y : v) sum += (y - mean) * (y - mean) / (double) v.size();
            return std::sqrt (sum);
        };
        check (spread (level) > 1.2 && spread (level) < 2.2, fmt ("the same note bowed 24 times: its level spreads by %.1f dB (1.2 to 2.2: more would drown what the player asks for)", spread (level)));
        // In a slur the next note's loudness comes without a step: the jump from sample to sample is no larger than while a note is held.
        double step = 0.0;
        for (uint32_t i = 0; i < 24; ++i)
        {
            StringVoice v;
            v.prepare (fs);
            v.seed (i * 2654435u + 1u);
            v.trigger (0.8, false);
            StringParams p;
            p.type = StringType::cello;
            p.body = 0.72f;
            std::vector<double> x ((size_t) fs);
            for (size_t n = 0; n < x.size(); ++n)
            {
                if (n == x.size() / 2)
                    v.trigger (0.8, true);
                x[n] = v.next (hzOf (48), p, true);
            }
            const auto edge = [&] (size_t a, size_t b) { double most = 0.0; for (size_t n = a; n < b; ++n) most = std::max (most, std::fabs (x[n] - 2.0 * x[n - 1] + x[n - 2])); return most; };
            step = std::max (step, edge (x.size() / 2 - 2, x.size() / 2 + 4) / edge (x.size() / 4, x.size() / 2 - 4));
        }
        check (step < 1.1, fmt ("a slur begins without a step (%.2f times the sharpest of the note before, limit 1.1)", step));
        check (spread (landed) > 1.5 * spread (settled) && spread (landed) > 3.0 && spread (settled) < 4.0, fmt ("the finger lands within %.1f cents and settles to %.1f (over 3, and under 4)", spread (landed), spread (settled)));
    }

    std::printf ("\n[26] Wood: what sounds between a string's partials is its body, struck or rubbed, and the body gives little below its own lowest note\n");
    {
        constexpr double fs = 48000.0;
        // Half way between the partials from `low` to `high` Hz, against the strongest partial.
        const auto between = [] (const std::vector<double>& x, double rate, double f, double low, double high, double at, double seconds)
        {
            double strongest = -200.0, power = 0.0;
            int count = 0;
            for (int h = 1; h <= 8; ++h)
                strongest = std::max (strongest, partialDb (x, rate, h * f, at, seconds));
            for (int h = 0; (h + 0.5) * f < high; ++h)
                if (const double hz = (h + 0.5) * f; hz > low)
                {
                    power += std::pow (10.0, partialDb (x, rate, hz, at, seconds) / 10.0);
                    ++count;
                }
            return 10.0 * std::log10 (power / count) - strongest;
        };
        for (const auto type : { StringType::nylon, StringType::steel })
        {
            const char* name = type == StringType::nylon ? "nylon" : "steel";
            StringParams p;
            p.type = type;
            p.position = type == StringType::nylon ? 0.22f : 0.12f;
            p.touch = type == StringType::nylon ? 0.35f : 0.75f;
            p.body = 0.65f;
            double knock = 0.0, bottom = 0.0;
            for (const int note : { 59, 64, 69, 74 })
                knock += between (play (fs, p, note, 0.3), fs, hzOf (note), 250.0, 2000.0, 0.0, 0.1) / 4.0;
            for (const int note : { 40, 42, 44 })
            {
                const auto x = play (fs, p, note, 0.8);
                bottom += (partialDb (x, fs, hzOf (note), 0.1, 0.5) - std::max (partialDb (x, fs, 2.0 * hzOf (note), 0.1, 0.5), partialDb (x, fs, 3.0 * hzOf (note), 0.1, 0.5))) / 3.0;
            }
            check (knock > -44.0 && knock < -28.0, fmt ("%s: the first tenth of a second has the wood %.0f dB under the string (-44 to -28)", name, knock));
            check (bottom < -2.0, fmt ("%s: on the lowest notes the first partial is %.0f dB against the next two (under -2)", name, bottom));
        }
        {
            StringParams q;
            q.type = StringType::nylon;
            q.position = 0.22f;
            q.touch = 0.35f;
            q.body = 0.65f;
            std::array<double, 2> knock {};
            for (const int note : { 59, 64, 69, 74 })
                for (size_t i = 0; i < 2; ++i)
                    knock[i] += between (play (i == 0 ? 48000.0 : 192000.0, q, note, 0.3), i == 0 ? 48000.0 : 192000.0, hzOf (note), 250.0, 2000.0, 0.0, 0.1) / 4.0;
            check (near (knock[0], knock[1], 3.0), fmt ("nylon: the wood is as loud at 192 kHz as at 48 kHz (%.1f and %.1f dB)", knock[1], knock[0]));
        }
        StringParams p;
        p.type = StringType::violin;
        p.position = 0.14f;
        p.touch = 0.55f;
        p.body = 0.7f;
        double rub = 0.0;
        for (const int note : { 57, 62, 67, 72, 77 })
            rub += between (play (fs, p, note, 0.9), fs, hzOf (note), 500.0, 2000.0, 0.4, 0.4) / 5.0;
        check (rub > -52.5 && rub < -40.0, fmt ("violin: the bow's rub through the wood is %.1f dB against the tone (-52.5 to -40)", rub));
    }

    std::printf ("\n[27] A guitar in a phrase: no two plucks alike, chords strummed, strings that ring on, a warm box\n");
    {
        constexpr double fs = 48000.0;
        constexpr int kBlock = 480;
        const auto run = [&] (const EngineParams& p, int blocks, const std::vector<std::pair<int, MidiEvent>>& events)
        {
            Engine e;
            e.prepare (fs);
            std::vector<double> out;
            std::array<float, (size_t) kBlock> l {}, r {};
            for (int b = 0; b < blocks; ++b)
            {
                std::vector<MidiEvent> now;
                for (const auto& [at, event] : events)
                    if (at == b)
                        now.push_back (event);
                e.process (l.data(), r.data(), kBlock, now.data(), (int) now.size(), p);
                out.insert (out.end(), l.begin(), l.end());
            }
            return out;
        };
        const auto on = [] (int note) { return MidiEvent { MidiEvent::Type::noteOn, 0, 0, note, 0.7f }; };
        const auto off = [] (int note) { return MidiEvent { MidiEvent::Type::noteOff, 0, 0, note, 0.0f }; };
        EngineParams p;
        p.subLevel = p.oscMix = p.noiseLevel = p.filterEnvAmt = p.keytrack = p.drive = p.drift = p.echoMix = p.resonance = 0.0f;
        p.cutoffHz = 18000.0f;
        p.ampAttackMs = 1.0f;
        p.ampSustain = 1.0f;
        p.ampReleaseMs = 60.0f;
        p.chorusMode = ChorusMode::off;
        p.string.body = 0.65f;
        for (const auto type : { StringType::nylon, StringType::steel })
        {
            p.string.type = type;
            const char* name = type == StringType::nylon ? "nylon" : "steel";

            // the same key at the same velocity, sixteen times
            std::vector<std::pair<int, MidiEvent>> again;
            for (int k = 0; k < 16; ++k)
            {
                again.push_back ({ 60 * k, on (60) });
                again.push_back ({ 60 * k + 40, off (60) });
            }
            const auto x = run (p, 960, again);
            std::array<double, 2> spread {};
            for (const int which : { 0, 1 })
            {
                double sum = 0.0, squares = 0.0;
                for (int k = 0; k < 16; ++k)
                {
                    const std::vector<double> one (x.begin() + 60 * k * kBlock, x.begin() + (60 * k + 14) * kBlock);
                    const double v = which == 0 ? levelDb (one, fs, 0.0, 0.13) : aboveDb (one, fs, 2000.0, 0.0);
                    sum += v / 16.0;
                    squares += v * v / 16.0;
                }
                spread[(size_t) which] = std::sqrt (std::max (0.0, squares - sum * sum));
            }
            check (spread[0] > 0.6 && spread[0] < 2.8 && spread[1] > 0.8 && spread[1] < 3.6, fmt ("%s: the same key again differs by %.1f dB in level and %.1f in brightness (recorded 2.8 and 3.6, some of it meant)", name, spread[0], spread[1]));

            // between two notes the open strings go on; a key that shares nothing with them leaves less
            const double rest = levelDb (x, fs, 0.52, 0.58) - levelDb (x, fs, 0.0, 0.13);
            check (rest > -50.0 && rest < -12.0, fmt ("%s: a tenth of a second after the key it still rings, %.0f dB down (-50 to -12)", name, rest));
        }

        // Its pitch lives, as measured on a thousand recorded notes: a hard pluck starts sharp and settles, and no two land alike.
        {
            p.string.type = StringType::steel;
            double settles = 0.0, least = 100.0, most = -100.0; // settles: hard against soft, since the way it is measured has an attack of its own
            for (const float v : { 1.0f, 0.2f })
            {
                std::vector<std::pair<int, MidiEvent>> events;
                for (int k = 0; k < 10; ++k)
                {
                    events.push_back ({ 60 * k, MidiEvent { MidiEvent::Type::noteOn, 0, 0, 69, v } });
                    events.push_back ({ 60 * k + 50, off (69) });
                }
                const auto x = run (p, 600, events);
                for (int k = 0; k < 10; ++k)
                {
                    const double early = centsOff (x, fs, hzOf (69), 0.6 * k + 0.02), late = centsOff (x, fs, hzOf (69), 0.6 * k + 0.17);
                    settles += (v > 0.5f ? 0.1 : -0.1) * (early - late);
                    least = std::min (least, late);
                    most = std::max (most, late);
                }
            }
            check (settles > 2.0 && settles < 12.0, fmt ("steel: a hard pluck starts %.1f cents sharper than a soft one and settles (2 to 12)", settles));
            // A tremolo is one finger held down: its strokes are many, its place on the fret one.
            {
                StringVoice one;
                one.prepare (fs);
                one.trigger (0.8, false, StringPlay::tremolo);
                double before = 0.0, jump = 0.0;
                for (int i = 0; i < (int) (2.0 * fs); ++i)
                {
                    one.next (hzOf (69), p.string, true);
                    const double cents = one.astray();
                    if (i > 100)
                        jump = std::max (jump, std::fabs (cents - before));
                    before = cents;
                }
                check (jump < 0.1, fmt ("steel: through a tremolo the pitch never jumps by more than %.2f cents (0.1)", jump));
            }
            {
                StringVoice one;
                one.prepare (fs);
                one.trigger (0.8, false);
                double furthest = 0.0;
                for (int i = 0; i < (int) (2.0 * fs); ++i)
                {
                    auto now = p.string;
                    now.type = i < (int) (0.5 * fs) ? StringType::nylon : StringType::steel;
                    one.next (hzOf (69), now, true);
                    const double cents = one.astray();
                    if (i > (int) (0.6 * fs))
                        furthest = std::max (furthest, std::fabs (cents));
                }
                check (furthest > 0.1, fmt ("another guitar chosen under a held note has a living pitch too (%.2f cents)", furthest));
            }
            check (most - least > 3.0 && most - least < 30.0, fmt ("steel: twenty plucks of one key land within %.0f cents of each other (3 to 30)", most - least));
        }

        // Six keys at one instant: the plectrum takes about 6 ms a string, the fingers less, and the next chord soon after comes back up.
        p.string.type = StringType::steel;
        p.velAmp = 1.0f;
        const std::array<int, 6> chord { 40, 47, 52, 56, 59, 64 };
        const auto firstSound = [&] (StringPlay play, int note, bool second)
        {
            // only this string sounds: the others are struck so softly that they are not heard
            p.string.play = play;
            std::vector<std::pair<int, MidiEvent>> events;
            for (const int at : { 0, 20 })
                for (const int n : chord)
                {
                    const bool heard = n == note && (at == 20) == second;
                    events.push_back ({ at, MidiEvent { MidiEvent::Type::noteOn, 0, 0, n, heard ? 1.0f : 0.001f } });
                }
            const auto x = run (p, 32, events);
            double top = 0.0;
            for (const double v : x)
                top = std::max (top, std::fabs (v));
            for (size_t i = second ? 20u * (size_t) kBlock : 0u; i < x.size(); ++i)
                if (std::fabs (x[i]) > 0.05 * top)
                    return 1000.0 * (double) i / fs - (second ? 200.0 : 0.0);
            return -1.0;
        };
        const double down = firstSound (StringPlay::longNote, 64, false) - firstSound (StringPlay::longNote, 40, false);
        const double up = firstSound (StringPlay::longNote, 40, true) - firstSound (StringPlay::longNote, 64, true);
        const double fingers = firstSound (StringPlay::plucked, 64, false) - firstSound (StringPlay::plucked, 40, false);
        check (down > 15.0 && down < 45.0, fmt ("picked: a chord is strummed from the lowest string to the highest in %.0f ms (15 to 45)", down));
        check (up > 15.0 && up < 45.0, fmt ("picked: the next chord 0.2 s later comes back up in %.0f ms (15 to 45)", up));
        check (fingers > 3.0 && fingers < 18.0, fmt ("fingered: the strings of a chord sound within %.0f ms (3 to 18)", fingers));

        // A chord a hand has spread over a few milliseconds is one stroke: its strings are as bright and as loud as when they start together.
        {
            p.string.play = StringPlay::longNote;
            const auto stringIn = [&] (size_t heard, int apart) // the others are struck too softly to be heard
            {
                Engine e;
                e.prepare (fs);
                std::vector<double> out;
                std::array<float, (size_t) kBlock> l {}, r {};
                std::vector<MidiEvent> events;
                for (size_t i = 0; i < chord.size(); ++i)
                    events.push_back ({ MidiEvent::Type::noteOn, (int) i * apart, 0, chord[i], i == heard ? 0.8f : 0.001f });
                for (int b = 0; b < 40; ++b)
                {
                    e.process (l.data(), r.data(), kBlock, b == 0 ? events.data() : nullptr, b == 0 ? (int) events.size() : 0, p);
                    out.insert (out.end(), l.begin(), l.end());
                }
                double top = 0.0;
                for (const double v : out)
                    top = std::max (top, std::fabs (v));
                size_t at = 0; // from where this string begins, wherever that is
                while (at + 1 < out.size() && std::fabs (out[at]) < 0.05 * top)
                    ++at;
                const std::vector<double> own (out.begin() + (long) at, out.begin() + (long) std::min (out.size(), at + (size_t) (0.3 * fs)));
                return aboveDb (own, fs, 1500.0, 0.0) + levelDb (own, fs, 0.0, 0.3);
            };
            double worst = 0.0;
            for (size_t i = 0; i < chord.size(); ++i)
                worst = std::max (worst, std::fabs (stringIn (i, 0) - stringIn (i, 72)));
            check (worst < 0.6, fmt ("a chord played over 7 ms is one stroke: each string's highs within %.2f dB of the chord struck together (limit 0.6)", worst));
        }

        // The fingers reach the high notes too
        p.velAmp = 0.5f;
        p.string.type = StringType::nylon;
        p.string.play = StringPlay::plucked;
        const auto loudAt = [&] (int note) // eight plucks, since no two are as loud
        {
            double sum = 0.0;
            for (int k = 0; k < 8; ++k)
            {
                StringVoice v;
                v.prepare (fs);
                v.seed (77u + 991u * (uint32_t) k);
                v.trigger (0.8, false, StringPlay::plucked);
                std::vector<double> x;
                for (int i = 0; i < 14400; ++i)
                    x.push_back (v.next (hzOf (note), p.string, true));
                sum += levelDb (x, fs, 0.0, 0.3) / 8.0;
            }
            return sum;
        };
        const double middleNote = loudAt (57), highE = middleNote - loudAt (76), highB = middleNote - loudAt (83);
        check (highE < 9.0 && highB < 9.0, fmt ("nylon, fingered: a high E is %.1f dB and a high B %.1f dB under an A in the middle (limit 9)", highE, highB));
        p.string.type = StringType::steel;

        double flat = 0.0;
        for (const double rate : { 8000.0, 44100.0, 192000.0 })
        {
            OpenStrings open;
            open.prepare (rate);
            std::vector<double> x;
            for (int i = 0; i < (int) (2.0 * rate); ++i)
                x.push_back (open.next (i == 0 ? 1.0 : 0.0, 1.0));
            flat = std::max (flat, std::fabs (centsOff (x, rate, 110.0, 0.5)));
        }
        check (flat < 3.0, fmt ("the open strings are in tune at 8, 44.1 and 192 kHz (at most %.1f cents off)", flat));

        // Only the players of a bowed section come in one after the other
        p.voiceMode = VoiceMode::unison;
        double late = 0.0;
        for (const auto type : { StringType::steel, StringType::electricBass, StringType::pizzicato })
        {
            p.string.type = type;
            const auto x = run (p, 10, { { 0, on (57) } });
            const double whole = levelDb (x, fs, 0.0, 0.006) - levelDb (x, fs, 0.03, 0.06);
            late = std::min (late, whole);
        }
        check (late > -9.0, fmt ("Unison of plucked strings starts together (its first 6 ms at least %.1f dB; limit -9)", late));
        p.voiceMode = VoiceMode::poly;
        p.string.type = StringType::steel;

        // Recorded, the same notes have 9 to 11 dB more between 150 and 300 Hz than between 700 and 2000 Hz; without the box's two broad curves they had less.
        p.string.play = StringPlay::longNote;
        double low = 0.0, middle = 0.0;
        for (const int note : { 45, 50, 55, 59, 62, 64, 67, 69 })
        {
            const auto x = run (p, 50, { { 0, on (note) } });
            const auto above = [&] (double hz) { return std::pow (10.0, aboveDb (x, fs, hz, 0.0) / 10.0) * std::pow (10.0, levelDb (x, fs, 0.0, 0.45) / 10.0); };
            low += above (150.0) - above (300.0);
            middle += above (700.0) - above (2000.0);
        }
        const double warm = 10.0 * std::log10 (low / middle);
        check (warm > 3.0 && warm < 14.0, fmt ("steel: between 150 and 300 Hz it has %.1f dB more than between 700 and 2000 (3 to 14)", warm));
    }

    std::printf ("\n[24] PLAY: eight ways to play a string, by the knob or by the low keys C0 to G0\n");
    {
        constexpr double fs = 48000.0;
        constexpr int kBlock = 480;
        using Type = MidiEvent::Type;
        // `events` by block; the left channel
        const auto run = [&] (const EngineParams& p, int blocks, const std::vector<std::pair<int, MidiEvent>>& events)
        {
            Engine e;
            e.prepare (fs);
            std::vector<double> out;
            std::array<float, (size_t) kBlock> l {}, r {};
            for (int b = 0; b < blocks; ++b)
            {
                std::vector<MidiEvent> now;
                for (const auto& [at, event] : events)
                    if (at == b)
                        now.push_back (event);
                e.process (l.data(), r.data(), kBlock, now.data(), (int) now.size(), p);
                out.insert (out.end(), l.begin(), l.end());
            }
            return out;
        };
        const auto on = [] (int note, float v = 0.8f) { return MidiEvent { Type::noteOn, 0, 0, note, v }; };
        const auto off = [] (int note) { return MidiEvent { Type::noteOff, 0, 0, note, 0.0f }; };
        const auto stringOf = [] (StringType type, StringPlay play)
        {
            EngineParams p;
            p.string.type = type;
            p.string.body = 0.7f;
            p.string.play = play;
            p.voiceMode = VoiceMode::mono;
            p.subLevel = p.oscMix = p.noiseLevel = p.filterEnvAmt = p.keytrack = p.drive = p.drift = p.echoMix = p.resonance = 0.0f;
            p.cutoffHz = 16000.0f;
            p.ampAttackMs = 2.0f;
            p.ampSustain = 1.0f;
            p.chorusMode = ChorusMode::off;
            return p;
        };
        const auto bright = [&] (const std::vector<double>& x, double from, double to) // the partials from the 5th to the 12th against the first two
        {
            double high = 0.0, low = 0.0;
            for (int h = 1; h <= 12; ++h)
                (h <= 2 ? low : high) += h <= 2 || h >= 5 ? std::pow (10.0, partialDb (x, fs, h * hzOf (57), from, to - from) / 10.0) : 0.0;
            return 10.0 * std::log10 (high / low + 1.0e-12);
        };

        for (const auto type : { StringType::cello, StringType::steel })
        {
            const char* name = type == StringType::cello ? "cello" : "steel guitar";
            const bool bow = type == StringType::cello;
            std::array<std::vector<double>, (size_t) kNumPlays> x;
            for (int k = 0; k < kNumPlays; ++k)
                x[(size_t) k] = run (stringOf (type, (StringPlay) k), 200, { { 0, on (57) } });
            const auto& normal = x[0];

            bool silent = true;
            int wrong = 0;
            for (int k = 0; k < kNumPlays; ++k)
            {
                const auto y = run (stringOf (type, StringPlay::keys), 210, { { 0, on (kFirstPlayKey + k) }, { 3, off (kFirstPlayKey + k) }, { 10, on (57) } });
                // the key itself is silent, and what it chose is what the knob would have chosen
                silent = silent && levelDb (y, fs, 0.0, 0.1) < -100.0;
                const double byKey = levelDb (y, fs, 0.4, 1.0), byKnob = levelDb (x[(size_t) k], fs, 0.3, 0.9);
                wrong += std::fabs (byKey - byKnob) < 1.5 && std::fabs (partialDb (y, fs, hzOf (57), 0.4) - partialDb (x[(size_t) k], fs, hzOf (57), 0.3)) < 3.0 ? 0 : 1;
            }
            check (silent && wrong == 0, fmt ("%s: keys C0 to G0 make no sound and choose what the knob does (%d of 8 differ)", name, wrong));

            check (levelDb (x[1], fs, 0.5, 0.7) < levelDb (normal, fs, 0.5, 0.7) - 12.0, fmt ("%s, short: half a second in, under a held key, it is %.0f dB weaker than a long note", name, levelDb (normal, fs, 0.5, 0.7) - levelDb (x[1], fs, 0.5, 0.7)));

            int strokes = 0;
            {
                std::vector<double> level;
                for (double t = 0.3; t < 1.9; t += 0.01)
                    level.push_back (bow ? levelDb (x[2], fs, t, t + 0.02) : levelDb (x[2], fs, t, t + 0.01));
                for (size_t i = 3; i + 3 < level.size(); ++i)
                {
                    const auto from = level.begin() + (long) i - 3;
                    strokes += *std::min_element (from, from + 7) == level[i] && *std::max_element (from, from + 7) > level[i] + 1.0 ? 1 : 0;
                }
            }
            check (strokes >= 12 && strokes <= 26, fmt ("%s, tremolo: %d strokes in 1.6 s (12 to 26)", name, strokes));
            check (levelDb (x[2], fs, 1.3, 1.9) > levelDb (x[2], fs, 0.4, 1.0) - 4.0, fmt ("%s, tremolo goes on as long as the key (%.1f dB a second later)", name, levelDb (x[2], fs, 1.3, 1.9) - levelDb (x[2], fs, 0.4, 1.0)));

            if (bow)
                check (levelDb (x[3], fs, 0.9, 1.1) < levelDb (x[3], fs, 0.03, 0.15) - 15.0, fmt ("%s, plucked: it dies away under a held key (%.0f dB in a second)", name, levelDb (x[3], fs, 0.03, 0.15) - levelDb (x[3], fs, 0.9, 1.1)));
            if (bow)
                check (bright (x[4], 0.5, 1.5) < bright (normal, 0.5, 1.5) - 6.0, fmt ("%s, muted: the upper partials are %.0f dB weaker against the lower", name, bright (normal, 0.5, 1.5) - bright (x[4], 0.5, 1.5)));
            else
                check (levelDb (x[4], fs, 0.5, 0.7) < levelDb (normal, fs, 0.5, 0.7) - 15.0, fmt ("%s, muted: half a second in it is %.0f dB weaker", name, levelDb (normal, fs, 0.5, 0.7) - levelDb (x[4], fs, 0.5, 0.7)));
            check (bright (x[5], 0.1, 0.5) < bright (normal, 0.1, 0.5) - 10.0, fmt ("%s, harmonic: a flute-like tone, the upper partials %.0f dB weaker", name, bright (normal, 0.1, 0.5) - bright (x[5], 0.1, 0.5)));
            double worst = 0.0;
            for (const int k : { 0, 3, 4, 5 })
                worst = std::max (worst, std::fabs (firstPartialCentsOff (x[(size_t) k], fs, hzOf (57), 0.15)));
            check (worst < 12.0, fmt ("%s: every way of playing sounds the key's own pitch (at most %.1f cents off as it swings)", name, worst));
            double low = 100.0, high = -100.0;
            for (const auto& y : x)
            {
                low = std::min (low, levelDb (y, fs, 0.02, 0.12));
                high = std::max (high, levelDb (y, fs, 0.02, 0.12));
            }
            check (high - low < 12.0, fmt ("%s: the first tenth of a second of them all lies within %.1f dB (limit 12)", name, high - low));
        }

        // a held note goes on as it began; only the next one is played the new way
        // Picked and fingered, bend and vibrato: what a guitarist's hands do
        for (const auto type : { StringType::nylon, StringType::steel, StringType::electric, StringType::violin })
        {
            const char* name = type == StringType::nylon ? "nylon" : type == StringType::steel ? "steel" : type == StringType::electric ? "electric" : "violin";
            const bool bow = type == StringType::violin;
            const auto way = [&] (StringPlay play) { return run (stringOf (type, play), 150, { { 0, on (69) } }); };
            const auto top = [&] (const std::vector<double>& x) { return aboveDb (std::vector<double> (x.begin(), x.begin() + (long) (0.3 * fs)), fs, 2500.0, 0.0); };
            const auto finger = way (StringPlay::plucked), pick = way (StringPlay::longNote);
            if (! bow)
                check (top (pick) > top (finger) + 6.0, fmt ("%s: picked has %.0f dB more above 2.5 kHz than fingered (6 at least)", name, top (pick) - top (finger)));

            const auto bent = way (StringPlay::bend), swung = way (StringPlay::vibrato), still = way (StringPlay::longNote);
            if (! bow)
                check (std::fabs (centsOff (bent, fs, hzOf (67), 0.01)) < 25.0, fmt ("%s, bend: it is struck a whole tone low (%.0f cents off that)", name, centsOff (bent, fs, hzOf (67), 0.01)));
            check (std::fabs (firstPartialCentsOff (bent, fs, hzOf (69), 0.35)) < 8.0, fmt ("%s, bend: a third of a second on it is at the note (%.1f cents off)", name, firstPartialCentsOff (bent, fs, hzOf (69), 0.35)));
            const auto width = [&] (const std::vector<double>& x, double from, double to)
            {
                double low = 1000.0, high = -1000.0;
                for (double t = from; t < to; t += 0.012)
                {
                    const double c = centsOff (x, fs, hzOf (69), t);
                    low = std::min (low, c);
                    high = std::max (high, c);
                }
                return high - low;
            };
            const double late = width (swung, 0.6, 1.2), early = width (swung, 0.02, 0.1), plain = width (still, 0.6, 1.2);
            check (late > 20.0 && late < 100.0 && early < 0.6 * late && plain < 0.5 * late, fmt ("%s, vibrato: it swings over %.0f cents, %.0f as it starts, and a long note over %.0f (20 to 100, growing)", name, late, early, plain));
        }

        {
            // A pull-off between two bends: the bow or the string goes on, so the next key is a hammer-on that glides, not a new stroke.
            auto p = stringOf (StringType::electric, StringPlay::bend);
            p.glideMs = 500.0f;
            const auto x = run (p, 80, { { 0, on (60) }, { 30, on (65) }, { 36, off (65) }, { 45, on (67) } });
            const auto near = [&] (int from, int to) { double most = -200.0; for (int note = from; note <= to; ++note) most = std::max (most, partialDb (x, fs, hzOf (note), 0.47, 0.06)); return most; };
            check (near (60, 62) > near (65, 67) + 10.0, fmt ("bend: after a pull-off the next key still glides from the note before (%.0f dB there, %.0f at a new stroke)", near (60, 62), near (65, 67)));
        }

        const auto keyed = stringOf (StringType::cello, StringPlay::keys);
        const auto plain = run (keyed, 100, { { 0, on (57) } }), pressed = run (keyed, 100, { { 0, on (57) }, { 40, on (kFirstPlayKey + 1) }, { 45, off (kFirstPlayKey + 1) } });
        check (plain == pressed, "a key pressed under a held note leaves that note alone, bit for bit");

        // where the keys are notes: PLAY not on Keys, or no string
        auto notes = stringOf (StringType::steel, StringPlay::longNote);
        check (levelDb (run (notes, 40, { { 0, on (kFirstPlayKey) } }), fs, 0.05, 0.3) > -80.0, "with PLAY on Long, C0 is a note");
        EngineParams synth;
        synth.string.play = StringPlay::keys;
        check (levelDb (run (synth, 40, { { 0, on (kFirstPlayKey) } }), fs, 0.05, 0.3) > -80.0, "with TYPE Off, C0 is a note");
        EngineParams plainSynth;
        check (run (synth, 60, { { 0, on (60) }, { 30, off (60) } }) == run (plainSynth, 60, { { 0, on (60) }, { 30, off (60) } }), "with TYPE Off, PLAY changes nothing, bit for bit");

        // no note hangs when PLAY is changed between a key's way down and its way up
        {
            Engine e;
            e.prepare (fs);
            std::array<float, (size_t) kBlock> l {}, r {};
            const auto step = [&] (const EngineParams& p, std::vector<MidiEvent> events) { e.process (l.data(), r.data(), kBlock, events.data(), (int) events.size(), p); };
            step (notes, { on (kFirstPlayKey) });
            const auto keys = stringOf (StringType::steel, StringPlay::keys);
            step (keys, { off (kFirstPlayKey) });
            step (keys, { on (kFirstPlayKey + 2) });
            step (notes, { off (kFirstPlayKey + 2) });
            for (int b = 0; b < 200; ++b)
                step (notes, {});
            check (e.activeVoices.load() == 0, "a low key let go after PLAY was changed leaves no note hanging");
        }

        // two channels: the note-off of a real note on one is not the low key's on another
        {
            Engine e;
            e.prepare (fs);
            std::array<float, (size_t) kBlock> l {}, r {};
            auto poly = notes, keys = stringOf (StringType::steel, StringPlay::keys);
            poly.voiceMode = keys.voiceMode = VoiceMode::poly;
            const auto step = [&] (const EngineParams& p, std::vector<MidiEvent> events) { e.process (l.data(), r.data(), kBlock, events.data(), (int) events.size(), p); };
            step (poly, { { Type::noteOn, 0, 2, kFirstPlayKey, 0.8f } });
            step (keys, { { Type::noteOn, 0, 1, kFirstPlayKey, 0.8f } });
            step (keys, { { Type::noteOff, 0, 2, kFirstPlayKey, 0.0f } });
            step (keys, { { Type::noteOff, 0, 1, kFirstPlayKey, 0.0f } });
            for (int b = 0; b < 200; ++b)
                step (keys, {});
            check (e.activeVoices.load() == 0, "a low key on one channel does not swallow the note-off of another");
        }

        // MONO, short or plucked: letting the upper key go does not strike the lower one again
        for (const auto play : { StringPlay::shortNote, StringPlay::plucked })
        {
            const auto x = run (stringOf (StringType::violin, play), 260, { { 0, on (60) }, { 150, on (67) }, { 200, off (67) } });
            check (levelDb (x, fs, 2.0, 2.2) < levelDb (x, fs, 1.5, 1.6) - 20.0, fmt ("%s in MONO: no new stroke when the upper key is let go (%.0f dB under the last)", play == StringPlay::plucked ? "plucked" : "short", levelDb (x, fs, 1.5, 1.6) - levelDb (x, fs, 2.0, 2.2)));
        }

        // every instrument, over its range: no way of playing is far louder or weaker than a long note, none clicks where it stops, muted has a pitch
        double loud = -100.0, weak = 100.0, click = 0.0, away = 0.0;
        for (const auto& in : kInstruments)
            for (int note = in.low; note <= in.high; note += 5)
            {
                std::array<std::vector<double>, (size_t) kNumPlays> x;
                for (int k = 0; k < kNumPlays; ++k)
                {
                    StringVoice v;
                    v.prepare (fs);
                    v.trigger (0.8, false, (StringPlay) k);
                    StringParams p;
                    p.type = in.type;
                    x[(size_t) k].resize ((size_t) (0.6 * fs));
                    for (auto& y : x[(size_t) k]) y = v.next (hzOf (note), p, true);
                }
                const auto top = [&] (const std::vector<double>& y)
                {
                    double most = -200.0;
                    for (double t = 0.0; t < 0.45; t += 0.05) most = std::max (most, levelDb (y, fs, t, t + 0.1));
                    return most;
                };
                for (int k = 1; k < kNumPlays; ++k)
                {
                    const double d = top (x[(size_t) k]) - top (x[0]);
                    loud = std::max (loud, d);
                    weak = std::min (weak, d);
                }
                const auto sharpest = [&] (const std::vector<double>& y, double from, double to)
                {
                    double most = 0.0;
                    for (size_t i = (size_t) (from * fs) + 2; i < (size_t) (to * fs); ++i) most = std::max (most, std::fabs (y[i] - 2.0 * y[i - 1] + y[i - 2]));
                    return most;
                };
                if (! in.bowed)
                    click = std::max (click, sharpest (x[1], 0.135, 0.25) / sharpest (x[1], 0.05, 0.135));
                if (! in.bowed && note >= 60)
                    away = std::max (away, levelDb (x[4], fs, 0.0, 0.03) - levelDb (x[4], fs, 0.03, 0.06));
            }
        check (loud < 6.0 && weak > -14.0, fmt ("every instrument, every way: %.1f to %+.1f dB against a long note (-14 to 6: no two strokes are as loud)", weak, loud));
        check (click < 1.5, fmt ("short on a plucked string stops without a click: %.2f times as sharp as the note before (limit 1.5)", click));
        check (away < 24.0, fmt ("muted on a high note still has a pitch: 30 ms on it has lost at most %.0f dB (limit 24)", away));

        // far above its range a muted bow must not blow up
        double over = -100.0;
        for (const auto type : { StringType::violin, StringType::viola, StringType::cello, StringType::doubleBass })
            for (int note = 60; note <= 127; note += 7)
            {
                const auto y = run (stringOf (type, StringPlay::muted), 40, { { 0, on (note) } }), z = run (stringOf (type, StringPlay::longNote), 40, { { 0, on (note) } });
                over = std::max (over, levelDb (y, fs, 0.1, 0.4) - levelDb (z, fs, 0.1, 0.4));
            }
        check (over < 6.0, fmt ("muted up to note 127: at most %+.1f dB against a long note (limit 6)", over));

        // TYPE switched Off under two held keys in MONO: the synth goes back to the lower one, whatever PLAY is
        {
            Engine e;
            e.prepare (fs);
            std::array<float, (size_t) kBlock> l {}, r {};
            std::vector<double> x;
            const auto step = [&] (const EngineParams& p, std::vector<MidiEvent> events) { e.process (l.data(), r.data(), kBlock, events.data(), (int) events.size(), p); x.insert (x.end(), l.begin(), l.end()); };
            const auto played = stringOf (StringType::violin, StringPlay::shortNote);
            auto bare = played;
            bare.string.type = StringType::off;
            step (played, { on (60) });
            step (played, { on (72) });
            step (bare, { off (72) });
            for (int b = 0; b < 40; ++b)
                step (bare, {});
            check (partialDb (x, fs, hzOf (60), 0.1) > partialDb (x, fs, hzOf (72), 0.1), "TYPE switched Off under held keys: MONO still returns to the lower key");
        }

        // changing the way of playing under a slur does not click
        double worst = 0.0;
        for (int k = 1; k < kNumPlays; ++k)
        {
            const auto x = run (keyed, 60, { { 0, on (50) }, { 28, on (kFirstPlayKey + k) }, { 30, on (57) } });
            double before = 0.0, at = 0.0;
            for (size_t i = 20 * kBlock; i < 30 * kBlock; ++i) before = std::max (before, std::fabs (x[i] - 2.0 * x[i - 1] + x[i - 2]));
            for (size_t i = 30 * kBlock; i < 30 * kBlock + 48; ++i) at = std::max (at, std::fabs (x[i] - 2.0 * x[i - 1] + x[i - 2]));
            worst = std::max (worst, at / before);
        }
        check (worst < 2.5, fmt ("a slur into another way of playing is no click: %.1f times as sharp as the note before (limit 2.5)", worst));
    }
}
} // namespace stringtests
