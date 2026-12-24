// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The reverb's engine, measured as a room is: the decay time per band against the knobs, how loud and how dense the tail is, how far apart its two sides
// are, and that it neither runs away nor clicks. No JUCE.

#include "Check.h"
#include "DSP/Engine.h"
#include <chrono>
#include <limits>
#include <random>
#include <string>
#include <vector>

using namespace aether;
using test::check;
using test::fmt;

namespace
{
constexpr double kFs = 48000.0;
struct Sound { std::vector<float> l, r; };
Sound silence (double seconds) { const auto n = (size_t) (seconds * kFs); return { std::vector<float> (n), std::vector<float> (n) }; }
Sound click (double seconds, float l = 1.0f, float r = 1.0f) { auto s = silence (seconds); s.l[0] = l; s.r[0] = r; return s; }
Sound noise (double seconds, double a, bool same = false)
{
    auto s = silence (seconds);
    std::mt19937 gen (11);
    std::normal_distribution<float> white (0.0f, (float) a);
    for (size_t i = 0; i < s.l.size(); ++i) { s.l[i] = white (gen); s.r[i] = same ? s.l[i] : white (gen); }
    return s;
}
Sound run (Sound s, const EngineParams& p, int block = 512)
{
    Engine e;
    e.prepare (kFs);
    for (size_t at = 0; at < s.l.size(); at += (size_t) block)
        e.process (s.l.data() + at, s.r.data() + at, (int) std::min (s.l.size() - at, (size_t) block), p);
    return s;
}
double db (double x) { return 20.0 * std::log10 (std::max (std::abs (x), 1e-12)); }
double rms (const std::vector<float>& v, double from, double to)
{
    double sum = 0.0;
    const auto a = (size_t) (from * kFs), b = std::min (v.size(), (size_t) (to * kFs));
    for (size_t i = a; i < b; ++i) sum += (double) v[i] * v[i];
    return std::sqrt (sum / (double) std::max<size_t> (1, b - a));
}
// Noise with the balance of music (3 dB less per octave), which is what a reverb is fed.
Sound pink (double seconds, double a)
{
    auto s = noise (seconds, a);
    for (auto* v : { &s.l, &s.r })
    {
        double b0 = 0, b1 = 0, b2 = 0;
        for (auto& x : *v)
        {
            b0 = 0.99765 * b0 + x * 0.0990460;
            b1 = 0.96300 * b1 + x * 0.2965164;
            b2 = 0.57000 * b2 + x * 1.0526913;
            x = (float) (0.3 * (b0 + b1 + b2 + x * 0.1848));
        }
    }
    return s;
}
Sound tone (double seconds, double hz)
{
    auto s = silence (seconds);
    for (size_t i = 0; i < s.l.size(); ++i) s.l[i] = s.r[i] = (float) (0.1 * std::sin (6.283185307179586 * hz * (double) i / kFs));
    return s;
}
// The decay time of a band, the way a room's is measured: the energy still to come (backwards sum), a line through -5 to -35 dB, read at -60.
double decayOf (std::vector<float> h, double hz)
{
    pdsp::Biquad a, b;
    a.setBandpass (kFs, hz, 1.0);
    b.setBandpass (kFs, hz, 1.0);
    std::vector<double> left (h.size());
    double sum = 0.0;
    for (auto& x : h) x = (float) b.process (a.process (x));
    for (size_t i = h.size(); i-- > 0;) { sum += (double) h[i] * h[i]; left[i] = sum; }
    double sx = 0, sy = 0, sxx = 0, sxy = 0, n = 0;
    for (size_t i = 0; i < h.size(); i += 32)
    {
        const double level = 10.0 * std::log10 (std::max (left[i] / sum, 1e-20));
        if (level > -5.0 || level < -35.0) continue;
        const double t = (double) i / kFs;
        sx += t; sy += level; sxx += t * t; sxy += t * level; n += 1.0;
    }
    return -60.0 * (n * sxx - sx * sx) / (n * sxy - sx * sy);
}
EngineParams tailOnly()
{
    EngineParams p;
    p.mix = 1.0f;
    p.early = 0.0f;
    p.preDelayMs = 0.0f;
    p.lowCutHz = 20.0f;
    p.highCutHz = 20000.0f;
    p.highRatio = 1.0f;
    return p;
}
const char* const kNames[] { "room", "chamber", "hall", "plate" };
}

int main()
{
    std::printf ("Aether DSP tests\n[1] DECAY is the time to -60 dB\n");
    {
        double worst = 0.0;
        std::string lines;
        for (int t = 0; t < kNumTypes; ++t)
            for (const float want : { 0.5f, 2.0f, 6.0f })
            {
                auto p = tailOnly();
                p.type = (Type) t;
                p.decayS = want;
                const double got = decayOf (run (click (want * 1.3 + 0.3), p).l, 1000.0);
                worst = std::max (worst, std::abs (got / want - 1.0));
                lines += fmt (" %s %.2f/%.1f", kNames[t], got, want);
            }
        check (worst < 0.05, fmt ("measured/set in s at 1 kHz:%s (worst %.1f %% off)", lines.c_str(), worst * 100.0));
        double spread = 0.0;
        for (const float size : { 0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f }) // each type at both ends
        {
            auto p = tailOnly();
            p.type = (Type) ((int) size / 2);
            p.size = (float) ((int) size % 2);
            spread = std::max (spread, std::abs (decayOf (run (click (3.0), p).l, 1000.0) / 2.0 - 1.0));
        }
        check (spread < 0.05, fmt ("SIZE 0 and 100 %% keep the 2 s in every type (worst %.1f %% off): size is not decay", spread * 100.0));
    }
    std::printf ("[2] LOW x and HIGH x\n");
    {
        auto p = tailOnly();
        p.lowRatio = 1.5f;
        p.highRatio = 0.4f;
        const auto h = run (click (5.0), p).l;
        const double low = decayOf (h, 60.0), mid = decayOf (h, 1000.0), high = decayOf (h, 12000.0);
        check (std::abs (low / 3.0 - 1.0) < 0.1 && std::abs (mid / 2.0 - 1.0) < 0.1 && std::abs (high / 0.8 - 1.0) < 0.2, fmt ("DECAY 2 s, LOW x1.5, HIGH x0.4: %.2f s at 60 Hz (3.0), %.2f s at 1 kHz (2.0), %.2f s at 12 kHz (0.8, reached at the very top)", low, mid, high));
        auto q = tailOnly();
        q.mod = 0.0f;
        const double still = decayOf (run (click (3.0), q).l, 10000.0);
        q.mod = 1.0f;
        const double moving = decayOf (run (click (3.0), q).l, 10000.0);
        check (std::abs (still / 2.0 - 1.0) < 0.05 && moving > 0.8, fmt ("MOD costs treble (the lines are read between samples): 2 s at 10 kHz is %.2f s at MOD 0 and %.2f s at MOD 100 %%", still, moving));
    }
    std::printf ("[3] The wet sound is as loud as the dry one, whatever the settings\n");
    {
        double least = 100.0, most = -100.0;
        for (int t = 0; t < kNumTypes; ++t)
            for (const float decay : { 0.4f, 2.0f, 8.0f })
            {
                auto p = tailOnly();
                p.type = (Type) t;
                p.decayS = decay;
                const auto in = pink (decay * 1.5 + 6.0, 0.1);
                const auto y = run (in, p);
                const double g = db (rms (y.l, decay * 1.5, 1e9) / rms (in.l, decay * 1.5, 1e9));
                least = std::min (least, g);
                most = std::max (most, g);
            }
        check (least > -1.5 && most < 1.5, fmt ("steady noise with the balance of music through every TYPE at 0.4, 2 and 8 s: %+.1f to %+.1f dB against the input", least, most));
    }
    std::printf ("[4] The tail is dense and its sides are apart\n");
    {
        // Echo density (Abel and Huang): the part of the samples outside one standard deviation in a 20 ms window, 1 for noise.
        std::string lines;
        bool dense = true, apart = true;
        for (int t = 0; t < kNumTypes; ++t)
        {
            auto p = tailOnly();
            p.type = (Type) t;
            const auto y = run (click (1.5), p);
            double when = -1.0;
            const size_t win = 960;
            for (size_t a = 0; a + win < y.l.size() && when < 0.0; a += 240)
            {
                double s2 = 0.0;
                for (size_t i = a; i < a + win; ++i) s2 += (double) y.l[i] * y.l[i];
                const double sd = std::sqrt (s2 / (double) win);
                int out = 0;
                for (size_t i = a; i < a + win; ++i) out += std::abs (y.l[i]) > sd;
                if (sd > 1e-9 && (double) out / (double) win / 0.3173 > 0.9) when = 1000.0 * (double) (a + win / 2) / kFs;
            }
            double lr = 0.0, ll = 0.0, rr = 0.0;
            for (size_t i = (size_t) (0.1 * kFs); i < y.l.size(); ++i) { lr += (double) y.l[i] * y.r[i]; ll += (double) y.l[i] * y.l[i]; rr += (double) y.r[i] * y.r[i]; }
            const double corr = lr / std::sqrt (ll * rr);
            dense = dense && when > 0.0 && when < 150.0;
            apart = apart && std::abs (corr) < 0.2;
            lines += fmt (" %s %.0f ms, %+.2f;", kNames[t], when, corr);
        }
        check (dense && apart, fmt ("a click in the middle: as dense as noise after, and the correlation of the two sides:%s", lines.c_str()));
        auto p = tailOnly();
        p.width = 0.0f;
        const auto m = run (click (0.5), p);
        check (m.l == m.r, "WIDTH 0 %: the reverb is mono");
    }
    std::printf ("[5] It never runs away\n");
    {
        auto p = tailOnly();
        p.decayS = 20.0f;
        p.lowRatio = 2.0f;
        p.mod = 1.0f;
        auto s = noise (1.0, 0.2);
        s.l.resize ((size_t) (30.0 * kFs));
        s.r.resize (s.l.size());
        const auto y = run (std::move (s), p);
        const double early = rms (y.l, 1.0, 3.0), late = rms (y.l, 25.0, 30.0);
        check (late < early * 0.5 && std::isfinite (late), fmt ("the longest decay with full modulation: %.1f dB down after 25 s of silence", db (early / late)));
    }
    {
        // DECAY thrown from its shortest to its longest while bass sounds: the loop's gains move, and none of them may pass 1 on the way
        const auto loudest = [] (float lowRatio)
        {
            Engine e;
            e.prepare (kFs);
            auto p = tailOnly();
            p.size = 1.0f;
            p.lowRatio = lowRatio;
            p.decayS = 0.1f;
            float peak = 0.0f;
            for (int b = 0; b < 200; ++b)
            {
                if (b == 100) p.decayS = 20.0f;
                std::vector<float> l (512), r (512);
                for (int i = 0; i < 512; ++i) l[(size_t) i] = r[(size_t) i] = (float) (0.25 * std::sin (6.283185307179586 * 100.0 * (b * 512 + i) / kFs));
                e.process (l.data(), r.data(), 512, p);
                if (b > 0) for (const float x : l) peak = std::max (peak, std::abs (x));
            }
            return (double) peak;
        };
        const double even = loudest (1.0f), bassy = loudest (2.0f);
        check (bassy < 0.5 && bassy < even * 2.0, fmt ("DECAY 0.1 to 20 s in one step under a bass note at 0.25: the reverb peaks at %.2f with LOW x 2, %.2f with x 1", bassy, even));
    }
    {
        // a cut switched off while a sound plays, and on again in silence
        Engine e;
        e.prepare (kFs);
        auto p = tailOnly();
        p.decayS = 0.1f;
        float after = 0.0f;
        for (int b = 0; b < 300; ++b)
        {
            const bool on = b < 50 || b >= 250;
            p.lowCutHz = on ? 120.0f : 20.0f;
            p.highCutHz = on ? 3000.0f : 20000.0f;
            std::vector<float> l (512), r (512);
            if (b < 53) for (int i = 0; i < 512; ++i) l[(size_t) i] = r[(size_t) i] = (float) (0.5 * std::sin (6.283185307179586 * 100.0 * (b * 512 + i) / kFs));
            e.process (l.data(), r.data(), 512, p);
            if (b >= 250) for (const float x : l) after = std::max (after, std::abs (x));
        }
        check (after < 1e-4f, fmt ("a cut switched on again in silence plays nothing it heard before (%.6f)", after));
    }
    std::printf ("[6] Early reflections, pre-delay and the cuts\n");
    {
        EngineParams p = tailOnly();
        p.preDelayMs = 50.0f;
        p.early = 1.0f;
        const auto y = run (click (0.5), p);
        size_t first = 0;
        while (first < y.l.size() && std::abs (y.l[first]) < 1e-4f) ++first;
        const double ms = 1000.0 * (double) first / kFs, want = 50.0 + kTapAt[0][0] * kTypes[(size_t) p.type].earlyMs;
        check (std::abs (ms - want) < 0.1, fmt ("PRE-DELAY 50 ms: the first reflection of the hall comes at %.1f ms (%.1f)", ms, want));
        p.type = Type::plate;
        const auto plate = run (click (0.5), p);
        p.early = 0.0f;
        check (plate.l == run (click (0.5), p).l, "a plate has no early reflections: EARLY does nothing there");
        auto q = tailOnly();
        q.lowCutHz = 300.0f;
        q.highCutHz = 5000.0f;
        q.mod = 0.0f; // nothing moves, so the cuts are all that differs between the two
        auto o = q;
        o.lowCutHz = 20.0f;
        o.highCutHz = 20000.0f;
        const auto cutAt = [&] (double hz) { const auto in6 = tone (6.0, hz); return db (rms (run (in6, q).l, 4.0, 6.0) / rms (run (in6, o).l, 4.0, 6.0)); };
        const double low = cutAt (75.0), high = cutAt (15000.0), mid = cutAt (1200.0);
        check (low < -23.0 && high < -20.0 && std::abs (mid) < 0.5, fmt ("LOW CUT 300 Hz, HIGH CUT 5 kHz: %.1f dB at 75 Hz, %.1f dB at 15 kHz, %.1f dB at 1.2 kHz", low, high, mid));
    }
    std::printf ("[7] MIX and DUCK\n");
    {
        EngineParams p;
        p.mix = 0.0f;
        const auto in = noise (0.5, 0.1);
        const auto y = run (in, p);
        check (y.l == in.l && y.r == in.r, "MIX 0 %: bit for bit the input");
        p.mix = 0.5f;
        check (run (click (0.2), p).l[0] == 1.0f, "MIX 50 %: the dry sound is still whole");
        p.mix = 1.0f;
        check (run (click (0.2), p).l[0] == 0.0f, "MIX 100 %: no dry sound, the setting for a send");
        p = tailOnly();
        p.decayS = 4.0f;
        auto s = noise (1.0, 0.2);
        s.l.resize ((size_t) (4.0 * kFs));
        s.r.resize (s.l.size());
        const auto open = run (s, p);
        p.duckDb = 9.0f;
        const auto duck = run (s, p);
        const double during = db (rms (duck.l, 0.5, 1.0) / rms (open.l, 0.5, 1.0)), after = db (rms (duck.l, 2.5, 3.0) / rms (open.l, 2.5, 3.0));
        check (std::abs (during + 9.0) < 0.2 && after > -0.3, fmt ("DUCK 9 dB: %.1f dB down while the sound plays, %.2f dB down 1.5 s after it", -during, -after));
    }
    std::printf ("[8] Turning SIZE does not click; blocks; broken input; speed\n");
    {
        Engine e;
        e.prepare (kFs);
        auto p = tailOnly();
        p.mod = 0.0f;
        auto s = silence (3.0);
        for (size_t i = 0; i < s.l.size(); ++i) s.l[i] = s.r[i] = (float) (0.3 * std::sin (6.283185307179586 * 200.0 * (double) i / kFs));
        for (size_t a = 0; a < s.l.size(); a += 256)
        {
            if (a > (size_t) (1.5 * kFs)) { p.size = 0.9f; p.type = Type::room; p.preDelayMs = 60.0f; }
            e.process (s.l.data() + a, s.r.data() + a, (int) std::min<size_t> (256, s.l.size() - a), p);
        }
        double before = 0.0, change = 0.0;
        for (size_t i = (size_t) kFs; i < s.l.size(); ++i) { auto& m = i < (size_t) (1.5 * kFs) ? before : change; m = std::max (m, (double) std::abs (s.l[i] - 2.0f * s.l[i - 1] + s.l[i - 2])); }
        check (change < 0.01, fmt ("SIZE, TYPE and PRE-DELAY moved under a tone: the sharpest corner is %.5f, %.5f at rest (a click would be over 0.1)", change, before));

        EngineParams q;
        q.duckDb = 6.0f;
        auto in = noise (0.6, 0.2);
        const auto whole = run (in, q, 4096);
        double most = 0.0;
        for (const int b : { 1, 7, 64, 333, 512 }) { const auto y = run (in, q, b); for (size_t i = 0; i < y.l.size(); ++i) most = std::max (most, (double) std::abs (y.l[i] - whole.l[i])); }
        check (most < 1e-6, fmt ("blocks of 1, 7, 64, 333, 512 and 4096 give the same sound (largest difference %.1e)", most));
        in.l[100] = std::numeric_limits<float>::quiet_NaN();
        in.r[200] = std::numeric_limits<float>::infinity();
        bool finite = true;
        for (const float x : run (in, q).l) finite = finite && std::isfinite (x);
        check (finite, "NaN and infinity in the input are silence, and do not stay in the tail");
        const auto t0 = std::chrono::steady_clock::now();
        run (noise (10.0, 0.1), EngineParams());
        const double took = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        check (took < 5.0, fmt ("10 s of sound take %.2f s on this machine", took));
    }
    return test::finish ("AetherTests");
}
