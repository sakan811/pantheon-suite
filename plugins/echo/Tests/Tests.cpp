// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The delay's engine, measured: when each echo comes and how loud it is, what the loop does to it, and that it neither runs away nor clicks. No JUCE.

#include "Check.h"
#include "DSP/Engine.h"
#include <limits>
#include <random>
#include <vector>

using namespace echo;
using test::check;
using test::fmt;

namespace
{
constexpr double kFs = 48000.0, kBpm = 120.0;
struct Sound { std::vector<float> l, r; };

Sound silence (double seconds) { const auto n = (size_t) (seconds * kFs); return { std::vector<float> (n), std::vector<float> (n) }; }
Sound click (double seconds, float l = 1.0f, float r = 1.0f) { auto s = silence (seconds); s.l[0] = l; s.r[0] = r; return s; }
Sound sine (double seconds, double hz, double a)
{
    auto s = silence (seconds);
    for (size_t i = 0; i < s.l.size(); ++i) s.l[i] = s.r[i] = (float) (a * std::sin (6.283185307179586 * hz * (double) i / kFs));
    return s;
}
Sound run (Sound s, const EngineParams& p, double bpm = kBpm, int block = 512)
{
    Engine e;
    e.prepare (kFs);
    for (size_t at = 0; at < s.l.size(); at += (size_t) block)
        e.process (s.l.data() + at, s.r.data() + at, (int) std::min (s.l.size() - at, (size_t) block), p, bpm);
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
EngineParams clean() // the loop as a wire: only the time and the feedback
{
    EngineParams p;
    p.lowCutHz = 20.0f;
    p.highCutHz = 20000.0f;
    p.mix = 1.0f;
    return p;
}
size_t at (double ms) { return (size_t) std::llround (ms * 0.001 * kFs); }
}

int main()
{
    std::printf ("Echo DSP tests\n[1] The repeats: where they fall and how loud they are\n");
    {
        auto p = clean();
        p.timeMs = 250.0f;
        p.feedback = 0.5f;
        const auto y = run (click (2.0), p);
        bool exact = true, onlyThere = true;
        for (int n = 1; n <= 7; ++n)
        {
            const auto e = repeatAt (p, kBpm, n);
            exact = exact && std::abs (y.l[at (e.msLeft)] - e.left) < 1e-6 && std::abs (y.r[at (e.msRight)] - e.right) < 1e-6;
        }
        for (size_t i = 0; i < y.l.size(); ++i) onlyThere = onlyThere && (i % at (250.0) == 0 || y.l[i] == 0.0f);
        check (exact && onlyThere && y.l[0] == 0.0f, fmt ("250 ms, 50 %%: echoes at 250, 500, 750 ms are %.4f, %.4f, %.4f, and nothing is in between", y.l[at (250)], y.l[at (500)], y.l[at (750)]));

        p.offsetMs = 20.0f;
        const auto o = run (click (1.0), p);
        check (std::abs (o.l[at (250)] - 1.0f) < 1e-6 && std::abs (o.r[at (270)] - 1.0f) < 1e-6 && std::abs (o.r[at (540)] - 0.5f) < 1e-6, "OFFSET +20 ms: the right side repeats every 270 ms while the left keeps 250");
        p.mode = Mode::mono;
        const auto m = run (click (1.0, 1.0f, 0.0f), p);
        check (std::abs (m.l[at (250)] - 0.5f) < 1e-6 && m.l == m.r, "MONO: a click on the left comes back in the middle, both sides the same, whatever OFFSET says");
    }
    std::printf ("[2] Ping-pong\n");
    {
        auto p = clean();
        p.mode = Mode::pingPong;
        p.timeMs = 200.0f;
        p.feedback = 0.6f;
        const auto y = run (click (2.0), p);
        bool ok = true;
        for (int n = 1; n <= 8; ++n)
        {
            const auto e = repeatAt (p, kBpm, n);
            ok = ok && std::abs (y.l[at (e.msLeft)] - e.left) < 1e-6 && std::abs (y.r[at (e.msLeft)] - e.right) < 1e-6;
        }
        check (ok, fmt ("the echoes take turns: left %.2f at 200, right %.2f at 400, left %.2f at 600 ms, silent on the other side", y.l[at (200)], y.r[at (400)], y.l[at (600)]));
    }
    std::printf ("[3] SYNC\n");
    {
        auto p = clean();
        p.sync = true;
        p.feedback = 0.0f;
        p.division = kDefaultDivision;
        const auto y = run (click (1.0), p, 100.0);
        check (std::abs (y.l[at (450.0)] - 1.0f) < 1e-6, "a dotted eighth at 100 BPM is 450 ms");
        p.division = kNumDivisions - 1;
        check (std::abs (repeatMs (p, 40.0) - 3000.0) < 1e-9 && std::abs (repeatMs (p, 60.0) - 4000.0) < 1e-9, "a whole note at 60 BPM fits (4 s); at 40 BPM (6 s) it is halved to 3 s");
        check (std::abs (repeatMs (p, 0.0) - repeatMs (p, kDefaultBpm)) < 1e-9 && std::abs (repeatMs (p, std::nan ("")) - repeatMs (p, kDefaultBpm)) < 1e-9, "a host with no tempo is taken as 120 BPM");
    }
    std::printf ("[4] The loop: filters, drive, and 100 %% feedback\n");
    {
        // the first echo of a tone through the filters, against the filter's own response
        auto p = clean();
        p.timeMs = 100.0f;
        p.feedback = 0.0f;
        p.highCutHz = 2000.0f;
        const double at8k = db (rms (run (sine (1.0, 8000.0, 0.1), p).l, 0.5, 1.0) / rms (sine (1.0, 8000.0, 0.1).l, 0.5, 1.0));
        p.highCutHz = 20000.0f;
        p.lowCutHz = 400.0f;
        const double at100 = db (rms (run (sine (1.0, 100.0, 0.1), p).l, 0.5, 1.0) / rms (sine (1.0, 100.0, 0.1).l, 0.5, 1.0));
        check (at8k < -23.0 && at8k > -27.0 && std::abs (at100 + 24.1) < 0.5, fmt ("one trip: HIGH CUT 2 kHz takes %.1f dB off 8 kHz, LOW CUT 400 Hz takes %.1f dB off 100 Hz", -at8k, -at100));

        double worst = 0.0;
        for (const double drive : { 0.0, 0.5, 1.0 })
            for (const double cut : { 20000.0, 3000.0 })
            {
                auto q = clean();
                q.timeMs = 37.0f;
                q.feedback = 1.0f;
                q.drive = (float) drive;
                q.highCutHz = (float) cut;
                q.modDepth = 1.0f;
                q.modRateHz = 3.0f;
                auto s = silence (30.0);
                std::mt19937 gen (3);
                std::uniform_real_distribution<float> white (-0.5f, 0.5f);
                for (size_t i = 0; i < at (37.0); ++i) { s.l[i] = white (gen); s.r[i] = white (gen); }
                const auto y = run (std::move (s), q);
                for (const float x : y.l) worst = std::max (worst, (double) std::abs (x));
            }
        check (worst <= 1.0, fmt ("100 %% feedback for 30 s, with modulation, filters and drive: the loudest sample is %.2f (the noise burst was 0.50)", worst));

        {
            // a cut switched off while a sound plays, and on again in silence
            Engine e;
            e.prepare (kFs);
            auto p2 = clean();
            p2.timeMs = 20.0f;
            p2.feedback = 0.0f;
            float after = 0.0f;
            for (int b = 0; b < 200; ++b)
            {
                const bool on = b < 50 || b >= 150;
                p2.lowCutHz = on ? 120.0f : 20.0f;
                p2.highCutHz = on ? 3000.0f : 20000.0f;
                std::vector<float> l (512), r (512);
                if (b < 53) for (int i = 0; i < 512; ++i) l[(size_t) i] = r[(size_t) i] = (float) (0.5 * std::sin (6.283185307179586 * 100.0 * (b * 512 + i) / kFs));
                e.process (l.data(), r.data(), 512, p2, kBpm);
                if (b >= 150) for (const float x : l) after = std::max (after, std::abs (x));
            }
            check (after < 1e-4f, fmt ("a cut switched on again in silence plays nothing it heard before (%.6f)", after));
        }

        auto q = clean();
        q.timeMs = 100.0f;
        q.feedback = 0.0f;
        q.drive = 1.0f;
        const double quiet = db (rms (run (sine (1.0, 1000.0, 0.001), q).l, 0.5, 1.0) / (0.001 / std::sqrt (2.0))), loud = db (rms (run (sine (1.0, 1000.0, 0.5), q).l, 0.5, 1.0) / (0.5 / std::sqrt (2.0)));
        check (std::abs (quiet) < 0.01 && loud < -4.0, fmt ("DRIVE 100 %%: a -60 dBFS echo is untouched (%.3f dB), a -6 dBFS one comes back %.1f dB softer and saturated", quiet, -loud));
    }
    std::printf ("[5] MIX, WIDTH and DUCK\n");
    {
        auto p = clean();
        p.timeMs = 100.0f;
        p.feedback = 0.0f;
        p.mix = 0.0f;
        const auto in = sine (0.5, 440.0, 0.4);
        const auto dry = run (in, p);
        check (dry.l == in.l && dry.r == in.r, "MIX 0 %: bit for bit the input");
        p.mix = 0.5f;
        const auto half = run (click (0.5), p);
        check (half.l[0] == 1.0f && std::abs (half.l[at (100)] - 1.0f) < 1e-6, "MIX 50 %: the dry sound and the first echo are both whole");
        p.mix = 0.25f;
        const auto quarter = run (click (0.5), p);
        check (quarter.l[0] == 1.0f && std::abs (quarter.l[at (100)] - 0.5f) < 1e-6, "MIX 25 %: the dry sound is whole, the echo at half (-6 dB)");
        p.mix = 1.0f;
        check (run (click (0.5), p).l[0] == 0.0f, "MIX 100 %: no dry sound, the setting for a send");

        p.width = 0.0f;
        const auto narrow = run (click (0.5, 1.0f, 0.0f), p);
        p.width = 2.0f;
        const auto wide = run (click (0.5, 1.0f, 0.0f), p);
        check (narrow.l == narrow.r && std::abs (wide.l[at (100)] - 1.5f) < 1e-6 && std::abs (wide.r[at (100)] + 0.5f) < 1e-6, "WIDTH 0 % is mono; 200 % doubles the side of the echo");

        // half a second of a loud tone, then silence: the echo is held down under the tone and comes up after it
        p = clean();
        p.timeMs = 100.0f;
        p.feedback = 0.9f;
        p.duckDb = 12.0f;
        auto s = silence (3.0);
        const auto tone = sine (0.8, 500.0, 0.3);
        std::copy (tone.l.begin(), tone.l.end(), s.l.begin());
        std::copy (tone.r.begin(), tone.r.end(), s.r.begin());
        auto q = p;
        q.duckDb = 0.0f;
        const auto ducked = run (s, p), open = run (s, q);
        const double during = db (rms (ducked.l, 0.6, 0.8) / rms (open.l, 0.6, 0.8)), after = db (rms (ducked.l, 2.2, 2.4) / rms (open.l, 2.2, 2.4));
        check (std::abs (during + 12.0) < 0.2 && after > -0.3, fmt ("DUCK 12 dB: the echoes are %.1f dB down while the sound plays, %.2f dB down 1.4 s after it stops", -during, -after));
    }
    std::printf ("[6] Turning TIME does not click\n");
    {
        Engine e;
        e.prepare (kFs);
        auto p = clean();
        p.timeMs = 300.0f;
        p.feedback = 0.0f;
        auto s = sine (2.0, 200.0, 0.5);
        double step = 0.0, normal = 0.0;
        for (size_t a = 0; a < s.l.size(); a += 256)
        {
            p.timeMs = a > at (1000.0) ? 217.0f : 300.0f;
            e.process (s.l.data() + a, s.r.data() + a, (int) std::min<size_t> (256, s.l.size() - a), p, kBpm);
        }
        for (size_t i = at (500); i < s.l.size(); ++i) (i < at (900) ? normal : step) = std::max (i < at (900) ? normal : step, (double) std::abs (s.l[i] - s.l[i - 1]));
        check (step < normal * 1.1, fmt ("300 to 217 ms under a 200 Hz tone: the largest step between samples is %.4f, %.4f without a change", step, normal));
    }
    std::printf ("[7] Blocks and broken input\n");
    {
        EngineParams p;
        p.modDepth = 0.7f;
        p.drive = 0.4f;
        p.duckDb = 6.0f;
        p.mode = Mode::pingPong;
        auto s = silence (1.0);
        std::mt19937 gen (5);
        std::uniform_real_distribution<float> white (-0.5f, 0.5f);
        for (size_t i = 0; i < s.l.size(); ++i) { s.l[i] = white (gen); s.r[i] = white (gen); }
        const auto whole = run (s, p, kBpm, 4096);
        bool same = true;
        for (const int b : { 1, 7, 64, 333, 512 }) { const auto y = run (s, p, kBpm, b); same = same && y.l == whole.l && y.r == whole.r; }
        check (same, "the same samples come out in blocks of 1, 7, 64, 333, 512 and 4096");
        s.l[100] = std::numeric_limits<float>::quiet_NaN();
        s.r[200] = std::numeric_limits<float>::infinity();
        bool finite = true;
        for (const float x : run (s, p).l) finite = finite && std::isfinite (x);
        check (finite, "NaN and infinity in the input are silence, and do not stay in the loop");
        p.feedback = 0.0f;
        p.timeMs = 500.0f;
        p.mode = Mode::stereo;
        check (std::abs (tailSeconds (p, kBpm) - 0.5) < 1e-6, "the tail told to the host: one TIME without feedback");
        p.feedback = 0.5f;
        check (std::abs (tailSeconds (p, kBpm) - 0.5 * (1.0 + 9.9658)) < 0.001, fmt ("and %.2f s at 50 %%, when the echoes are 60 dB down", tailSeconds (p, kBpm)));
    }
    return test::finish ("EchoTests");
}
