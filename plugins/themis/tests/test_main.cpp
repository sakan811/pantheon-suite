// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Self-contained tests for the Themis DSP core (no framework dependency).
#include <themis/Audition.h>
#include <themis/DeliveryTargets.h>
#include <themis/Compressor.h>
#include <themis/Engine.h>
#include <themis/Biquad.h>
#include <themis/ClipMeter.h>
#include <themis/EqFit.h>
#include <themis/EqMove.h>
#include <themis/EventLog.h>
#include <themis/FrameHistory.h>
#include <themis/Fundamental.h>
#include <themis/HistoryChecks.h>
#include <themis/Limiter.h>
#include <themis/Listen.h>
#include <themis/BandCrestMeter.h>
#include <themis/LowCrestMeter.h>
#include <themis/Loudness.h>
#include <themis/LoudnessMonitor.h>
#include <themis/MasterAdvisor.h>
#include <themis/Harshness.h>
#include <themis/PhaseCancellation.h>
#include <themis/Resonance.h>
#include <themis/StereoScope.h>
#include <themis/StereoTools.h>
#include <themis/TargetCurve.h>
#include <themis/TonalAnalyzer.h>
#include <themis/Translation.h>

#include "../plugin/Source/UsageNotes.h"
#include "../plugin/Source/PlanCopy.h"

#include <ctime>
#include <functional>
#include <cstdio>
#include <random>

using namespace themis;

static int g_failures = 0, g_checks = 0;

#define CHECK(cond)                                                                       \
    do                                                                                    \
    {                                                                                     \
        ++g_checks;                                                                       \
        if (!(cond))                                                                      \
        {                                                                                 \
            ++g_failures;                                                                 \
            std::printf ("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                \
        }                                                                                 \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                                              \
    do                                                                                                     \
    {                                                                                                      \
        ++g_checks;                                                                                        \
        const double va = (a), vb = (b), vt = (tol);                                                       \
        if (!(std::abs (va - vb) <= vt))                                                                   \
        {                                                                                                  \
            ++g_failures;                                                                                  \
            std::printf ("  FAIL %s:%d  %s = %.5f, expected %.5f +/- %.5f\n", __FILE__, __LINE__, #a, va, vb, vt); \
        }                                                                                                  \
    } while (0)

#define TEST(name)                          \
    static void name();                     \
    struct Reg_##name                       \
    {                                       \
        Reg_##name() { tests().push_back ({ #name, name }); } \
    } reg_##name;                           \
    static void name()

struct TestCase { const char* name; void (*fn)(); };
static std::vector<TestCase>& tests() { static std::vector<TestCase> t; return t; }

// ---- helpers ---------------------------------------------------------------------------------
static std::vector<float> sine (double fs, double hz, double ampDb, double seconds, double phase = 0.0)
{
    std::vector<float> v (static_cast<size_t> (fs * seconds));
    const double a = std::pow (10.0, ampDb / 20.0);
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = static_cast<float> (a * std::sin (2.0 * kPi * hz * static_cast<double> (i) / fs + phase));
    return v;
}

static double rmsDb (const std::vector<float>& v, size_t from, size_t to)
{
    double s = 0;
    for (size_t i = from; i < to; ++i)
        s += static_cast<double> (v[i]) * v[i];
    return 10.0 * std::log10 (s / static_cast<double> (to - from) + 1e-20);
}

static std::vector<float> whiteNoise (size_t n, unsigned seed, float amp = 0.25f)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> d (-1.0f, 1.0f);
    std::vector<float> v (n);
    for (auto& x : v)
        x = d (rng) * amp;
    return v;
}

// Paul Kellet's refined pink filter (+/-0.05 dB from 10 Hz to Nyquist).
static std::vector<float> pinkNoise (size_t n, unsigned seed, float amp = 0.25f)
{
    auto w = whiteNoise (n, seed, 1.0f);
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    for (auto& x : w)
    {
        const double white = x;
        b0 = 0.99886 * b0 + white * 0.0555179;
        b1 = 0.99332 * b1 + white * 0.0750759;
        b2 = 0.96900 * b2 + white * 0.1538520;
        b3 = 0.86650 * b3 + white * 0.3104856;
        b4 = 0.55000 * b4 + white * 0.5329522;
        b5 = -0.7616 * b5 - white * 0.0168980;
        const double pink = b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362;
        b6 = white * 0.115926;
        x = static_cast<float> (pink * 0.11 * amp);
    }
    return w;
}

// Brute-force 8x oversampled true peak using a long windowed sinc (independent of pdsp::TruePeakReader).
static float referenceTruePeak (const std::vector<float>& x)
{
    constexpr int up = 8, halfLen = 32;
    float peak = 0;
    for (size_t i = static_cast<size_t> (halfLen); i + static_cast<size_t> (halfLen) < x.size(); ++i)
        for (int p = 0; p < up; ++p)
        {
            double acc = 0;
            const double frac = static_cast<double> (p) / up;
            for (int k = -halfLen + 1; k <= halfLen; ++k)
            {
                // signal value at time i + frac, interpolated from neighbours x[i + k]
                const double t = frac - k;
                const double sinc = std::abs (t) < 1e-9 ? 1.0 : std::sin (kPi * t) / (kPi * t);
                const double win = 0.5 + 0.5 * std::cos (kPi * t / (halfLen + 1));
                acc += x[static_cast<size_t> (static_cast<long> (i) + k)] * sinc * win;
            }
            peak = std::max (peak, static_cast<float> (std::abs (acc)));
        }
    return peak;
}

// ---- tests -----------------------------------------------------------------------------------
TEST (biquad_responses)
{
    const double fs = 48000;
    CHECK_NEAR (BiquadCoeffs::peak (fs, 1000, 6.0, 1.0).magnitudeDb (fs, 1000), 6.0, 0.01);
    CHECK_NEAR (BiquadCoeffs::peak (fs, 1000, -4.0, 2.0).magnitudeDb (fs, 20), 0.0, 0.05);
    CHECK_NEAR (BiquadCoeffs::lowShelf (fs, 200, 5.0, 0.707).magnitudeDb (fs, 20), 5.0, 0.15);
    CHECK_NEAR (BiquadCoeffs::highShelf (fs, 8000, -3.0, 0.707).magnitudeDb (fs, 20000), -3.0, 0.3);
    CHECK_NEAR (BiquadCoeffs::highPass (fs, 100, 0.7071).magnitudeDb (fs, 100), -3.01, 0.05);

    // Measured steady-state gain through the actual filter matches the analytic response.
    Biquad f;
    f.setCoeffs (BiquadCoeffs::peak (fs, 1000, 6.0, 1.0));
    auto s = sine (fs, 1000, -20, 1.0);
    for (auto& x : s)
        x = f.process (x);
    CHECK_NEAR (rmsDb (s, 24000, 48000) - rmsDb (sine (fs, 1000, -20, 1.0), 24000, 48000), 6.0, 0.05);
}

TEST (k_weighting_matches_itu_table_at_48k)
{
    const auto kw = makeKWeighting (48000.0);
    CHECK_NEAR (kw.first.b0, 1.53512485958697, 1e-6);
    CHECK_NEAR (kw.first.b1, -2.69169618940638, 1e-6);
    CHECK_NEAR (kw.first.b2, 1.19839281085285, 1e-6);
    CHECK_NEAR (kw.first.a1, -1.69065929318241, 1e-6);
    CHECK_NEAR (kw.first.a2, 0.73248077421585, 1e-6);
    CHECK_NEAR (kw.second.a1, -1.99004745483398, 1e-6);
    CHECK_NEAR (kw.second.a2, 0.99007225036621, 1e-6);
}

TEST (loudness_of_reference_sine)
{
    // BS.1770: a stereo 997 Hz sine at -20 dBFS peak in both channels reads -20.0 LUFS.
    for (double fs : { 44100.0, 48000.0, 96000.0 })
    {
        LoudnessMeter lm;
        lm.prepare (fs);
        auto s = sine (fs, 997, -20, 10.0);
        lm.process (s.data(), s.data(), static_cast<int> (s.size()));
        CHECK_NEAR (lm.momentary(), -20.0, 0.1);
        CHECK_NEAR (lm.shortTerm(), -20.0, 0.1);
        CHECK_NEAR (lm.integrated(), -20.0, 0.1);
    }
}

TEST (loudness_gating_ignores_quiet_passages)
{
    const double fs = 48000;
    LoudnessMeter lm;
    lm.prepare (fs);
    auto loud = sine (fs, 997, -20, 6.0);
    auto quiet = sine (fs, 997, -60, 6.0); // > -70 abs gate, but 40 LU under: removed by relative gate
    lm.process (loud.data(), loud.data(), static_cast<int> (loud.size()));
    lm.process (quiet.data(), quiet.data(), static_cast<int> (quiet.size()));
    CHECK_NEAR (lm.integrated(), -20.0, 0.15);
    CHECK_NEAR (lm.momentary(), -60.0, 0.2);
}

TEST (loudness_range_follows_ebu_tech_3342)
{
    // Tech 3342's first two test signals: 20 s of a stereo sine at -20 dBFS then 20 s at -30 (LRA 10 +/- 1 LU), and at
    // -20 then -15 (5 +/- 1 LU). A steady tone has no range, and a passage far under the rest is gated out.
    const double fs = 48000;
    const auto lra = [&] (std::initializer_list<std::pair<double, double>> parts) {
        LoudnessMeter lm;
        lm.prepare (fs);
        for (const auto& [db, secs] : parts)
        {
            auto x = sine (fs, 1000, db, secs);
            lm.process (x.data(), x.data(), static_cast<int> (x.size()));
        }
        return lm.loudnessRange();
    };
    CHECK_NEAR (lra ({ { -20.0, 20.0 }, { -30.0, 20.0 } }), 10.0, 1.0);
    CHECK_NEAR (lra ({ { -20.0, 20.0 }, { -15.0, 20.0 } }), 5.0, 1.0);
    CHECK_NEAR (lra ({ { -20.0, 30.0 } }), 0.0, 0.2);
    CHECK_NEAR (lra ({ { -20.0, 30.0 }, { -50.0, 30.0 } }), 0.0, 0.5); // 30 LU under the mean: under the -20 LU gate

    LoudnessMonitor m;
    m.prepare (fs);
    auto x = sine (fs, 1000, -20.0, 5.0);
    m.process (x.data(), x.data(), static_cast<int> (x.size()));
    CHECK (m.momentary() > -20.0f && m.momentary() < -16.0f); // a stereo sine at -20 dBFS reads about -17.7 LUFS
    m.requestReset();
    CHECK (m.momentary() <= LoudnessMeter::kSilence && m.loudnessRange() == 0.0f);

    // The history's short-term value: the floor until a full 3 s window, a level after it, and the floor again after a reset.
    LoudnessMonitor h;
    h.prepare (fs);
    auto y = sine (fs, 1000, -20.0, 5.0);
    h.process (y.data(), y.data(), static_cast<int> (static_cast<double> (fs) * 2.0));
    CHECK (h.shortTermForHistory() == kHistoryFloorDb); // 2 s: a partial window plots nothing
    h.process (y.data() + static_cast<size_t> (fs * 2.0), y.data() + static_cast<size_t> (fs * 2.0), static_cast<int> (static_cast<double> (fs) * 2.0));
    CHECK (h.shortTermForHistory() > -20.0f && h.shortTermForHistory() < -14.0f); // 4 s: about -17.7 LUFS for this sine
    h.requestReset();
    CHECK (h.shortTermForHistory() == kHistoryFloorDb);
}

// ---- listening aids: streaming preview and reference player --------------------------------------------------------
TEST (listen_gains_follow_the_measurements)
{
    CHECK_NEAR (listen::previewGainDb (-9.0f, -14.0f), -5.0, 1e-6);   // louder than the target: turned down
    CHECK_NEAR (listen::previewGainDb (-18.0f, -14.0f), 0.0, 1e-6);   // quieter: left alone
    CHECK_NEAR (listen::previewGainDb (LoudnessMeter::kSilence, -14.0f), 0.0, 1e-6);

    ReferenceClip clip;
    clip.integratedLufs = -10.0f;
    clip.samplePeakDb = -0.5f;
    auto g = listen::referenceGainDb (clip, -14.0f);
    CHECK_NEAR (g.db, -4.0, 1e-6);
    CHECK (!g.capped);
    clip.integratedLufs = -16.0f;  // 2 dB quieter than the master, 0.5 dB of peak room: raised 0.5 dB and flagged
    g = listen::referenceGainDb (clip, -14.0f);
    CHECK_NEAR (g.db, 0.5, 1e-6);
    CHECK (g.capped);
}

TEST (reference_clip_measures_its_loudness)
{
    const double fs = 48000;
    ReferenceClip clip;
    clip.left = sine (fs, 997, -20, 6.0);
    clip.right = clip.left;
    clip.measure (fs);
    CHECK_NEAR (clip.integratedLufs, -20.0, 0.15); // the same reading as loudness_gating_ignores_quiet_passages
    CHECK_NEAR (clip.samplePeakDb, -20.0, 0.05);
}

TEST (listen_stage_is_bit_exact_when_idle_and_switches_cleanly)
{
    const double fs = 48000;
    ListenStage stage;
    stage.prepare (fs);
    auto l = sine (fs, 440, -6, 0.1), r = sine (fs, 660, -6, 0.1);
    auto l2 = l, r2 = r;
    stage.process (l2.data(), r2.data(), static_cast<int> (l2.size()), 0);
    CHECK (l2 == l && r2 == r);
    CHECK (stage.idle());

    // Preview: -6 dB once the 10 ms ramp is done.
    stage.setMasterGainDb (-6.0f);
    l2 = l; r2 = r;
    stage.process (l2.data(), r2.data(), static_cast<int> (l2.size()), 0);
    const size_t late = l.size() - 1;
    CHECK_NEAR (l2[late], l[late] * std::pow (10.0f, -6.0f / 20.0f), 1e-6);

    // The reference replaces the master at its own position on the host's timeline (modulo its length).
    ReferenceClip clip;
    clip.left.assign (1000, 0.25f);
    clip.right.assign (1000, -0.25f);
    for (size_t i = 0; i < clip.left.size(); ++i)
        clip.left[i] = static_cast<float> (i) / 1000.0f;
    stage.setClip (&clip);
    stage.setReferenceOn (true);
    stage.setReferenceGainDb (0.0f);
    std::vector<float> a (4800, 1.0f), b (4800, 1.0f);
    stage.process (a.data(), b.data(), 4800, 2000); // ramps in over 480 samples
    CHECK (stage.retiredClipSafe());
    a.assign (4800, 1.0f); b.assign (4800, 1.0f);
    stage.process (a.data(), b.data(), 4800, 2000 + 4800);
    CHECK_NEAR (a[10], clip.left[(2000 + 4800 + 10) % 1000], 1e-6);
    CHECK_NEAR (b[10], -0.25, 1e-6);

    // Back to the master with no preview: the ramps land on unity and the stage is bit-exact again.
    stage.setReferenceOn (false);
    stage.setMasterGainDb (0.0f);
    std::vector<float> x (4800, 0.3f), y (4800, 0.3f);
    stage.process (x.data(), y.data(), 4800, -1);
    float maxStep = 0.0f;
    for (size_t i = 1; i < x.size(); ++i)
        maxStep = std::max (maxStep, std::abs (y[i] - y[i - 1])); // right: the reference is a constant -0.25, the master 0.3
    CHECK (maxStep < 0.01f); // no click: the fade moves at most 1/480 of full scale per sample
    l2 = l; r2 = r;
    stage.process (l2.data(), r2.data(), static_cast<int> (l2.size()), -1);
    CHECK (l2 == l && r2 == r);
}

TEST (true_peak_finds_intersample_peaks)
{
    // fs/4 sine at 45 degrees: every sample is +/-0.7071 but the waveform peaks at 1.0.
    auto s = sine (48000, 12000, 0.0, 0.1, kPi / 4.0);
    float samplePeak = 0, tp = 0;
    pdsp::TruePeakReader d;
    for (float x : s)
    {
        samplePeak = std::max (samplePeak, std::abs (x));
        tp = std::max (tp, static_cast<float> (d.push (x)));
    }
    CHECK_NEAR (samplePeak, 0.7071, 0.001);
    CHECK_NEAR (tp, 1.0, 0.03);
}

TEST (true_peak_reader_reads_pure_tones_within_0_15_db)
{
    // A pure tone's true peak is its amplitude. The reader samples the waveform on an 8x grid, so the worst phase
    // of a tone can read low by up to half a grid step of the tone (measured: 0.11 dB, at 0.4 fs). Sweep the phase
    // and the frequency from a quarter of the sample rate up to 0.49 fs, where a 4x reader reads 0.69 dB low.
    double worst = 0.0;
    for (double f : { 0.25, 0.333, 0.40, 0.45, 0.49 })
        for (int ph = 0; ph < 16; ++ph)
        {
            const double phase = kPi * ph / 8.0;
            pdsp::TruePeakReader d;
            double tp = 0;
            for (int i = 0; i < 1200; ++i)
            {
                const double x = std::sin (2.0 * kPi * f * i + phase);
                const double v = d.push (x);
                if (i >= 256) // the reader starts from silence: its first samples are a start-up transient, not the tone
                    tp = std::max (tp, v);
            }
            worst = std::max (worst, -20.0 * std::log10 (tp));
        }
    std::printf ("  true-peak reader, worst low reading over 80 tone phases: %.3f dB\n", worst);
    CHECK (worst < 0.15);
}

TEST (limiter_respects_ceiling_and_is_transparent_below_it)
{
    const double fs = 48000;
    const size_t n = 96000;

    // Hot programme: noise band-limited to 16 kHz (like real music) plus a tone, ~10 dB over the ceiling.
    auto bandLimit = [] (std::vector<float> x, double fc) {
        const int L = 255;
        std::vector<double> h (L);
        for (int k = 0; k < L; ++k)
        {
            const double t = k - (L - 1) / 2.0, f = fc / 24000.0;
            const double s = std::abs (t) < 1e-9 ? f : std::sin (kPi * f * t) / (kPi * t);
            h[static_cast<size_t> (k)] = s * (0.42 - 0.5 * std::cos (2 * kPi * k / (L - 1)) + 0.08 * std::cos (4 * kPi * k / (L - 1)));
        }
        std::vector<float> y (x.size(), 0.0f);
        for (size_t i = L; i < x.size(); ++i)
        {
            double a = 0;
            for (int k = 0; k < L; ++k)
                a += h[static_cast<size_t> (k)] * x[i - static_cast<size_t> (k)];
            y[i] = static_cast<float> (a);
        }
        return y;
    };
    auto tone = sine (fs, 3100, -2.0, 2.0);
    auto nl = bandLimit (whiteNoise (n, 7, 1.0f), 16000), nr = bandLimit (whiteNoise (n, 8, 1.0f), 16000);
    std::vector<float> l (n), r (n);
    for (size_t i = 0; i < n; ++i)
    {
        l[i] = nl[i] * 4.0f + tone[i];
        r[i] = nr[i] * 4.0f + tone[i];
    }
    Limiter lim;
    lim.prepare (fs);
    LimiterParams p;
    p.ceilingDb = -1.0f;
    p.releaseMs = 80.0f;
    lim.process (l.data(), r.data(), static_cast<int> (n), p, true);

    float sp = 0;
    for (size_t i = 0; i < n; ++i)
        sp = std::max ({ sp, std::abs (l[i]), std::abs (r[i]) });
    CHECK (sp <= dbToLin (-1.0f) * 1.001f);
    const float tpDb = linToDb (std::max (referenceTruePeak (l), referenceTruePeak (r)));
    std::printf ("  band-limited program: sample peak %.2f dB, true peak %.2f dB (ceiling -1.0)\n", linToDb (sp), tpDb);
    CHECK (tpDb <= -1.0f + 0.1f);
    CHECK (lim.gainReductionDb() < -3.0f);

    // Worst case: full-band white noise. The true-peak reader under-reads near Nyquist; stay within 1.5 dB.
    {
        auto wl = whiteNoise (n, 17, 1.0f), wr = whiteNoise (n, 18, 1.0f);
        for (size_t i = 0; i < n; ++i)
        {
            wl[i] *= 3.0f;
            wr[i] *= 3.0f;
        }
        Limiter lw;
        lw.prepare (fs);
        lw.process (wl.data(), wr.data(), static_cast<int> (n), p, true);
        const float wtp = linToDb (std::max (referenceTruePeak (wl), referenceTruePeak (wr)));
        std::printf ("  full-band noise: true peak %.2f dB (ceiling -1.0)\n", wtp);
        CHECK (wtp <= -1.0f + 1.5f);
    }

    // Below the ceiling the limiter is a pure delay.
    auto quiet = sine (fs, 440, -12, 1.0);
    std::vector<float> ql = quiet, qr = quiet;
    Limiter lim2;
    lim2.prepare (fs);
    lim2.process (ql.data(), qr.data(), static_cast<int> (quiet.size()), p, true);
    const int D = lim2.latencySamples();
    double maxErr = 0;
    for (size_t i = static_cast<size_t> (D); i < quiet.size(); ++i)
        maxErr = std::max (maxErr, static_cast<double> (std::abs (ql[i] - quiet[i - static_cast<size_t> (D)])));
    CHECK (maxErr < 1e-6);
}

TEST (compressor_static_curve)
{
    const double fs = 48000;
    Compressor c;
    c.prepare (fs);
    CompParams p;
    p.thresholdDb = -20;
    p.ratio = 4;
    p.attackMs = 1;
    p.releaseMs = 50;
    p.sidechainHpHz = 20;
    auto s = sine (fs, 1000, -10, 2.0);
    auto copy = s;
    c.process (s.data(), copy.data(), static_cast<int> (s.size()), p);
    // 10 dB over threshold at 4:1 => 7.5 dB reduction
    CHECK_NEAR (rmsDb (s, 72000, 96000) - rmsDb (sine (fs, 1000, -10, 2.0), 72000, 96000), -7.5, 0.4);
    CHECK_NEAR (c.gainReductionDb(), -7.5, 0.6);

    // Dry/wet mix = 0 is transparent
    p.mix = 0.0f;
    auto t = sine (fs, 1000, -10, 0.5), t2 = t;
    c.process (t.data(), t2.data(), static_cast<int> (t.size()), p);
    CHECK_NEAR (rmsDb (t, 0, t.size()), rmsDb (sine (fs, 1000, -10, 0.5), 0, t.size()), 0.001);
}

TEST (eq_mid_side_targeting)
{
    const double fs = 48000;
    auto run = [&] (EqTarget target, bool monoInput) {
        MasteringEq eq;
        eq.prepare (fs);
        std::array<EqBandParams, MasteringEq::kNumBands> b {};
        for (auto& x : b)
            x.enabled = false;
        b[3].enabled = true;
        b[3].freq = 1000;
        b[3].gainDb = 6;
        b[3].q = 1;
        b[3].target = target;
        eq.setBands (b);
        eq.reset();
        auto tone = sine (fs, 1000, -20, 1.0);
        std::vector<float> l = tone, r;
        if (monoInput)
            r = tone;
        else
        {
            r = tone;
            for (auto& x : r)
                x = -x; // pure side
        }
        eq.process (l.data(), r.data(), static_cast<int> (l.size()));
        return rmsDb (l, 24000, 48000) - rmsDb (tone, 24000, 48000);
    };
    CHECK_NEAR (run (EqTarget::Stereo, true), 6.0, 0.1);
    CHECK_NEAR (run (EqTarget::Mid, true), 6.0, 0.1);   // mono content is all mid
    CHECK_NEAR (run (EqTarget::Side, true), 0.0, 0.01); // ...and untouched by a side band
    CHECK_NEAR (run (EqTarget::Side, false), 6.0, 0.1);
    CHECK_NEAR (run (EqTarget::Mid, false), 0.0, 0.01);
}

TEST (stereo_tools)
{
    const double fs = 48000;
    StereoTools st;
    st.prepare (fs);
    auto tone = sine (fs, 5000, -12, 0.5);
    std::vector<float> l = tone, r = tone;
    for (auto& x : r)
        x *= -0.5f;
    auto l0 = l, r0 = r;

    st.process (l.data(), r.data(), static_cast<int> (l.size()), 100.0f, 0.0f);
    CHECK (l == l0 && r == r0); // unity width, no mono-below: untouched

    st.process (l.data(), r.data(), static_cast<int> (l.size()), 0.0f, 0.0f);
    double diff = 0;
    for (size_t i = 0; i < l.size(); ++i)
        diff = std::max (diff, static_cast<double> (std::abs (l[i] - r[i])));
    CHECK (diff < 1e-6); // width 0 => mono

    // Mono-below: a 50 Hz side signal is crushed, a 5 kHz one passes.
    for (double hz : { 50.0, 5000.0 })
    {
        StereoTools s2;
        s2.prepare (fs);
        auto t = sine (fs, hz, -12, 1.0);
        std::vector<float> a = t, b = t;
        for (auto& x : b)
            x = -x;
        s2.process (a.data(), b.data(), static_cast<int> (a.size()), 100.0f, 150.0f);
        const double outDb = rmsDb (a, 24000, 48000), inDb = rmsDb (t, 24000, 48000);
        if (hz < 100)
            CHECK (outDb - inDb < -20.0);
        else
            CHECK_NEAR (outDb - inDb, 0.0, 0.2);
    }
}

TEST (tonal_analyzer_pink_is_flat_white_tilts_3db_per_octave)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    BandArray out {};
    auto at = [] (const BandArray& a, double hz) { return a[static_cast<size_t> (std::lround (BandGrid::indexForHz (hz)))]; };

    {
        auto pink = pinkNoise (n, 3);
        CHECK (TonalAnalyzer::analyseOffline (pink.data(), pink.data(), n, fs, out));
        for (double hz : { 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 12000.0 })
            CHECK_NEAR (at (out, hz), 0.0, 1.2);
    }
    {
        auto white = whiteNoise (n, 5);
        CHECK (TonalAnalyzer::analyseOffline (white.data(), white.data(), n, fs, out));
        CHECK_NEAR (at (out, 8000) - at (out, 1000), 9.0, 1.0);   // +3 dB/oct in constant-Q energy
        CHECK_NEAR (at (out, 1000) - at (out, 125), 9.0, 1.0);
    }
    {
        auto tone = sine (fs, 1000, -20, 10.0);
        auto bg = whiteNoise (tone.size(), 1, 0.001f);
        for (size_t i = 0; i < tone.size(); ++i)
            tone[i] += bg[i];
        CHECK (TonalAnalyzer::analyseOffline (tone.data(), tone.data(), n / 2, fs, out));
        int peak = 0;
        for (int i = 1; i < BandGrid::kNum; ++i)
            if (out[static_cast<size_t> (i)] > out[static_cast<size_t> (peak)])
                peak = i;
        CHECK (std::abs (BandGrid::centreHz (peak) - 1000.0) < 1000.0 * 0.12);
    }
}

static BandArray analyse (const std::vector<float>& x, double fs)
{
    BandArray out {};
    CHECK (TonalAnalyzer::analyseOffline (x.data(), x.data(), x.size(), fs, out));
    return out;
}

static std::vector<float> scaledToRmsDb (std::vector<float> x, double targetDb)
{
    const float g = static_cast<float> (std::pow (10.0, (targetDb - rmsDb (x, 0, x.size())) / 20.0));
    for (auto& v : x)
        v *= g;
    return x;
}

TEST (tonal_analyzer_is_independent_of_level)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    // Coloured material (white noise: +3 dB/oct on this grid) so the check is not satisfied by a flat curve.
    const auto white = whiteNoise (n, 17);
    const auto ref = analyse (white, fs);
    for (double db : { -6.0, -30.0, -60.0, -80.0 })
    {
        const auto got = analyse (scaledToRmsDb (white, db), fs);
        for (int i = 0; i <= BandGrid::indexForHz (16000.0); ++i)
            CHECK_NEAR (got[static_cast<size_t> (i)], ref[static_cast<size_t> (i)], 0.01);
    }
}

TEST (tonal_analyzer_weights_loud_and_quiet_passages_equally)
{
    const double fs = 48000;
    const size_t half = static_cast<size_t> (fs * 12);
    const auto loud = scaledToRmsDb (pinkNoise (half, 3), -18.0);
    const auto white = whiteNoise (half, 5);

    // pink then white, the white part 20 dB or 10 dB below the pink: the result is the same either way
    auto programme = [&] (double whiteDb) {
        auto x = loud;
        const auto w = scaledToRmsDb (white, whiteDb);
        x.insert (x.end(), w.begin(), w.end());
        return analyse (x, fs);
    };
    const auto a = programme (-38.0), b = programme (-28.0);
    for (int i = 4; i <= BandGrid::indexForHz (16000.0); ++i)
        CHECK_NEAR (a[static_cast<size_t> (i)], b[static_cast<size_t> (i)], 0.3);

    // and the quiet half really does count: halfway between the pink (flat) and white (+9 dB over 1k..8k) shapes
    auto at = [] (const BandArray& x, double hz) { return x[static_cast<size_t> (std::lround (BandGrid::indexForHz (hz)))]; };
    CHECK_NEAR (at (a, 8000) - at (a, 1000), 4.5, 1.5);
}

TEST (tonal_analyzer_gates_far_quieter_frames_relative_to_the_programme)
{
    const double fs = 48000;
    const size_t half = static_cast<size_t> (fs * 12);
    auto x = scaledToRmsDb (pinkNoise (half, 3), -20.0);
    const auto hiss = scaledToRmsDb (whiteNoise (half, 5), -75.0); // 55 dB below the programme, still above digital silence
    x.insert (x.end(), hiss.begin(), hiss.end());
    const auto got = analyse (x, fs);
    auto at = [&] (double hz) { return got[static_cast<size_t> (std::lround (BandGrid::indexForHz (hz)))]; };
    CHECK_NEAR (at (8000) - at (1000), 0.0, 1.0); // would be ~4.5 dB if the hiss counted

    // the same programme 40 dB lower is gated identically (a fixed dBFS gate would let the hiss in)
    auto y = scaledToRmsDb (pinkNoise (half, 3), -60.0);
    const auto hiss2 = scaledToRmsDb (whiteNoise (half, 5), -115.0);
    y.insert (y.end(), hiss2.begin(), hiss2.end());
    const auto got2 = analyse (y, fs);
    for (int i = 0; i <= BandGrid::indexForHz (16000.0); ++i)
        CHECK_NEAR (got2[static_cast<size_t> (i)], got[static_cast<size_t> (i)], 0.05);
}

TEST (tonal_analyzer_low_bands_are_accurate)
{
    // Pink noise is flat on this grid; the lowest bands span only a few FFT bins, so this catches bin-count jitter.
    const double fs = 48000;
    const auto out = analyse (pinkNoise (static_cast<size_t> (fs * 60), 31), fs);
    for (int i = 0; i <= BandGrid::indexForHz (250.0); ++i)
        CHECK_NEAR (out[static_cast<size_t> (i)], 0.0, 1.0);
}

TEST (stereo_scope_correlation_and_samples)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 3);
    const auto a = whiteNoise (n, 1), b = whiteNoise (n, 2);
    auto feed = [&] (StereoScope& s, const std::vector<float>& l, const std::vector<float>& r) {
        for (size_t pos = 0; pos < n; pos += 480)
            s.push (l.data() + pos, r.data() + pos, static_cast<int>(std::min<size_t> (480, n - pos)));
    };
    std::vector<float> neg (n);
    for (size_t i = 0; i < n; ++i)
        neg[i] = -a[i];

    StereoScope s;
    s.prepare (fs);
    CHECK (!s.hasData());
    feed (s, a, a);
    CHECK (s.hasData());
    CHECK_NEAR (s.correlation(), 1.0, 5e-3);
    feed (s, a, neg);
    CHECK_NEAR (s.correlation(), -1.0, 5e-3);
    feed (s, a, b);
    CHECK_NEAR (s.correlation(), 0.0, 0.15);

    // silence keeps the last value instead of dividing by zero
    const std::vector<float> zero (n, 0.0f);
    const float before = s.correlation();
    feed (s, zero, zero);
    CHECK_NEAR (s.correlation(), before, 1e-3);

    s.requestReset();
    float l1[4] = { 1, 2, 3, 4 }, r1[4] = { -1, -2, -3, -4 };
    s.push (l1, r1, 4);
    CHECK (!s.hasData() || s.correlation() < -0.9f); // reset applied, only the new block counts

    // newest samples, oldest first, and only as many as exist since prepare
    StereoScope t;
    t.prepare (fs);
    float lo[8] = {}, ro[8] = {};
    CHECK (t.copyRecent (lo, ro, 8) == 0);
    t.push (l1, r1, 4);
    CHECK (t.copyRecent (lo, ro, 8) == 4);
    CHECK (lo[0] == 1.0f && lo[3] == 4.0f && ro[3] == -4.0f);
    CHECK (t.copyRecent (lo, ro, 2) == 2);
    CHECK (lo[0] == 3.0f && lo[1] == 4.0f);

    float x = 0, y = 0;
    StereoScope::toXY (1.0f, 1.0f, x, y); // mono: vertical
    CHECK_NEAR (x, 0.0, 1e-6);
    CHECK (y > 1.4f);
    StereoScope::toXY (1.0f, 0.0f, x, y); // left only: up-left
    CHECK (x < 0.0f && y > 0.0f);
    StereoScope::toXY (0.0f, 1.0f, x, y);
    CHECK (x > 0.0f && y > 0.0f);
}

TEST (tonal_analyzer_cost_per_frame)
{
    TonalAnalyzer a;
    a.prepare (48000);
    auto noise = whiteNoise (48000 * 3, 11);
    // The processor time of the quickest of five runs: what else the machine is doing makes a run slower, never quicker.
    double ms = 1.0e9;
    for (int run = 0; run < 5; ++run)
    {
        const auto t0 = std::clock();
        for (size_t pos = 0; pos < noise.size(); pos += 128)
            a.process (noise.data() + pos, noise.data() + pos, 128);
        ms = std::min (ms, 1000.0 * static_cast<double> (std::clock() - t0) / CLOCKS_PER_SEC);
    }
    std::printf ("  (3 s of audio analysed in %.1f ms; ~%.2f ms per 4096-sample frame)\n", ms, ms / (3.0 * 48000 / 4096));
    CHECK (ms < 3000.0 * 0.05); // < 5% realtime
}

// The shared transform (pdsp::Fft) has two forms, and scales neither: Apollo, Hephaestus and the stretcher use the double and the complex one.
TEST (fft_complex_form_agrees_and_inverts_unscaled)
{
    std::mt19937 rng (22);
    std::uniform_real_distribution<double> d (-1.0, 1.0);
    for (int n : { 1, 2, 8, 1024 })
    {
        const size_t size = static_cast<size_t> (n);
        std::vector<std::complex<double>> x (size);
        std::vector<double> re (size), im (size);
        for (size_t i = 0; i < size; ++i)
        {
            x[i] = { d (rng), d (rng) };
            re[i] = x[i].real();
            im[i] = x[i].imag();
        }
        const auto original = x;
        const pdsp::Fft<double> fft (n);
        fft.transform (re.data(), im.data());
        fft.transform (x.data(), false);
        double apart = 0.0, back = 0.0;
        for (size_t i = 0; i < size; ++i)
            apart = std::max (apart, std::abs (x[i] - std::complex<double> (re[i], im[i])));
        fft.transform (x.data(), true);
        for (size_t i = 0; i < size; ++i)
            back = std::max (back, std::abs (x[i] / static_cast<double> (n) - original[i]));
        CHECK (apart < 1.0e-10);
        CHECK (back < 1.0e-12);
    }
}

TEST (hann_window_is_periodic_and_sums_to_a_constant)
{
    const int n = 64, hop = n / 4;
    const auto w = pdsp::hannWindow<double> (n);
    CHECK (w[0] == 0.0 && std::fabs (w[static_cast<size_t> (n / 2)] - 1.0) < 1.0e-12);
    for (int i = 0; i < hop; ++i)
    {
        double sum = 0.0;
        for (int k = 0; k < 4; ++k)
            sum += w[static_cast<size_t> (i + k * hop)];
        CHECK (std::fabs (sum - 2.0) < 1.0e-12); // the symmetric window does not
    }
}

TEST (fft_real_and_complex_match_naive_dft)
{
    std::mt19937 rng (21);
    std::uniform_real_distribution<float> d (-1.0f, 1.0f);
    for (int n : { 8, 64, 1024 })
    {
        std::vector<float> x (static_cast<size_t> (n)), im (static_cast<size_t> (n));
        for (auto& v : x)
            v = d (rng);
        for (auto& v : im)
            v = d (rng);

        // complex transform
        std::vector<float> cr = x, ci = im;
        FFT (n).transform (cr.data(), ci.data());
        // real transform
        std::vector<float> rr (static_cast<size_t> (n / 2 + 1)), ri (rr.size()), pw (rr.size());
        RealFFT rf (n);
        rf.forward (x.data(), rr.data(), ri.data());
        rf.powerSpectrum (x.data(), pw.data(), 2.0f);

        double worstC = 0.0, worstR = 0.0, worstP = 0.0;
        for (int k = 0; k <= n / 2; ++k)
        {
            double xr = 0, xi = 0, yr = 0, yi = 0;
            for (int t = 0; t < n; ++t)
            {
                const double a = -2.0 * kPi * k * t / n, c = std::cos (a), sn = std::sin (a);
                xr += x[static_cast<size_t> (t)] * c;
                xi += x[static_cast<size_t> (t)] * sn;
                yr += x[static_cast<size_t> (t)] * c - im[static_cast<size_t> (t)] * sn;
                yi += x[static_cast<size_t> (t)] * sn + im[static_cast<size_t> (t)] * c;
            }
            worstC = std::max (worstC, std::abs (yr - cr[static_cast<size_t> (k)]) + std::abs (yi - ci[static_cast<size_t> (k)]));
            worstR = std::max (worstR, std::abs (xr - rr[static_cast<size_t> (k)]) + std::abs (xi - ri[static_cast<size_t> (k)]));
            worstP = std::max (worstP, std::abs (2.0 * (xr * xr + xi * xi) - pw[static_cast<size_t> (k)]));
        }
        const double tol = 1.0e-5 * n;
        CHECK (worstC < tol);
        CHECK (worstR < tol);
        CHECK (worstP < tol * n);
    }
}

TEST (tonal_analyzer_threaded_api_matches_process_and_survives_backlog)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 12);
    const auto pink = pinkNoise (n, 9);
    BandArray ref {}, got {};

    TonalAnalyzer a;
    a.prepare (fs);
    a.setAveragingSeconds (0.0f);
    for (size_t pos = 0; pos < n; pos += 128)
        a.process (pink.data() + pos, pink.data() + pos, static_cast<int> (std::min<size_t> (128, n - pos)));
    CHECK (a.hasData());
    a.readNormalisedDb (ref);

    // push() in odd-sized blocks, pump() only now and then (wraps the ring several times, never overflows it)
    TonalAnalyzer b;
    b.prepare (fs);
    b.setAveragingSeconds (0.0f);
    int blocks = 0;
    for (size_t pos = 0; pos < n; pos += 1531, ++blocks)
    {
        const int c = static_cast<int> (std::min<size_t> (1531, n - pos));
        b.push (pink.data() + pos, pink.data() + pos, c);
        if (blocks % 20 == 0)
            b.pump();
    }
    b.pump();
    CHECK (b.hasData());
    b.readNormalisedDb (got);
    for (size_t i = 0; i < ref.size(); ++i)
        CHECK_NEAR (got[i], ref[i], 1.0e-3);

    // a worker that never keeps up skips frames but must still produce a sensible curve
    TonalAnalyzer c;
    c.prepare (fs);
    c.setAveragingSeconds (0.0f);
    for (size_t pos = 0; pos < n; pos += 512)
        c.push (pink.data() + pos, pink.data() + pos, static_cast<int> (std::min<size_t> (512, n - pos)));
    c.pump();
    CHECK (c.hasData());
    c.readNormalisedDb (got);
    for (double hz : { 125.0, 1000.0, 8000.0 })
        CHECK_NEAR (got[static_cast<size_t> (std::lround (BandGrid::indexForHz (hz)))], 0.0, 1.5);

    // reset discards earlier audio and is applied by pump()
    c.requestReset();
    c.pump();
    CHECK (!c.hasData());
    c.push (pink.data(), pink.data(), 8192);
    c.pump();
    CHECK (!c.hasData()); // less than one frame since the reset
}

TEST (low_crest_meter)
{
    const double fs = 48000;
    const int n = static_cast<int> (fs * 6);
    auto run = [&] (LowCrestMeter& m, const std::vector<float>& x) {
        for (int pos = 0; pos < n; pos += 512)
        {
            const int c = std::min (512, n - pos);
            m.process (x.data() + pos, x.data() + pos, c);
        }
    };

    // A steady low sine has a crest factor of sqrt(2) = 3.01 dB.
    std::vector<float> sine (static_cast<size_t> (n));
    for (int i = 0; i < n; ++i)
        sine[static_cast<size_t> (i)] = 0.5f * static_cast<float> (std::sin (2.0 * kPi * 60.0 * i / fs));
    LowCrestMeter a;
    a.prepare (fs);
    CHECK (!a.hasData());
    run (a, sine);
    CHECK (a.hasData());
    CHECK_NEAR (a.crestDb(), 3.01, 0.15);

    // Content above the band does not count: a 5 kHz sine is filtered out (gated as silence).
    std::vector<float> hi (static_cast<size_t> (n));
    for (int i = 0; i < n; ++i)
        hi[static_cast<size_t> (i)] = 0.5f * static_cast<float> (std::sin (2.0 * kPi * 5000.0 * i / fs));
    LowCrestMeter b;
    b.prepare (fs);
    run (b, hi);
    CHECK (!b.hasData());

    // Decaying 50 Hz "kicks" once per second are far more peaky than a sustained tone.
    std::vector<float> kick (static_cast<size_t> (n), 0.0f);
    for (int i = 0; i < n; ++i)
    {
        const double t = std::fmod (static_cast<double> (i) / fs, 1.0);
        kick[static_cast<size_t> (i)] = 0.8f * static_cast<float> (std::exp (-t * 18.0) * std::sin (2.0 * kPi * 50.0 * t));
    }
    LowCrestMeter c;
    c.prepare (fs);
    run (c, kick);
    CHECK (c.hasData());
    CHECK (c.crestDb() > a.crestDb() + 3.0f);

    // reset discards the measurement, immediately for readers even before more audio arrives
    c.requestReset();
    CHECK (!c.hasData());
    c.process (kick.data(), kick.data(), 64);
    CHECK (!c.hasData());

    // a burst of NaN must not poison the meter: it recovers once clean audio returns
    LowCrestMeter d;
    d.prepare (fs);
    std::vector<float> bad (4800, std::nanf (""));
    d.process (bad.data(), bad.data(), static_cast<int> (bad.size()));
    run (d, sine);
    CHECK (d.hasData());
    CHECK_NEAR (d.crestDb(), 3.01, 0.15);
}

TEST (band_crest_meter)
{
    // The per-band crest factor: LowCrestMeter's measure for each of pdsp::bands. Analysed as mid, so a mono sine is the test signal.
    const double fs = 48000;
    const int n = static_cast<int> (fs * 8);
    const auto run = [&] (BandCrestMeter& m, const std::vector<float>& x, int block) {
        for (int pos = 0; pos < n; pos += block)
            m.process (x.data() + pos, x.data() + pos, std::min (block, n - pos));
    };
    const auto tone = [&] (double hz) {
        std::vector<float> x (static_cast<size_t> (n));
        for (int i = 0; i < n; ++i)
            x[static_cast<size_t> (i)] = 0.5f * static_cast<float> (std::sin (2.0 * kPi * hz * i / fs));
        return x;
    };
    // The centre of each band of music (geometric mean of its edges).
    const auto centreOf = [] (int b) {
        const auto& band = pdsp::bands::kBands[static_cast<size_t> (b)];
        return std::sqrt (band.loHz * band.hiHz);
    };
    // (a) A sine at the centre of a band reads 3.01 dB in that band. The crossover slopes leak it into the bands near it (a
    // leaked sine is still a sine, so those read 3.01 dB too, as long as the leak is above the gate: a 1 kHz tone reads in
    // Bass at -47 dB), and a band three or more away gets nothing.
    for (int k = 0; k < pdsp::bands::kCount; ++k)
    {
        BandCrestMeter m;
        m.prepare (fs);
        run (m, tone (centreOf (k)), 512);
        const auto c = m.crestDb();
        CHECK_NEAR (c[static_cast<size_t> (k)], 3.01, 0.3);
        for (int j = 0; j < pdsp::bands::kCount; ++j)
            if (std::abs (j - k) >= 3)
                CHECK (c[static_cast<size_t> (j)] == bandcrest::kNothingDb);
    }

    // (b) A burst (one short decaying cycle of 122 Hz every 0.25 s, in the Bass band) reads a higher crest than a sine there.
    std::vector<float> burst (static_cast<size_t> (n), 0.0f);
    for (int i = 0; i < n; ++i)
    {
        const double t = std::fmod (i / fs, 0.25);
        burst[static_cast<size_t> (i)] = static_cast<float> (0.5 * std::exp (-t * 40.0) * std::sin (2.0 * kPi * 122.5 * t));
    }
    BandCrestMeter sine, bursts;
    sine.prepare (fs);
    bursts.prepare (fs);
    run (sine, tone (122.5), 512);
    run (bursts, burst, 512);
    CHECK (bursts.hasData (1) && sine.hasData (1));
    CHECK (bursts.crestDb()[1] > sine.crestDb()[1] + 3.0);

    // (c) Silence, and a reset, give the "nothing yet" value in every band.
    BandCrestMeter quiet;
    quiet.prepare (fs);
    run (quiet, std::vector<float> (static_cast<size_t> (n), 0.0f), 512);
    CHECK (!quiet.hasData());
    for (double c : quiet.crestDb())
        CHECK (c == bandcrest::kNothingDb);
    sine.requestReset();
    CHECK (!sine.hasData());
    for (double c : sine.crestDb())
        CHECK (c == bandcrest::kNothingDb);

    // (d) The block size does not change the result (the same samples in the same order).
    BandCrestMeter big, small;
    big.prepare (fs);
    small.prepare (fs);
    const auto x = burst;
    run (big, x, 4096);
    run (small, x, 37);
    for (int b = 0; b < pdsp::bands::kCount; ++b)
        CHECK_NEAR (big.crestDb()[static_cast<size_t> (b)], small.crestDb()[static_cast<size_t> (b)], 1e-9);
}

TEST (closest_built_in_is_the_one_whose_shape_the_curve_has)
{
    // Each built-in plus a level offset (either sign) is nearest to itself at distance ~0: the mean offset is removed.
    const auto& built = TargetCurve::builtIns();
    for (size_t k = 0; k < built.size(); ++k)
        for (float offset : { -7.5f, 0.0f, 4.0f })
        {
            BandArray measured {};
            for (int i = 0; i < BandGrid::kNum; ++i)
                measured[static_cast<size_t> (i)] = built[k].medianDb[static_cast<size_t> (i)] + offset;
            float distance = -1.0f;
            const size_t picked = TargetCurve::nearestBuiltIn (measured, 48000.0, &distance);
            CHECK (picked == k && distance < 1.0e-3f);
        }

    // A curve between two built-ins picks the nearer one (a tilt towards Hip-Hop, away from Acoustic).
    BandArray between {};
    for (int i = 0; i < BandGrid::kNum; ++i)
        between[static_cast<size_t> (i)] = built[2].medianDb[static_cast<size_t> (i)] * 0.9f + built[6].medianDb[static_cast<size_t> (i)] * 0.1f;
    CHECK (TargetCurve::nearestBuiltIn (between, 48000.0) == 2);

    // Ties are deterministic: the first curve in the list wins, whatever the others are.
    const auto flat = TargetCurve::fromAnchors ("Flat", { { 20, 0 }, { 20000, 0 } }, { { 20, 3 }, { 20000, 3 } });
    auto shifted = flat;
    for (auto& v : shifted.medianDb)
        v += 2.0f; // the same shape at another level: an exact tie
    BandArray flatMeasured {};
    for (auto& v : flatMeasured)
        v = 1.0f;
    const std::vector<TargetCurve> tied = { shifted, flat, flat };
    float tieDistance = -1.0f;
    CHECK (TargetCurve::nearest (flatMeasured, tied, 48000.0, &tieDistance) == 0 && tieDistance < 1.0e-3f);
    CHECK (TargetCurve::nearest (flatMeasured, { flat, shifted }, 48000.0) == 0);

    // Only the bands the sample rate carries count: at 22.05 kHz the bands above ~10 kHz are not measured, so a
    // difference there must not move the answer.
    BandArray lowRate = built[1].medianDb;
    for (int i = 0; i < BandGrid::kNum; ++i)
        if (BandGrid::centreHz (i) > BandGrid::usableMaxHz (22050.0))
            lowRate[static_cast<size_t> (i)] += 30.0f;
    CHECK (TargetCurve::distanceDb (lowRate, built[1], 22050.0) < 1.0e-3f);
    CHECK (TargetCurve::distanceDb (lowRate, built[1], 48000.0) > 3.0f);
}

TEST (target_curve_json_roundtrip_and_tracks)
{
    const auto& built = TargetCurve::builtIns();
    CHECK (built.size() >= 6);
    for (const auto& c : built)
    {
        // normalised to 0 dB mean over the anchor region
        double s = 0;
        int cnt = 0;
        for (int i = 0; i < BandGrid::kNum; ++i)
            if (BandGrid::centreHz (i) >= 200 && BandGrid::centreHz (i) <= 5000)
            {
                s += c.medianDb[static_cast<size_t> (i)];
                ++cnt;
            }
        CHECK_NEAR (s / cnt, 0.0, 0.3);
        TargetCurve back;
        CHECK (TargetCurve::fromJson (c.toJson(), back));
        CHECK (back.name == c.name);
        for (size_t i = 0; i < c.medianDb.size(); ++i)
        {
            CHECK_NEAR (back.medianDb[i], c.medianDb[i], 0.001);
            CHECK_NEAR (back.halfWidthDb[i], c.halfWidthDb[i], 0.001);
        }
    }
    {
        // A host may run with a comma-decimal global locale: what is saved there reads back the same.
        struct Comma : std::numpunct<char>
        {
            char do_decimal_point() const override { return ','; }
        };
        const std::string plain = built[1].toJson();
        const auto before = std::locale::global (std::locale (std::locale::classic(), new Comma));
        const std::string there = built[1].toJson();
        TargetCurve back;
        const bool read = TargetCurve::fromJson (there, back);
        std::locale::global (before);
        CHECK (there == plain);
        CHECK (read);
    }
    for (const float width : { 0.0f, 0.0004f, -2.0f, 1.0e6f })
    {
        TargetCurve odd = built[1], back;
        odd.halfWidthDb[7] = width;
        CHECK (! TargetCurve::fromJson (odd.toJson(), back));
    }
    {
        TargetCurve odd = built[1], back;
        odd.medianDb[7] = -1.0e6f;
        CHECK (! TargetCurve::fromJson (odd.toJson(), back));
    }
    TargetCurve junk;
    CHECK (!TargetCurve::fromJson ("{\"hello\":1}", junk));
    CHECK (!TargetCurve::fromJson ("{\"themisCurve\":1,\"median\":[1,2,3],\"width\":[1]}", junk));

    BandArray a {}, b {};
    for (size_t i = 0; i < a.size(); ++i)
    {
        a[i] = 1.0f;
        b[i] = -1.0f;
    }
    const auto avg = TargetCurve::fromTracks ("two", { a, b });
    CHECK_NEAR (avg.medianDb[30], 0.0, 0.01);
    CHECK (avg.halfWidthDb[30] >= 1.5f);

    // A low-sample-rate reference has no data above its Nyquist: that must not leak into the curve.
    BandArray lowRate {};
    for (size_t i = 0; i < lowRate.size(); ++i)
        lowRate[i] = i < 56 ? 3.0f : -195.0f;
    const auto lr = TargetCurve::fromTracks ("lowrate", { lowRate });
    for (size_t i = 0; i < lr.medianDb.size(); ++i)
        CHECK_NEAR (lr.medianDb[i], 0.0, 0.01); // flat input, extended flat, normalised to 0
    // Mixed with a full-bandwidth track, the empty bands take their statistics from that track alone.
    BandArray full {};
    full.fill (3.0f);
    full[58] = 9.0f;
    const auto mixed = TargetCurve::fromTracks ("mixed", { lowRate, full }, 1.5f, 2.0f);
    for (size_t i = 0; i < mixed.medianDb.size(); ++i)
        CHECK (mixed.medianDb[i] > -10.0f);
    CHECK (mixed.medianDb[59] > mixed.medianDb[40]);
}

TEST (eq_fit_reduces_error)
{
    const double fs = 48000;
    const auto target = TargetCurve::builtIns()[1];

    // Pretend the mix is the target "broken" by a known EQ: +4 dB bump at 2.5 kHz, -3 dB low shelf, -2 dB air.
    std::array<EqBandParams, MasteringEq::kNumBands> broken {};
    for (auto& b : broken)
        b.enabled = false;
    broken[1] = { true, 90.0f, -3.0f, 0.7071f, EqTarget::Stereo };
    broken[3] = { true, 2500.0f, 4.0f, 1.0f, EqTarget::Stereo };
    broken[5] = { true, 9000.0f, -2.0f, 0.7071f, EqTarget::Stereo };
    BandArray measured {};
    for (int i = 0; i < BandGrid::kNum; ++i)
        measured[static_cast<size_t> (i)] = target.medianDb[static_cast<size_t> (i)]
                                            + static_cast<float> (MasteringEq::responseDb (broken, fs, BandGrid::centreHz (i)));
    normaliseAnchor (measured);

    const auto fit = fitEqToTarget (measured, target, fs, 1.0f, 8.0f);
    std::printf ("  residual rms %.2f dB -> %.2f dB\n", fit.residualRmsBefore, fit.residualRmsAfter);
    CHECK (fit.residualRmsAfter < fit.residualRmsBefore * 0.45);

    // Applying the fit to the measured curve lands closer to the target than before.
    BandArray corrected = measured;
    for (int i = 0; i < BandGrid::kNum; ++i)
        corrected[static_cast<size_t> (i)] += static_cast<float> (MasteringEq::responseDb (fit.bands, fs, BandGrid::centreHz (i)));
    normaliseAnchor (corrected);
    double before = 0, after = 0;
    for (size_t i = 0; i < measured.size(); ++i)
    {
        before += std::pow (measured[i] - target.medianDb[i], 2);
        after += std::pow (corrected[i] - target.medianDb[i], 2);
    }
    std::printf ("  squared error vs target: %.1f -> %.1f\n", before, after);
    CHECK (after < before * 0.35);
}

TEST (engine_latency_bypass_ceiling_and_ab)
{
    const double fs = 48000;
    const int block = 256;

    EngineParams neutral;
    neutral.limOn = false;
    neutral.eqOn = false;
    for (auto& b : neutral.eq)
        b.enabled = false;

    auto runEngine = [&] (const EngineParams& p, const std::vector<float>& in, std::vector<float>& outL, Engine& e) {
        e.setParams (p);
        outL = in;
        std::vector<float> r = in;
        for (size_t pos = 0; pos < in.size(); pos += block)
        {
            const int n = static_cast<int> (std::min<size_t> (block, in.size() - pos));
            e.process (outL.data() + pos, r.data() + pos, n);
        }
    };

    // 1) neutral settings are a pure delay of latencySamples()
    {
        Engine e;
        e.prepare (fs, block);
        e.setParams (neutral);
        e.reset();
        auto in = whiteNoise (48000, 21, 0.3f);
        std::vector<float> out;
        runEngine (neutral, in, out, e);
        const size_t D = static_cast<size_t> (e.latencySamples());
        double err = 0;
        for (size_t i = D; i < in.size(); ++i)
            err = std::max (err, static_cast<double> (std::abs (out[i] - in[i - D])));
        CHECK (err < 1e-6);
    }

    // 2) full chain keeps true peak under the ceiling on a hot, EQ-boosted signal
    {
        Engine e;
        EngineParams p = neutral;
        p.eqOn = true;
        p.eq[2] = { true, 120.0f, 5.0f, 0.8f, EqTarget::Stereo };
        p.limOn = true;
        p.lim.driveDb = 9.0f;
        p.lim.ceilingDb = -1.0f;
        e.prepare (fs, block);
        e.setParams (p);
        e.reset();
        auto in = pinkNoise (48000 * 6, 4, 0.5f);
        std::vector<float> out;
        runEngine (p, in, out, e);
        CHECK (e.meters().truePeakDb < -1.0f + 0.4f);
        CHECK (e.meters().limiterGrDb < -0.5f);
        CHECK (e.meters().momentaryLufs > -30.0f);
    }

    // 3) hearOriginal returns the (delayed) input, level-matched to the processed loudness
    {
        Engine e;
        EngineParams p = neutral;
        p.outGainDb = 6.0f; // processed is 6 dB louder than the original
        e.prepare (fs, block);
        e.setParams (p);
        e.reset();
        auto in = pinkNoise (48000 * 20, 9, 0.2f);
        std::vector<float> out;
        runEngine (p, in, out, e); // lets the match gain converge
        CHECK_NEAR (e.meters().abMatchDb, 6.0, 0.4);

        EngineParams ab = p;
        ab.hearOriginal = true;
        auto tail = pinkNoise (48000 * 3, 10, 0.2f);
        std::vector<float> out2;
        runEngine (ab, tail, out2, e);
        const double outDb = rmsDb (out2, 96000, out2.size()), inDb = rmsDb (tail, 96000, tail.size());
        CHECK_NEAR (outDb - inDb, e.meters().abMatchDb, 0.3);
    }
}

// ---- mono fold + device translation --------------------------------------------------------------
// Whole-signal average (no smoothing window) of a stereo signal, fed in 4096-sample blocks.
static void analyseWhole (TonalAnalyzer& a, const std::vector<float>& l, const std::vector<float>& r, double fs)
{
    a.prepare (fs);
    a.setAveragingSeconds (0.0f);
    for (size_t pos = 0; pos < l.size(); pos += 4096)
        a.process (l.data() + pos, r.data() + pos, static_cast<int> (std::min<size_t> (4096, l.size() - pos)));
}

static BandArray analyseFold (const std::vector<float>& l, const std::vector<float>& r, double fs)
{
    TonalAnalyzer a;
    analyseWhole (a, l, r, fs);
    CHECK (a.hasMonoFoldData());
    BandArray fold {};
    a.readMonoFoldDb (fold);
    return fold;
}

static double foldAt (const BandArray& f, double hz) { return f[static_cast<size_t> (std::lround (BandGrid::indexForHz (hz)))]; }

TEST (mono_fold_follows_channel_relationship)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    const auto a = pinkNoise (n, 3), b = pinkNoise (n, 4);
    std::vector<float> inverted (n), silent (n, 0.0f);
    for (size_t i = 0; i < n; ++i)
        inverted[i] = -a[i];

    const auto mono = analyseFold (a, a, fs), wide = analyseFold (a, b, fs), oneSided = analyseFold (a, silent, fs),
               opposed = analyseFold (a, inverted, fs);
    for (double hz : { 63.0, 250.0, 1000.0, 4000.0, 12000.0 })
    {
        CHECK_NEAR (foldAt (mono, hz), 0.0, 0.05);       // nothing lost
        CHECK_NEAR (foldAt (wide, hz), -3.0, 1.0);       // uncorrelated: half the power survives
        CHECK_NEAR (foldAt (oneSided, hz), -3.0, 0.05);  // one channel only: the same
        CHECK (foldAt (opposed, hz) < -30.0);            // cancels
    }
}

TEST (mono_fold_is_level_independent_and_resolves_frequency)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 12);
    // Pink noise common to both channels, a 100 Hz tone in phase, a 4 kHz tone in opposite phase.
    auto l = pinkNoise (n, 5, 0.05f);
    auto r = l;
    const auto low = sine (fs, 100, -10, 12.0), high = sine (fs, 4000, -10, 12.0);
    for (size_t i = 0; i < n; ++i)
    {
        l[i] += low[i] + high[i];
        r[i] += low[i] - high[i];
    }
    const auto fold = analyseFold (l, r, fs);
    CHECK_NEAR (foldAt (fold, 100), 0.0, 0.5);
    CHECK (foldAt (fold, 4000) < -10.0);

    auto quiet = [&] (std::vector<float> v) {
        for (auto& x : v)
            x *= 0.001f;
        return v;
    };
    const auto fold2 = analyseFold (quiet (l), quiet (r), fs);
    for (int i = 0; i <= BandGrid::indexForHz (16000.0); ++i)
        CHECK_NEAR (fold2[static_cast<size_t> (i)], fold[static_cast<size_t> (i)], 0.05);
}

TEST (mono_fold_resets_and_is_zero_without_data)
{
    const double fs = 48000;
    const auto a = pinkNoise (static_cast<size_t> (fs * 6), 3), b = pinkNoise (a.size(), 4);
    TonalAnalyzer t;
    t.prepare (fs);
    CHECK (!t.hasMonoFoldData());
    t.process (a.data(), b.data(), static_cast<int> (a.size()));
    CHECK (t.hasMonoFoldData());
    t.requestReset();
    t.process (a.data(), b.data(), 1024);
    CHECK (!t.hasMonoFoldData());
    BandArray fold {};
    t.readMonoFoldDb (fold);
    for (float v : fold)
        CHECK (v == 0.0f);
}

TEST (device_profiles_have_plausible_responses)
{
    const auto& devices = DeviceProfile::builtIns();
    CHECK (devices.size() >= 5);
    for (const auto& d : devices)
    {
        // roll-off below the bass limit, nearly passband in the mids
        CHECK (d.responseDbAt (20.0) < d.responseDbAt (1000.0) - 6.0);
        CHECK (std::abs (d.responseDbAt (1000.0)) < 6.0);
        double lo = 0, hi = 0;
        d.usableRangeHz (translation::kRangeFloorDb, lo, hi);
        CHECK (lo >= 20.0 && lo < 1000.0 && hi > 5000.0);
    }
    const DeviceProfile& phone = devices[0];
    CHECK (phone.name == "Phone speaker");
    CHECK (phone.responseDbAt (100.0) < -20.0);
    CHECK_NEAR (phone.responseDbAt (450.0), -3.0 + phone.bumps[0].gainDb * std::exp (-0.5 * std::pow (std::log2 (450.0 / 2500.0) / 0.8, 2.0)), 0.1);
    // a bigger speaker reaches lower than a phone
    double phoneLo = 0, phoneHi = 0, monLo = 0, monHi = 0;
    phone.usableRangeHz (translation::kRangeFloorDb, phoneLo, phoneHi);
    DeviceProfile::builtIns().back().usableRangeHz (translation::kRangeFloorDb, monLo, monHi);
    CHECK (monLo < phoneLo);
    // the car profile has a bass lift
    const DeviceProfile* car = nullptr;
    for (const auto& d : devices)
        if (d.name == "Car")
            car = &d;
    CHECK (car != nullptr && car->responseDbAt (60.0) > 2.0);
}

TEST (translation_report_flags_bass_heavy_and_wide_low_end)
{
    const auto target = TargetCurve::builtIns().front();
    const DeviceProfile& phone = DeviceProfile::builtIns().front();

    // the track equals the target: no extra loss
    auto same = analyseTranslation (target.medianDb, nullptr, target, &phone);
    CHECK (same.haveDevice && !same.haveFold);
    CHECK_NEAR (same.extraLossDb, 0.0, 1.0e-4);
    CHECK (same.deviceChangeDb < -1.0); // a phone drops the energy below ~450 Hz
    CHECK (same.deviceLevel == Level::good);

    // +8 dB below 150 Hz: a phone loses much more of this one
    BandArray heavy = target.medianDb;
    for (int i = 0; i < BandGrid::kNum; ++i)
        if (BandGrid::centreHz (i) < 150.0)
            heavy[static_cast<size_t> (i)] += 8.0f;
    const auto bass = analyseTranslation (heavy, nullptr, target, &phone);
    CHECK (bass.extraLossDb > translation::kDeviceBadDb);
    CHECK (bass.deviceLevel == Level::bad);
    // ... a monitor that reaches down to 55 Hz copes much better, and earbuds with a bass lift are unaffected
    const auto onMonitors = analyseTranslation (heavy, nullptr, target, &DeviceProfile::builtIns().back());
    CHECK (onMonitors.extraLossDb < bass.extraLossDb * 0.5f);
    const auto onEarbuds = analyseTranslation (heavy, nullptr, target, &DeviceProfile::builtIns()[2]);
    CHECK (std::abs (onEarbuds.extraLossDb) < 0.5f);

    // overall mono loss of a uniform -3 dB fold, and a low end that cancels while the rest is mono
    BandArray fold {};
    fold.fill (-3.0f);
    auto wide = analyseTranslation (target.medianDb, &fold, target, nullptr);
    CHECK (wide.haveFold && !wide.haveDevice);
    CHECK_NEAR (wide.monoLossDb, 3.0, 0.01);
    CHECK_NEAR (wide.lowMonoLossDb, 3.0, 0.01);
    CHECK (wide.monoLevel == Level::warn && wide.lowMonoLevel == Level::bad);

    fold.fill (0.0f);
    for (int i = 0; i < BandGrid::kNum; ++i)
        if (BandGrid::centreHz (i) < 100.0)
            fold[static_cast<size_t> (i)] = -10.0f;
    fold[static_cast<size_t> (std::lround (BandGrid::indexForHz (60.0)))] = -20.0f;
    const auto cancel = analyseTranslation (target.medianDb, &fold, target, nullptr);
    CHECK (cancel.lowMonoLossDb > translation::kLowMonoBadDb);
    CHECK (cancel.lowMonoLevel == Level::bad);
    CHECK (cancel.monoLossDb < cancel.lowMonoLossDb);
    CHECK (cancel.worstBand == static_cast<int> (std::lround (BandGrid::indexForHz (60.0))));
    CHECK_NEAR (cancel.worstBandLossDb, 20.0, 1.0e-4);

    // a band that cancels completely has almost no mid left, and is still the worst one: the floor is on mid + side
    {
        BandArray mid = target.medianDb, cancelFold {};
        cancelFold.fill (-3.0f);
        const auto b = static_cast<size_t> (std::lround (BandGrid::indexForHz (1000.0)));
        mid[b] = -45.0f;         // the mid of that band, 45 dB under its neighbours' ...
        cancelFold[b] = -45.0f;  // ... because nearly all of its power is side
        const auto gone = analyseTranslation (mid, &cancelFold, target, nullptr);
        CHECK (gone.worstBand == static_cast<int> (b));
        CHECK_NEAR (gone.worstBandLossDb, 45.0, 1.0e-4);
        // a band that is simply quiet (mid + side under the floor) is still ignored
        BandArray quiet = target.medianDb, quietFold {};
        quietFold.fill (-3.0f);
        quiet[b] = -45.0f;
        quietFold[b] = -10.0f; // -45 + 10 = -35 dB: under the floor, though its loss (10 dB) is the largest
        CHECK (analyseTranslation (quiet, &quietFold, target, nullptr).worstBand != static_cast<int> (b));
    }

    // single-band verdicts: bass is held to a tighter limit than the highs
    CHECK (translation::bandMonoLevel (0, 2.0f) == Level::warn);
    CHECK (translation::bandMonoLevel (40, 2.0f) == Level::good);
    CHECK (translation::bandMonoLevel (40, 7.0f) == Level::bad);

    // bands the signal does not contain (above Nyquist) are ignored
    BandArray lowRate = target.medianDb;
    for (int i = 50; i < BandGrid::kNum; ++i)
        lowRate[static_cast<size_t> (i)] = -200.0f;
    fold.fill (0.0f);
    const auto clean = analyseTranslation (lowRate, &fold, target, nullptr);
    CHECK_NEAR (clean.monoLossDb, 0.0, 1.0e-4);
    CHECK (clean.worstBand == -1);
}

// ---- shared helpers (Common.h / TonalAnalyzer.h / Translation.h) -------------------------------------
TEST (shared_averaging_and_db_helpers)
{
    // dB <-> power round trip; the floor only matters near silence
    CHECK_NEAR (dbToPower (-10.0), 0.1, 1.0e-12);
    CHECK_NEAR (powerToDb (dbToPower (-37.5), 0.0), -37.5, 1.0e-9);
    CHECK (powerToDb (0.0) < -190.0);

    // mid/side split reconstructs L and R
    CHECK_NEAR (midOf (0.5f, -0.25f) + sideOf (0.5f, -0.25f), 0.5, 1.0e-7);
    CHECK_NEAR (midOf (0.5f, -0.25f) - sideOf (0.5f, -0.25f), -0.25, 1.0e-7);

    // EMA weight: tau <= 0 is the cumulative mean; otherwise 1 - e^(-step/tau)
    CHECK_NEAR (emaWeight (0.1, 0.0), 0.0, 0.0);
    CHECK_NEAR (emaWeight (1.0, 1.0), 1.0 - std::exp (-1.0), 1.0e-12);
    // a running mean starts as a plain mean and settles on the EMA weight
    CHECK_NEAR (runningMeanWeight (0.0, 1), 1.0, 0.0);
    CHECK_NEAR (runningMeanWeight (0.0, 4), 0.25, 0.0);
    CHECK_NEAR (runningMeanWeight (0.1, 100), 0.1, 0.0);

    // the stereo scope's correlation window uses the same formula
    StereoScope sc;
    sc.prepare (48000.0);
    const float l[1] = { 1.0f };
    sc.push (l, l, 1);
    CHECK (sc.hasData());
}

TEST (smooth_bands_averages_neighbours_and_shrinks_at_the_edges)
{
    BandArray v {};
    v[10] = 6.0f;
    smoothBands (v, 1);
    CHECK_NEAR (v[9], 2.0, 1.0e-6);
    CHECK_NEAR (v[10], 2.0, 1.0e-6);
    CHECK_NEAR (v[11], 2.0, 1.0e-6);
    CHECK_NEAR (v[8], 0.0, 1.0e-6);

    BandArray edge {};
    edge[0] = 4.0f;
    smoothBands (edge, 1); // only two neighbours at the edge
    CHECK_NEAR (edge[0], 2.0, 1.0e-6);
    CHECK_NEAR (edge[1], 4.0 / 3.0, 1.0e-6);
}

TEST (tolerance_levels_use_one_scale)
{
    using translation::toleranceLevel;
    CHECK (toleranceLevel (-1.5f, 2.0f) == Level::good);
    CHECK (toleranceLevel (2.0f, 2.0f) == Level::good);
    CHECK (toleranceLevel (-3.0f, 2.0f) == Level::warn);
    CHECK (toleranceLevel (4.0f, 2.0f) == Level::warn);
    CHECK (toleranceLevel (4.1f, 2.0f) == Level::bad);
}


// ---- phase cancellation ----------------------------------------------------------------------
struct PhaseResult
{
    PhaseBands bands;
    PhaseReport report;
};

static PhaseResult analysePhaseOf (const std::vector<float>& l, const std::vector<float>& r, double fs = 48000.0)
{
    TonalAnalyzer a;
    analyseWhole (a, l, r, fs);
    PhaseResult out;
    CHECK (a.hasMonoFoldData());
    a.readPhase (out.bands);
    out.report = analysePhase (out.bands);
    return out;
}

static std::vector<float> delayed (const std::vector<float>& x, size_t samples)
{
    std::vector<float> y (x.size(), 0.0f);
    for (size_t i = samples; i < x.size(); ++i)
        y[i] = x[i - samples];
    return y;
}

TEST (phase_bands_follow_the_channel_relationship)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    const auto a = pinkNoise (n, 3), b = pinkNoise (n, 4);
    std::vector<float> inverted (n);
    for (size_t i = 0; i < n; ++i)
        inverted[i] = -a[i];
    const auto at = [] (const BandArray& v, double hz) { return v[static_cast<size_t> (std::lround (BandGrid::indexForHz (hz)))]; };

    const auto mono = analysePhaseOf (a, a), wide = analysePhaseOf (a, b), opposed = analysePhaseOf (a, inverted);
    for (double hz : { 100.0, 1000.0, 8000.0 })
    {
        CHECK_NEAR (at (mono.bands.correlation, hz), 1.0, 0.01);
        CHECK_NEAR (at (mono.bands.coherence, hz), 1.0, 0.01);
        CHECK_NEAR (at (mono.bands.phaseRad, hz), 0.0, 0.05);
        CHECK (std::abs (at (wide.bands.correlation, hz)) < 0.3);
        CHECK (at (wide.bands.coherence, hz) < 0.6); // independent channels: no stable phase
        CHECK_NEAR (at (opposed.bands.correlation, hz), -1.0, 0.01);
        CHECK_NEAR (at (opposed.bands.coherence, hz), 1.0, 0.01);
        CHECK_NEAR (std::abs (at (opposed.bands.phaseRad, hz)), kPi, 0.05);
    }
}

TEST (phase_check_is_quiet_for_mono_and_wide_signals)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 30);
    const auto a = pinkNoise (n, 3), b = pinkNoise (n, 4);
    const auto mono = analysePhaseOf (a, a), wide = analysePhaseOf (a, b);
    CHECK (mono.report.have && mono.report.cause == PhaseCause::none && mono.report.level == Level::good && mono.report.flaggedBands == 0);
    CHECK (wide.report.have && wide.report.cause == PhaseCause::none && wide.report.level == Level::good);
}

TEST (phase_check_finds_a_polarity_flip)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    const auto a = pinkNoise (n, 3);
    std::vector<float> inverted (n);
    for (size_t i = 0; i < n; ++i)
        inverted[i] = -a[i];
    const auto r = analysePhaseOf (a, inverted).report;
    CHECK (r.cause == PhaseCause::polarity);
    CHECK (r.level == Level::bad);
    CHECK (r.flaggedBands > 40);
    CHECK (r.fit > 0.95f);
    CHECK (r.delayMs == 0.0f);
    CHECK (r.loHz < 50.0 && r.hiHz > 10000.0);
}

TEST (phase_check_finds_a_channel_delay_and_its_first_notch)
{
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    const auto a = pinkNoise (n, 3);
    for (size_t samples : { size_t (24), size_t (60) }) // 0.5 ms and 1.25 ms
    {
        const double ms = 1000.0 * static_cast<double> (samples) / fs;
        const auto r = analysePhaseOf (a, delayed (a, samples)).report; // right channel late
        CHECK (r.cause == PhaseCause::delay);
        CHECK (r.level != Level::good && r.flaggedBands >= 2);
        CHECK_NEAR (r.delayMs, ms, 0.03);
        CHECK (!r.leftLate);
        CHECK_NEAR (r.notchHz, 500.0 / ms, 500.0 / ms * 0.06);
        CHECK (r.fit > 0.9f);
        CHECK (analysePhaseOf (delayed (a, samples), a).report.leftLate);
    }
}

TEST (phase_check_localises_cancellation_that_is_not_a_plain_delay)
{
    // Left and right share pink noise, but a 150 Hz low-pass part is inverted in the right channel. The filter's
    // phase rotation leaves only the lowest octave truly out of phase (correlation < 0 below ~45 Hz).
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    const auto a = pinkNoise (n, 3);
    Biquad lp1, lp2;
    lp1.setCoeffs (BiquadCoeffs::lowPass (fs, 150.0, 0.7071));
    lp2.setCoeffs (BiquadCoeffs::lowPass (fs, 150.0, 0.7071));
    std::vector<float> l = a, r = a;
    for (size_t i = 0; i < n; ++i)
    {
        const float low = lp2.process (lp1.process (a[i]));
        r[i] = a[i] - 2.0f * low; // the low part flips sign, the rest is untouched
    }
    const auto res = analysePhaseOf (l, r).report;
    CHECK (res.level != Level::good);
    CHECK (res.cause == PhaseCause::other);
    CHECK (res.loHz < 40.0 && res.hiHz > 40.0 && res.hiHz < 120.0);
    CHECK (BandGrid::centreHz (res.worstBand) < 40.0);
}

TEST (phase_check_does_not_name_one_delay_for_sources_with_different_offsets)
{
    // Equal-level pink-noise sources, each delayed differently in the right channel. The channels are no longer copies of
    // each other, so no single delay explains the cancelling region: it is reported as "other" with its range.
    const double fs = 48000;
    const size_t n = static_cast<size_t> (fs * 20);
    const size_t offsets[] = { 10, 24, 43, 60, 80, 100 }; // 0.21 ... 2.08 ms
    for (int sources : { 2, 3, 4, 6 })
    {
        std::vector<float> l (n, 0.0f), r (n, 0.0f);
        for (int s = 0; s < sources; ++s)
        {
            const auto x = pinkNoise (n, 100u + static_cast<unsigned> (s));
            const auto xd = delayed (x, offsets[s]);
            for (size_t i = 0; i < n; ++i)
            {
                l[i] += x[i];
                r[i] += xd[i];
            }
        }
        const auto res = analysePhaseOf (l, r).report;
        CHECK (res.level != Level::good);
        CHECK (res.cause == PhaseCause::other);
        CHECK (res.delayMs == 0.0f && res.notchHz == 0.0f);
        CHECK (res.hiHz > res.loHz);
    }

    // A real delay with something else going on is still a delay: 20 dB-down independent noise in the left channel.
    const auto a = pinkNoise (n, 3);
    auto l = a;
    const auto bed = pinkNoise (n, 77, 0.1f);
    for (size_t i = 0; i < n; ++i)
        l[i] += bed[i];
    const auto res = analysePhaseOf (l, delayed (a, 24)).report;
    CHECK (res.cause == PhaseCause::delay);
    CHECK_NEAR (res.delayMs, 0.5, 0.03);
}

TEST (phase_check_ignores_bands_without_energy)
{
    PhaseBands ph;
    ph.levelDb.fill (-60.0f); // below translation::kWorstBandFloorDb everywhere
    ph.correlation.fill (-1.0f);
    ph.coherence.fill (1.0f);
    ph.phaseRad.fill (3.14159f);
    const auto r = analysePhase (ph);
    CHECK (r.have && r.cause == PhaseCause::none && r.flaggedBands == 0);
}

// ---- energy history + fundamental ------------------------------------------------------------
TEST (frame_history_keeps_the_newest_frames_in_order)
{
    FrameHistory h;
    FrameStats out[8];
    CHECK (h.copyRecent (out, 8) == 0);
    for (int i = 0; i < FrameHistory::kCapacity + 5; ++i)
    {
        FrameStats s;
        s.f0Hz = static_cast<float> (i);
        s.energy (Signal::stereo, 2) = static_cast<float> (-i);
        h.push (s);
    }
    CHECK (h.sequence() == static_cast<uint64_t> (FrameHistory::kCapacity + 5));
    CHECK (h.copyRecent (out, 8) == 8);
    for (int i = 0; i < 8; ++i)
    {
        CHECK_NEAR (out[i].f0Hz, FrameHistory::kCapacity + 5 - 8 + i, 0.0);
        CHECK_NEAR (out[i].energy (Signal::stereo, 2), -(FrameHistory::kCapacity + 5 - 8 + i), 0.0);
    }
    std::vector<FrameStats> all (FrameHistory::kCapacity + 50);
    CHECK (h.copyRecent (all.data(), static_cast<int> (all.size())) == FrameHistory::kCapacity);
    h.clear();
    CHECK (h.copyRecent (out, 8) == 0 && h.sequence() == 0);
}

// Spectrum of a mono signal as the analyzer sees it: Hann window, power normalised, FFT length 16384.
struct Spectrum
{
    std::vector<float> power;
    double binHz;
    double msScale;
};

static Spectrum spectrumOf (const std::vector<float>& x, double fs, size_t offset = 0)
{
    constexpr int n = 16384;
    std::vector<float> frame (n);
    double w2 = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos (2.0 * kPi * i / n);
        frame[static_cast<size_t> (i)] = x[offset + static_cast<size_t> (i)] * static_cast<float> (w);
        w2 += w * w;
    }
    Spectrum s;
    s.power.resize (n / 2 + 1);
    RealFFT fft (n);
    fft.powerSpectrum (frame.data(), s.power.data(), static_cast<float> (1.0 / w2));
    s.binHz = fs / n;
    s.msScale = 2.0 / n;
    return s;
}

static FundamentalEstimate estimate (const std::vector<float>& x, double fs = 48000.0)
{
    const auto s = spectrumOf (x, fs);
    return estimateFundamental (s.power.data(), static_cast<int> (s.power.size()), s.binHz, s.msScale);
}

static std::vector<float> mixOf (std::initializer_list<std::vector<float>> parts)
{
    std::vector<float> out (parts.begin()->size(), 0.0f);
    for (const auto& p : parts)
        for (size_t i = 0; i < out.size(); ++i)
            out[i] += p[i];
    return out;
}

TEST (fundamental_level_and_pitch_of_a_pure_tone)
{
    const double fs = 48000;
    for (double hz : { 38.0, 55.0, 97.3, 200.0 })
    {
        const auto e = estimate (sine (fs, hz, -12.0, 0.5));
        CHECK (e.found);
        CHECK_NEAR (e.hz, hz, 0.6);
        CHECK_NEAR (e.fundamentalDb, -12.0 - 3.01, 0.3); // mean square of a sine is half its squared amplitude
        CHECK (e.harmonicsDb <= kHistoryFloorDb + 1.0f);
    }
}

TEST (fundamental_is_measured_against_its_harmonics)
{
    const double fs = 48000;
    // Saw-like bass: harmonics 2 and 3 at -6 and -12 dB relative to the fundamental.
    const auto strong = mixOf ({ sine (fs, 55, -10, 0.5), sine (fs, 110, -16, 0.5), sine (fs, 165, -22, 0.5) });
    auto e = estimate (strong);
    CHECK (e.found);
    CHECK_NEAR (e.hz, 55.0, 0.6);
    CHECK_NEAR (e.fundamentalDb - e.harmonicsDb, 10.0 * std::log10 (1.0 / (std::pow (10.0, -0.6) + std::pow (10.0, -1.2))), 0.4);
    CHECK (fundamental::balanceOf (e.fundamentalDb - e.harmonicsDb) == fundamental::Balance::balanced);

    // A bass whose fundamental sits 15 dB under its first harmonic is still tracked from the fundamental, not the harmonic.
    const auto weak = mixOf ({ sine (fs, 60, -33, 0.5), sine (fs, 120, -18, 0.5), sine (fs, 180, -21, 0.5) });
    e = estimate (weak);
    CHECK (e.found);
    CHECK_NEAR (e.hz, 60.0, 0.6);
    CHECK_NEAR (e.fundamentalDb - e.harmonicsDb, -15.0 - 10.0 * std::log10 (1.0 + std::pow (10.0, -0.3)), 0.4);
    CHECK (fundamental::balanceOf (e.fundamentalDb - e.harmonicsDb) == fundamental::Balance::harmonicRich);

    CHECK (fundamental::balanceOf (e.fundamentalDb - (e.fundamentalDb - 20.0f)) == fundamental::Balance::subHeavy);
}

TEST (fundamental_is_not_reported_for_noise_or_silence)
{
    const double fs = 48000;
    for (unsigned seed = 1; seed <= 6; ++seed)
    {
        CHECK (!estimate (whiteNoise (16384, seed, 0.1f)).found);
        CHECK (!estimate (pinkNoise (16384, seed, 0.25f)).found);
    }
    CHECK (!estimate (sine (fs, 55, -95.0, 0.5)).found);          // too quiet
    CHECK (!estimate (sine (fs, 700, -10.0, 0.5)).found);         // outside the bass range
    CHECK (!estimate (std::vector<float> (16384, 0.0f)).found);
}

TEST (analyzer_records_energy_per_range_and_silence)
{
    const double fs = 48000;
    TonalAnalyzer a;
    a.prepare (fs);
    const auto tone = sine (fs, 2000, -20.0, 5.0);
    a.process (tone.data(), tone.data(), static_cast<int> (tone.size()));
    const std::vector<float> silence (static_cast<size_t> (fs * 2), 0.0f);
    a.process (silence.data(), silence.data(), static_cast<int> (silence.size()));

    const auto& h = a.history();
    CHECK_NEAR (h.framePeriodSeconds(), 4096.0 / fs, 1.0e-9);
    std::vector<FrameStats> frames (FrameHistory::kCapacity);
    const int n = h.copyRecent (frames.data(), FrameHistory::kCapacity);
    CHECK (n > 40);
    const auto& mid = frames[static_cast<size_t> (n / 4)]; // well inside the tone
    CHECK_NEAR (mid.energy (Signal::stereo, 2), -20.0 - 3.01, 1.0);        // HIGH-MID holds the tone: mean square of a -20 dB sine
    CHECK (mid.energy (Signal::stereo, 0) < -70.0f && mid.energy (Signal::stereo, 1) < -70.0f && mid.energy (Signal::stereo, 3) < -70.0f);
    CHECK (mid.f0Hz == 0.0f);
    CHECK_NEAR (frames[static_cast<size_t> (n - 1)].energy (Signal::stereo, 2), kHistoryFloorDb, 1.0e-6); // digital silence
    // Level independence of the curve does not touch the absolute energy history: a quieter tone reads lower.
    TonalAnalyzer q;
    q.prepare (fs);
    const auto quiet = sine (fs, 2000, -40.0, 3.0);
    q.process (quiet.data(), quiet.data(), static_cast<int> (quiet.size()));
    std::vector<FrameStats> qf (FrameHistory::kCapacity);
    const int qn = q.history().copyRecent (qf.data(), FrameHistory::kCapacity);
    CHECK (qn > 10);
    CHECK_NEAR (qf[static_cast<size_t> (qn - 1)].energy (Signal::stereo, 2), -43.01, 1.0);

    a.requestReset();
    a.process (silence.data(), silence.data(), 4096);
    CHECK (a.history().sequence() <= 1);
}

TEST (spectrum_history_keeps_the_newest_frames_in_order)
{
    SpectrumHistory h;
    BandLevels out[8];
    CHECK (h.copyRecent (out, 8) == 0);
    for (int i = 0; i < SpectrumHistory::kCapacity + 5; ++i)
    {
        BandLevels b;
        b.fill (static_cast<float> (-i));
        b[7] = static_cast<float> (i);
        h.push (b);
    }
    CHECK (h.sequence() == static_cast<uint64_t> (SpectrumHistory::kCapacity + 5));
    CHECK (h.copyRecent (out, 8) == 8);
    for (int i = 0; i < 8; ++i)
    {
        const int expected = SpectrumHistory::kCapacity + 5 - 8 + i;
        CHECK_NEAR (out[i][0], -expected, 0.0);
        CHECK_NEAR (out[i][7], expected, 0.0);
        CHECK_NEAR (out[i][BandGrid::kNum - 1], -expected, 0.0);
    }
    h.clear();
    CHECK (h.copyRecent (out, 8) == 0 && h.sequence() == 0);
}

TEST (analyzer_publishes_the_level_of_every_band_for_the_spectrogram)
{
    const double fs = 48000;
    TonalAnalyzer a;
    a.prepare (fs);
    const auto tone = sine (fs, 2000, -20.0, 5.0);
    a.process (tone.data(), tone.data(), static_cast<int> (tone.size()));
    const std::vector<float> silence (static_cast<size_t> (fs * 2), 0.0f);
    a.process (silence.data(), silence.data(), static_cast<int> (silence.size()));

    CHECK_NEAR (a.spectrum().framePeriodSeconds(), a.history().framePeriodSeconds(), 1.0e-12);
    CHECK (a.spectrum().sequence() == a.history().sequence()); // one column per history frame
    std::vector<BandLevels> frames (SpectrumHistory::kCapacity);
    const int n = a.spectrum().copyRecent (frames.data(), SpectrumHistory::kCapacity);
    CHECK (n > 40);
    const auto& inTone = frames[static_cast<size_t> (n / 4)];
    const int band = static_cast<int> (std::lround (BandGrid::indexForHz (2000.0)));
    CHECK_NEAR (inTone[static_cast<size_t> (band)], -20.0 - 3.01, 1.0); // the mean-square level of the sine, as the history's range energy reads it
    for (int b = 0; b < BandGrid::kNum; ++b)
        if (std::abs (b - band) >= 3 && BandGrid::centreHz (b) < fs * 0.45)
            CHECK (inTone[static_cast<size_t> (b)] < inTone[static_cast<size_t> (band)] - 30.0f);
    for (const float v : frames[static_cast<size_t> (n - 1)]) // digital silence
        CHECK_NEAR (v, kHistoryFloorDb, 1.0e-6);

    a.requestReset();
    a.process (silence.data(), silence.data(), 4096);
    CHECK (a.spectrum().sequence() <= 1);
}

TEST (spectrogram_finds_the_sharpest_burst_and_ignores_the_noise_floor)
{
    constexpr int n = 100;
    std::vector<BandLevels> frames (n);
    for (auto& f : frames)
        f.fill (-60.0f);
    for (auto& f : frames)
        f[10] = -20.0f; // a loud, steady band
    for (auto& f : frames)
        f[50] = -118.0f; // a band at the noise floor...
    frames[40][50] = -80.0f; // ...with a huge relative jump: not worth reporting
    frames[70][30] = -45.0f; // a 15 dB burst in an ordinary band
    frames[80][20] = -52.0f; // a smaller one
    const auto r = spectro::analyseBursts (frames.data(), n, 20000.0);
    CHECK (r.have && r.band == 30 && r.framesAgo == n - 1 - 70);
    CHECK_NEAR (r.excessDb, 15.0, 1.0e-4);
    CHECK_NEAR (r.usualDb, -60.0, 1.0e-4);
    CHECK_NEAR (r.levelDb, -45.0, 1.0e-4);

    // Bands the sample rate cannot carry are left out; so is a window that is too short, or silent.
    CHECK (spectro::analyseBursts (frames.data(), n, BandGrid::centreHz (29)).band != 30);
    CHECK (!spectro::analyseBursts (frames.data(), spectro::kMinFrames - 1, 20000.0).have);
    for (auto& f : frames)
        f.fill (kHistoryFloorDb);
    CHECK (!spectro::analyseBursts (frames.data(), n, 20000.0).have);
}

TEST (spectrogram_brightness_follows_the_tilted_level)
{
    // The tilt makes the same level brighter higher up, by 4.5 dB per octave around 1 kHz.
    const float a = spectro::brightness (-70.0f, 1000.0), b = spectro::brightness (-70.0f, 2000.0);
    CHECK_NEAR ((b - a) * spectro::kRangeDb, spectro::kTiltDbPerOctave, 1.0e-3);
    CHECK (spectro::brightness (kHistoryFloorDb, 1000.0) == 0.0f);
    CHECK (spectro::brightness (0.0f, 1000.0) == 1.0f && spectro::brightness (-200.0f + 1.0f, 1000.0) == 0.0f);
}

TEST (analyzer_tracks_a_bass_fundamental_over_time)
{
    const double fs = 48000;
    TonalAnalyzer a;
    a.prepare (fs);
    // 3 s of a 50 Hz bass with two harmonics, then 3 s of a 70 Hz one.
    const auto first = mixOf ({ sine (fs, 50, -14, 3.0), sine (fs, 100, -20, 3.0), sine (fs, 150, -26, 3.0) });
    const auto second = mixOf ({ sine (fs, 70, -14, 3.0), sine (fs, 140, -20, 3.0), sine (fs, 210, -26, 3.0) });
    a.process (first.data(), first.data(), static_cast<int> (first.size()));
    a.process (second.data(), second.data(), static_cast<int> (second.size()));
    std::vector<FrameStats> frames (FrameHistory::kCapacity);
    const int n = a.history().copyRecent (frames.data(), FrameHistory::kCapacity);
    CHECK (n > 60);
    const auto& early = frames[static_cast<size_t> (n / 4)];
    const auto& late = frames[static_cast<size_t> (n - 3)];
    CHECK_NEAR (early.f0Hz, 50.0, 0.7);
    CHECK_NEAR (late.f0Hz, 70.0, 0.7);
    CHECK_NEAR (early.fundamentalDb, -14.0 - 3.01, 0.5);
    CHECK_NEAR (early.fundamentalDb - early.harmonicsDb, 10.0 * std::log10 (1.0 / (std::pow (10.0, -0.6) + std::pow (10.0, -1.2))), 0.5);
    CHECK (late.energy (Signal::stereo, 0) > late.energy (Signal::stereo, 3)); // the energy sits in the LOW range
}


// ---- clipping ---------------------------------------------------------------------------------
static ClipWindow clipOf (const std::vector<float>& l, const std::vector<float>& r, int block = 512)
{
    ClipMeter m;
    m.prepare();
    ClipWindow total;
    for (size_t pos = 0; pos < l.size(); pos += static_cast<size_t> (block))
    {
        const int n = static_cast<int> (std::min<size_t> (static_cast<size_t> (block), l.size() - pos));
        m.process (l.data() + pos, r.data() + pos, n);
        const auto w = m.take();
        total.samplePeak = std::max (total.samplePeak, w.samplePeak);
        total.truePeak = std::max (total.truePeak, w.truePeak);
        total.clipEvents += w.clipEvents;
        total.clipSamples += w.clipSamples;
        total.overSamples += w.overSamples;
    }
    return total;
}

TEST (clip_meter_ignores_clean_audio_and_finds_hard_clipping)
{
    const double fs = 48000;
    const auto clean = sine (fs, 997, -3.0, 2.0);
    const auto w0 = clipOf (clean, clean);
    CHECK (w0.clipEvents == 0 && w0.overSamples == 0);
    CHECK_NEAR (linToDb (w0.samplePeak), -3.0, 0.05);

    // The same tone driven 6 dB into a hard clipper at -1 dBFS: flat tops at a ceiling that is not 0 dBFS.
    const float ceiling = dbToLin (-1.0f);
    auto hot = sine (fs, 997, 3.0, 2.0);
    for (auto& x : hot)
        x = std::clamp (x, -ceiling, ceiling);
    const auto w1 = clipOf (hot, hot);
    // 2 s of a 997 Hz tone: 1994 cycles with two flat tops each, in both channels.
    CHECK (w1.clipEvents > 7500 && w1.clipEvents < 8500);
    CHECK (w1.clipSamples >= w1.clipEvents * ClipMeter::kMinRun);
    CHECK (w1.overSamples == 0); // not over 0 dBFS, just clipped
    CHECK_NEAR (linToDb (w1.samplePeak), -1.0, 0.01);

    // Clipping only one channel is found in that channel.
    const auto w2 = clipOf (hot, clean);
    CHECK (w2.clipEvents > 3500 && w2.clipEvents < 4500);
}

TEST (clip_meter_ignores_non_finite_samples)
{
    // A glitched buffer (NaN, +/-inf) is not clipping and must not pin the peak at +inf for the rest of the session.
    const double fs = 48000;
    auto tone = sine (fs, 997, -6.0, 1.0);
    tone[1000] = std::nanf ("");
    tone[2000] = std::numeric_limits<float>::infinity();
    tone[3000] = -std::numeric_limits<float>::infinity();
    const auto w = clipOf (tone, tone);
    CHECK (std::isfinite (w.samplePeak) && std::isfinite (w.truePeak));
    CHECK_NEAR (linToDb (w.samplePeak), -6.0, 0.05);
    CHECK (w.overSamples == 0 && w.clipEvents == 0);
}

TEST (clip_meter_counts_overs_and_inter_sample_peaks)
{
    const double fs = 48000;
    // fs/4 sine at 45 degrees: every sample is +/-0.7071 but the waveform peaks at 1.0.
    const auto s = sine (fs, 12000, 0.0, 0.2, kPi / 4.0);
    const auto w = clipOf (s, s);
    CHECK_NEAR (linToDb (w.samplePeak), -3.0, 0.05);
    CHECK (linToDb (w.truePeak) > -0.5f && linToDb (w.truePeak) < 0.5f);
    CHECK (w.overSamples == 0 && w.clipEvents == 0);

    // A few samples above full scale.
    auto over = sine (fs, 100, -6.0, 0.1);
    over[1000] = 1.2f;
    over[1001] = -1.0f;
    const auto wo = clipOf (over, over);
    CHECK (wo.overSamples == 4); // two samples in each channel
}

TEST (clip_meter_does_not_mistake_a_quantised_bass_sine_for_clipping)
{
    // A loud 35 Hz sine stored with 16 bits has several equal samples at each crest, but reaches them smoothly.
    const double fs = 48000;
    auto bass = sine (fs, 35, -1.0, 2.0);
    for (auto& x : bass)
        x = std::round (x * 32768.0f) / 32768.0f;
    const auto w = clipOf (bass, bass);
    CHECK (w.clipEvents == 0);
}

TEST (clip_meter_finds_a_plateau_that_spans_blocks_and_ignores_quiet_ones)
{
    const double fs = 48000;
    std::vector<float> x (4096, 0.0f);
    for (size_t i = 0; i < 2000; ++i)
        x[i] = 0.3f * static_cast<float> (std::sin (0.05 * static_cast<double> (i)));
    for (size_t i = 2000; i < 2010; ++i) // ten equal samples at 0.9, split by the 2005 block boundary below
        x[i] = 0.9f;
    for (size_t i = 3000; i < 3010; ++i) // a plateau, but only at 0.2: silence-level, not clipping
        x[i] = 0.2f;
    ClipMeter m;
    m.prepare();
    m.process (x.data(), x.data(), 2005);
    m.process (x.data() + 2005, x.data() + 2005, 4096 - 2005);
    const auto w = m.take();
    CHECK (w.clipEvents == 2); // one per channel
    CHECK (w.clipSamples == 20);
    (void) fs;
}

TEST (dc_offset_is_measured_and_advised)
{
    const double fs = 48000;
    const double seconds = history::dc::kMinSeconds;
    // A healthy signal, however low and loud: a full-scale 20 Hz tone cut off at its worst moment (half a cycle left over).
    auto tone = sine (fs, 20.0, seconds + 0.025, 1.0);
    ClipMeter m;
    m.prepare();
    m.process (tone.data(), tone.data(), static_cast<int> (tone.size()));
    CHECK (m.totals().dcOffsetDb() < history::dc::kWarnDb);
    CHECK (history::dc::level (m.totals().dcOffsetDb()) == Level::good);

    // The same with 1 % of full scale added to the left and -0.2 % to the right, in blocks, with a NaN on the way.
    auto left = tone, right = tone;
    for (auto& x : left) x = 0.5f * x + 0.01f;
    for (auto& x : right) x = 0.5f * x - 0.002f;
    right[1000] = std::numeric_limits<float>::quiet_NaN();
    m.requestReset();
    for (size_t i = 0; i < left.size(); i += 480)
        m.process (left.data() + i, right.data() + i, static_cast<int> (std::min<size_t> (480, left.size() - i)));
    const auto t = m.totals();
    CHECK_NEAR (t.dcLeft, 0.01, 0.0005);
    CHECK_NEAR (t.dcRight, -0.002, 0.0005);
    CHECK_NEAR (t.dcOffsetDb(), -40.0, 0.4);

    // The plan: nothing for the healthy tone or before the mean has settled, one item naming the channel and the amount after.
    const auto hasItem = [] (const MasterAdvice& a) {
        return std::any_of (a.items.begin(), a.items.end(), [] (const Advice& i) { return i.topic == Topic::dcOffset; });
    };
    MasterInputs in;
    in.clip = t;
    in.analysedSeconds = seconds - 1.0;
    CHECK (!hasItem (advise (in)));
    in.analysedSeconds = seconds;
    const auto plan = advise (in);
    CHECK (hasItem (plan));
    for (const auto& i : plan.items)
        if (i.topic == Topic::dcOffset)
        {
            CHECK (i.level == Level::bad);
            CHECK (i.headline.find ("left") != std::string::npos && i.headline.find ("1.00 %") != std::string::npos && i.headline.find ("above") != std::string::npos);
        }
    in.clip.dcLeft = 0.0f; // the right channel alone: -54 dBFS, a warning
    const auto rightOnly = advise (in);
    for (const auto& i : rightOnly.items)
        if (i.topic == Topic::dcOffset)
            CHECK (i.level == Level::warn && i.headline.find ("right") != std::string::npos && i.headline.find ("below") != std::string::npos);
    CHECK (hasItem (rightOnly));
    in.clip.dcRight = 0.0005f; // -66 dBFS: not worth an item
    CHECK (!hasItem (advise (in)));
}

TEST (clip_meter_totals_accumulate_and_reset)
{
    const double fs = 48000;
    auto hot = sine (fs, 997, 3.0, 0.5);
    for (auto& x : hot)
        x = std::clamp (x, -0.9f, 0.9f);
    ClipMeter m;
    m.prepare();
    CHECK (!m.totals().have);
    m.process (hot.data(), hot.data(), static_cast<int> (hot.size()));
    auto t = m.totals();
    CHECK (t.have && t.clipEvents > 500 && t.clipSamples > t.clipEvents);
    CHECK_NEAR (t.samplePeakDb, -0.915, 0.02);
    CHECK (history::clip::level (t.truePeakDb, t.clipEvents, t.overSamples) == Level::bad);
    m.take();
    m.requestReset();
    CHECK (!m.totals().have); // a pending reset reads as "no data" even before audio arrives
    m.process (hot.data(), hot.data(), 16);
    CHECK (m.totals().have && m.totals().clipEvents == 0);
}

TEST (clip_meter_reports_each_channels_true_peak_and_reset_clears_them)
{
    const double fs = 48000;
    const int n = 4800;
    std::vector<float> loud (n), quiet (n);
    for (int i = 0; i < n; ++i)
    {
        const double x = std::sin (2.0 * 3.14159265358979 * 997.0 * i / fs);
        loud[static_cast<size_t> (i)] = static_cast<float> (0.5 * x);  // -6 dBFS
        quiet[static_cast<size_t> (i)] = static_cast<float> (0.1 * x); // -20 dBFS
    }
    ClipMeter m;
    m.prepare();
    m.process (loud.data(), quiet.data(), n); // left is the louder channel
    auto t = m.totals();
    CHECK (t.have);
    CHECK_NEAR (t.truePeakLeftDb, -6.0, 0.1);
    CHECK_NEAR (t.truePeakRightDb, -20.0, 0.1);
    CHECK (t.truePeakLeftDb > t.truePeakRightDb);
    CHECK_NEAR (t.truePeakDb, std::max (t.truePeakLeftDb, t.truePeakRightDb), 1e-4);
    m.requestReset();
    m.process (quiet.data(), loud.data(), n); // now the right channel is the louder one
    t = m.totals();
    CHECK (t.truePeakRightDb > t.truePeakLeftDb);
    CHECK_NEAR (t.truePeakDb, t.truePeakRightDb, 1e-4);
    m.requestReset();
    m.process (quiet.data(), quiet.data(), 16);
    t = m.totals();
    CHECK (t.have && t.truePeakLeftDb < -19.0f && t.truePeakRightDb < -19.0f); // the reset cleared the louder channel's peak
    m.requestReset();
    CHECK (!m.totals().have);
}

TEST (clip_verdict_follows_the_true_peak_and_any_clip)
{
    using history::clip::level;
    CHECK (level (-3.0f, 0, 0) == Level::good);
    CHECK (level (-0.5f, 0, 0) == Level::warn);
    CHECK (level (0.4f, 0, 0) == Level::bad);
    CHECK (level (-6.0f, 1, 0) == Level::bad);
    CHECK (level (-6.0f, 0, 1) == Level::bad);
}

TEST (analyzer_history_carries_peaks_and_clips)
{
    const double fs = 48000;
    TonalAnalyzer a;
    a.prepare (fs);
    const auto quiet = sine (fs, 500, -20.0, 3.0);
    auto hot = sine (fs, 500, 6.0, 3.0);
    for (auto& x : hot)
        x = std::clamp (x, -0.95f, 0.95f);
    a.process (quiet.data(), quiet.data(), static_cast<int> (quiet.size()));
    a.process (hot.data(), hot.data(), static_cast<int> (hot.size()));
    std::vector<FrameStats> frames (FrameHistory::kCapacity);
    const int n = a.history().copyRecent (frames.data(), FrameHistory::kCapacity);
    CHECK (n > 60);
    const auto& early = frames[static_cast<size_t> (n / 4)];
    const auto& late = frames[static_cast<size_t> (n - 4)];
    CHECK (!early.clipped() && early.samplePeakDb < -19.0f && early.samplePeakDb > -21.0f);
    CHECK (late.clipped() && late.clipEvents > 10.0f);
    CHECK_NEAR (late.samplePeakDb, -0.446, 0.02);
    CHECK (late.truePeakDb >= late.samplePeakDb);
    const auto report = history::analysePeaks (frames.data(), n);
    CHECK (report.have && report.level == Level::bad && report.clippedFrames > 20 && report.clippedFrames < n / 2 + 8);
    const auto totals = a.clipTotals();
    CHECK (totals.have && totals.clipEvents > 0);
    a.requestReset();
    CHECK (!a.clipTotals().have);

    // Offline analysis (learning from files) skips clip detection.
    TonalAnalyzer offline;
    offline.prepareOffline (fs);
    offline.process (hot.data(), hot.data(), static_cast<int> (hot.size()));
    CHECK (!offline.clipTotals().have);
}

// ---- mid / side / left / right energy ----------------------------------------------------------
TEST (analyzer_records_mid_side_left_right_energy)
{
    const double fs = 48000;
    const auto tone = sine (fs, 2000, -20.0, 4.0);
    const std::vector<float> silence (tone.size(), 0.0f);
    std::vector<FrameStats> frames (FrameHistory::kCapacity);
    const auto last = [&] (const std::vector<float>& l, const std::vector<float>& r) {
        TonalAnalyzer a;
        a.prepare (fs);
        a.process (l.data(), r.data(), static_cast<int> (l.size()));
        const int n = a.history().copyRecent (frames.data(), FrameHistory::kCapacity);
        return frames[static_cast<size_t> (n - 3)];
    };
    constexpr int kHighMid = 2; // 1-6 kHz, where the tone sits
    const auto centred = last (tone, tone);
    CHECK_NEAR (centred.energy (Signal::left, kHighMid), -23.01, 0.7);
    CHECK_NEAR (centred.energy (Signal::right, kHighMid), -23.01, 0.7);
    CHECK_NEAR (centred.energy (Signal::mid, kHighMid), -23.01, 0.7);
    CHECK (centred.energy (Signal::side, kHighMid) < -60.0f);
    CHECK_NEAR (centred.energy (Signal::stereo, kHighMid), -23.01, 0.7);
    CHECK_NEAR (centred.energy (Signal::left, kAllRanges), centred.energy (Signal::left, kHighMid), 0.3); // all of it is in that range

    const auto leftOnly = last (tone, silence);
    CHECK_NEAR (leftOnly.energy (Signal::left, kHighMid), -23.01, 0.7);
    CHECK (leftOnly.energy (Signal::right, kHighMid) < -60.0f);
    CHECK_NEAR (leftOnly.energy (Signal::mid, kHighMid), -23.01 - 6.02, 0.7);
    CHECK_NEAR (leftOnly.energy (Signal::side, kHighMid), -23.01 - 6.02, 0.7);
    CHECK_NEAR (leftOnly.energy (Signal::stereo, kHighMid), -23.01 - 3.01, 0.7); // mean power of the two channels

    std::vector<float> inverted (tone.size());
    for (size_t i = 0; i < tone.size(); ++i)
        inverted[i] = -tone[i];
    const auto outOfPhase = last (tone, inverted);
    CHECK (outOfPhase.energy (Signal::mid, kHighMid) < -60.0f);
    CHECK_NEAR (outOfPhase.energy (Signal::side, kHighMid), -23.01, 0.7);
    CHECK_NEAR (outOfPhase.energy (Signal::left, kHighMid), -23.01, 0.7);
}

// ---- verdicts on the history ---------------------------------------------------------------------
static std::vector<FrameStats> framesWith (int n, const std::function<void (int, FrameStats&)>& fill)
{
    std::vector<FrameStats> v (static_cast<size_t> (n));
    for (int i = 0; i < n; ++i)
        fill (i, v[static_cast<size_t> (i)]);
    return v;
}

TEST (history_swing_names_the_range_that_moves_most)
{
    const auto frames = framesWith (200, [] (int i, FrameStats& f) {
        for (auto& signal : f.energyDb)
            signal.fill (-30.0f);
        f.energy (Signal::stereo, 1) = (i / 20) % 2 == 0 ? -30.0f : -42.0f; // LOW-MID alternates by 12 dB between sections
        f.energy (Signal::stereo, 0) = -30.0f + 0.5f * static_cast<float> (i % 3);
    });
    const auto r = history::analyseSwing (frames.data(), 200);
    CHECK (r.have && r.widest == 1 && r.steadiest != 1);
    CHECK_NEAR (r.swingDb, 12.0, 0.1);
    CHECK (r.level == Level::bad);
    CHECK (r.steadiestDb < history::kSwingWarnDb);
    CHECK (!history::analyseSwing (frames.data(), 3).have); // too little to judge
}

TEST (history_width_uses_the_mono_fold_limits)
{
    const auto make = [] (float sideMinusMid) {
        return framesWith (100, [sideMinusMid] (int, FrameStats& f) {
            for (auto& signal : f.energyDb)
                signal.fill (kHistoryFloorDb);
            for (int c = 0; c < kNumEnergyColumns; ++c)
            {
                f.energy (Signal::mid, c) = -20.0f;
                f.energy (Signal::side, c) = -20.0f + sideMinusMid;
            }
        });
    };
    const auto narrow = make (-14.0f);
    const auto r = history::analyseWidth (narrow.data(), 100, 0);
    CHECK (r.have);
    CHECK_NEAR (r.sideMinusMidDb, -14.0, 0.01);
    CHECK_NEAR (r.monoLossDb, 10.0 * std::log10 (1.0 + std::pow (10.0, -1.4)), 0.01); // ~0.17 dB
    CHECK (r.level == Level::good);

    const auto wide = make (-3.0f); // 1.76 dB of mono loss: fine for a whole programme, too much for the bass
    CHECK (history::analyseWidth (wide.data(), 100, kAllRanges).level == Level::good);
    CHECK (history::analyseWidth (wide.data(), 100, 0).level == Level::warn);
    CHECK (history::analyseWidth (wide.data(), 100, 2).level == Level::good);
    const auto uncorrelated = make (0.0f); // 3 dB lost
    CHECK (history::analyseWidth (uncorrelated.data(), 100, kAllRanges).level == Level::warn);
    CHECK (history::analyseWidth (uncorrelated.data(), 100, 0).level == Level::bad);

    const auto silent = framesWith (100, [] (int, FrameStats& f) {
        for (auto& signal : f.energyDb)
            signal.fill (kHistoryFloorDb);
    });
    CHECK (!history::analyseWidth (silent.data(), 100, 0).have);
}

TEST (history_balance_reports_the_louder_channel)
{
    const auto frames = framesWith (100, [] (int, FrameStats& f) {
        for (auto& signal : f.energyDb)
            signal.fill (-25.0f);
        f.energy (Signal::left, kAllRanges) = -24.0f;
    });
    const auto r = history::analyseBalance (frames.data(), 100, kAllRanges);
    CHECK (r.have);
    CHECK_NEAR (r.leftMinusRightDb, 1.0, 0.01);
    CHECK (r.level == Level::warn);
    CHECK (history::analyseBalance (frames.data(), 100, 0).level == Level::good); // the LOW column is balanced
}

TEST (history_bass_report_counts_balance_and_sub_floor_time)
{
    const auto frames = framesWith (100, [] (int i, FrameStats& f) {
        if (i % 10 == 9) // no tonal bass in one frame out of ten
            return;
        const bool low = i < 40;
        f.f0Hz = low ? 36.0f : 55.0f;
        f.fundamentalDb = -20.0f;
        f.harmonicsDb = low ? -40.0f : -22.0f; // 20 dB above the harmonics (sub-heavy) at first, then 2 dB (balanced)
    });
    const auto r = history::analyseBass (frames.data(), 100);
    CHECK (r.have && r.tracked == 90);
    CHECK_NEAR (r.lowHz, 36.0, 0.01);
    CHECK_NEAR (r.highHz, 55.0, 0.01);
    CHECK_NEAR (r.medianHz, 55.0, 0.01);
    CHECK_NEAR (r.belowFloorShare, 36.0 / 90.0, 0.01);
    CHECK (r.dominant == fundamental::Balance::balanced);
    CHECK_NEAR (r.share[static_cast<size_t> (fundamental::Balance::subHeavy)], 36.0 / 90.0, 0.01);
    CHECK (r.floorLevel == Level::warn && r.balanceLevel == Level::good);

    CHECK_NEAR (fundamental::tiltDb ([] { FrameStats f; f.f0Hz = 50; f.fundamentalDb = -20; return f; }()), fundamental::kMaxTiltDb, 0.0); // no harmonics
    CHECK (fundamental::tiltDb (FrameStats {}) <= kHistoryFloorDb);
    std::vector<FrameStats> none (50);
    CHECK (!history::analyseBass (none.data(), 50).have);
}

TEST (history_crest_over_time_reads_sine_square_and_silence)
{
    // A sine of unit peak has a mean square of 1/2, an RMS of -3.01 dB: a crest of 3.01 dB.
    const auto sine = framesWith (100, [] (int, FrameStats& f) {
        f.samplePeakDb = 0.0f;
        f.peakWindowRmsDb = -3.0103f;
    });
    CHECK_NEAR (history::crestDb (sine[0]), 3.01, 0.01);
    const auto sineReport = history::analyseCrest (sine.data(), 100);
    CHECK (sineReport.have && sineReport.crest == history::Crest::low); // 3 dB is squashed by the rule of thumb
    CHECK_NEAR (sineReport.medianDb, 3.01, 0.01);

    // A square wave at full scale: its RMS is its peak, so no crest at all.
    const auto square = framesWith (100, [] (int, FrameStats& f) {
        f.samplePeakDb = 0.0f;
        f.peakWindowRmsDb = 0.0f;
    });
    CHECK_NEAR (history::crestDb (square[0]), 0.0, 0.01);
    CHECK (history::analyseCrest (square.data(), 100).crest == history::Crest::low);

    // Silence has no crest to plot, and silent frames are skipped rather than read as 0 dB.
    const auto silent = framesWith (100, [] (int, FrameStats& f) {
        for (auto& signal : f.energyDb)
            signal.fill (kHistoryFloorDb);
        f.samplePeakDb = kHistoryFloorDb;
    });
    CHECK (!hasLevel (history::crestDb (silent[0])));
    CHECK (!history::analyseCrest (silent.data(), 100).have);
    auto mixed = framesWith (100, [] (int i, FrameStats& f) {
        if (i < 50) // a silent half must not drag the median down to 0 dB
        {
            for (auto& signal : f.energyDb)
                signal.fill (kHistoryFloorDb);
            f.samplePeakDb = kHistoryFloorDb;
            return;
        }
        f.samplePeakDb = -4.0f;
        f.peakWindowRmsDb = -14.0f; // 10 dB
    });
    const auto mixedReport = history::analyseCrest (mixed.data(), 100);
    CHECK (mixedReport.have && mixedReport.crest == history::Crest::typical);
    CHECK_NEAR (mixedReport.medianDb, 10.0, 0.01);
    CHECK (!history::analyseCrest (mixed.data(), 5).have); // too little to judge

    // The three verdicts, and the limits they are cut at.
    const auto at = [] (float crestDb) {
        return framesWith (100, [crestDb] (int, FrameStats& f) {
            f.samplePeakDb = 0.0f;
            f.peakWindowRmsDb = -crestDb;
        });
    };
    const auto squashed = at (history::kCrestLowDb - 2.0f);
    CHECK (history::analyseCrest (squashed.data(), 100).crest == history::Crest::low && history::analyseCrest (squashed.data(), 100).level == Level::warn);
    const auto typical = at ((history::kCrestLowDb + history::kCrestHighDb) * 0.5f);
    CHECK (history::analyseCrest (typical.data(), 100).crest == history::Crest::typical && history::analyseCrest (typical.data(), 100).level == Level::good);
    const auto dynamic = at (history::kCrestHighDb + 2.0f);
    CHECK (history::analyseCrest (dynamic.data(), 100).crest == history::Crest::high && history::analyseCrest (dynamic.data(), 100).level == Level::good);
}

TEST (history_loudness_shares_split_the_zone_and_skip_gaps)
{
    const float target = -14.0f;
    const auto at = [] (float lufs) {
        return framesWith (100, [lufs] (int, FrameStats& f) { f.shortTermLufs = lufs; });
    };

    const auto inside = history::analyseLoudness (at (target - 0.4f).data(), 100, target);
    CHECK (inside.have && inside.withinShare == 1.0f && inside.aboveShare == 0.0f && inside.belowShare == 0.0f && inside.level == Level::good);
    CHECK (history::analyseLoudness (at (target + history::kLoudnessZoneLu).data(), 100, target).withinShare == 1.0f); // the zone's edge is inside it
    const auto above = history::analyseLoudness (at (target + 2.0f).data(), 100, target);
    CHECK (above.have && above.aboveShare == 1.0f && above.level == Level::warn);
    const auto below = history::analyseLoudness (at (target - 2.0f).data(), 100, target);
    CHECK (below.have && below.belowShare == 1.0f && below.level == Level::warn);

    // Thirds: within, above and below, with the quarter that is silence left out of the shares (and out of the count).
    const auto mixed = framesWith (100, [target] (int i, FrameStats& f) {
        f.shortTermLufs = i % 4 == 0 ? target : i % 4 == 1 ? target + 4.0f : i % 4 == 2 ? target - 6.0f : kHistoryFloorDb;
    });
    const auto m = history::analyseLoudness (mixed.data(), 100, target);
    CHECK (m.have);
    CHECK_NEAR (m.withinShare, 1.0 / 3.0, 1e-6);
    CHECK_NEAR (m.aboveShare, 1.0 / 3.0, 1e-6);
    CHECK_NEAR (m.belowShare, 1.0 / 3.0, 1e-6);
    CHECK_NEAR (m.withinShare + m.aboveShare + m.belowShare, 1.0, 1e-6);
    CHECK (m.level == Level::warn); // two thirds of the measured time are outside the zone

    // A gap at the start (the first 3 s read as the floor) is not counted as time below the zone.
    const auto gap = framesWith (100, [target] (int i, FrameStats& f) { f.shortTermLufs = i < 30 ? kHistoryFloorDb : target; });
    CHECK_NEAR (history::analyseLoudness (gap.data(), 100, target).withinShare, 1.0, 1e-6);
    CHECK_NEAR (history::analyseLoudness (gap.data(), 100, target).belowShare, 0.0, 1e-6);

    // Digital silence and too little audio give no verdict at all.
    CHECK (!history::analyseLoudness (at (kHistoryFloorDb).data(), 100, target).have);
    CHECK (!history::analyseLoudness (at (target).data(), history::kMinFrames - 1, target).have);

    // Half the time 7 LU above the target: exactly half outside is not more than half, so the lamp turns on the spread alone.
    const auto spread = framesWith (100, [target] (int i, FrameStats& f) { f.shortTermLufs = i % 2 == 0 ? target : target + 7.0f; });
    const auto s = history::analyseLoudness (spread.data(), 100, target);
    CHECK (s.have && s.aboveShare == 0.5f && s.spreadLu > history::kLoudnessSpreadWarnLu && s.level == Level::warn);
}

// ---- audition (solo / mute) ---------------------------------------------------------------------------------------
namespace
{
// Runs `left` / `right` through an Audition with the given switches, in blocks, and returns the output.
struct Stereo
{
    std::vector<float> l, r;
};

Stereo audition (const Switches& sw, const std::vector<float>& l, const std::vector<float>& r, double fs = 48000.0, int block = 256)
{
    Audition a;
    a.prepare (fs);
    a.setSwitches (sw);
    Stereo out { l, r };
    for (size_t pos = 0; pos < l.size(); pos += static_cast<size_t> (block))
    {
        const int n = static_cast<int> (std::min<size_t> (static_cast<size_t> (block), l.size() - pos));
        a.process (out.l.data() + pos, out.r.data() + pos, n);
    }
    return out;
}

Switches solo (std::initializer_list<Source> s)
{
    Switches sw;
    for (auto x : s)
        sw.solo |= Switches::bit (x);
    return sw;
}
Switches mute (std::initializer_list<Source> s)
{
    Switches sw;
    for (auto x : s)
        sw.mute |= Switches::bit (x);
    return sw;
}

// Level of the second half of a signal (past the fade and the filters' settling) in dB.
double tailDb (const std::vector<float>& v) { return rmsDb (v, v.size() / 2, v.size()); }
} // namespace

TEST (audition_leaves_the_audio_bit_exact_when_nothing_is_engaged)
{
    const auto l = whiteNoise (20000, 1), r = whiteNoise (20000, 2);
    const auto out = audition ({}, l, r);
    CHECK (out.l == l && out.r == r);

    // ... and again after something was engaged and released.
    Audition a;
    a.prepare (48000.0);
    auto ll = l, rr = r;
    a.setSwitches (mute ({ Source::side, Source::bass }));
    a.process (ll.data(), rr.data(), 9000);
    a.setSwitches ({});
    a.process (ll.data() + 9000, rr.data() + 9000, 5000); // fades back
    ll = l;
    rr = r;
    a.process (ll.data(), rr.data(), 20000);
    CHECK (ll == l && rr == r);
}

TEST (audition_resolves_solo_and_mute_within_each_group)
{
    auto a = resolve ({});
    CHECK (a.untouched());
    a = resolve (mute ({ Source::side }));
    CHECK (a.mid && !a.side && a.left && a.right && a.bandsAll());
    a = resolve (solo ({ Source::side }));
    CHECK (!a.mid && a.side);
    a = resolve (solo ({ Source::mid, Source::side }));
    CHECK (a.mid && a.side);
    Switches both = solo ({ Source::mid });
    both.mute = Switches::bit (Source::mid);
    a = resolve (both);
    CHECK (!a.mid && !a.side); // soloed and muted: silent, and the solo still silences the rest of the group
    a = resolve (solo ({ Source::upperMid }));
    CHECK (!a.band[0] && !a.band[1] && !a.band[2] && !a.band[3] && a.band[4] && !a.band[5] && a.mid && a.left); // other groups are not touched
    a = resolve (mute ({ Source::sub, Source::high }));
    CHECK (!a.band[0] && a.band[1] && a.band[2] && a.band[3] && a.band[4] && !a.band[5]);
    CHECK (Switches::unpack (solo ({ Source::side, Source::high }).pack()) == solo ({ Source::side, Source::high }));
    CHECK (Switches::unpack (mute ({ Source::left }).pack()) == mute ({ Source::left }));
}

TEST (audition_plays_the_mid_and_side_signals)
{
    const double fs = 48000.0;
    const auto tone = sine (fs, 500, -12, 1.0), other = sine (fs, 1300, -12, 1.0);
    // L = M + S, R = M - S with M = a 500 Hz tone and S = a 1300 Hz tone.
    std::vector<float> l (tone.size()), r (tone.size());
    for (size_t i = 0; i < l.size(); ++i)
    {
        l[i] = tone[i] + other[i];
        r[i] = tone[i] - other[i];
    }
    const auto midOnly = audition (solo ({ Source::mid }), l, r);
    CHECK (midOnly.l.size() == l.size());
    for (size_t i = 24000; i < l.size(); i += 101)
    {
        CHECK_NEAR (midOnly.l[i], tone[i], 1.0e-5);
        CHECK_NEAR (midOnly.r[i], tone[i], 1.0e-5);
    }
    const auto sideOnly = audition (solo ({ Source::side }), l, r);
    const auto muteMid = audition (mute ({ Source::mid }), l, r);
    for (size_t i = 24000; i < l.size(); i += 997)
    {
        CHECK_NEAR (sideOnly.l[i], other[i], 1.0e-5);
        CHECK_NEAR (sideOnly.r[i], -other[i], 1.0e-5);
        CHECK_NEAR (muteMid.l[i], other[i], 1.0e-5);
    }
    const auto mono = audition (mute ({ Source::side }), l, r);
    for (size_t i = 24000; i < l.size(); i += 997)
    {
        CHECK_NEAR (mono.l[i], tone[i], 1.0e-5); // muting the side is the mono sum
        CHECK_NEAR (mono.r[i], tone[i], 1.0e-5);
    }
    // A mono signal has no side: soloing it is silence.
    const auto silent = audition (solo ({ Source::side }), tone, tone);
    CHECK (tailDb (silent.l) < -120.0 && tailDb (silent.r) < -120.0);
}

TEST (audition_solos_and_mutes_the_channels)
{
    const double fs = 48000.0;
    const auto a = sine (fs, 500, -12, 1.0), b = sine (fs, 1300, -12, 1.0);
    const auto soloL = audition (solo ({ Source::left }), a, b);
    const auto soloR = audition (solo ({ Source::right }), a, b);
    const auto muteL = audition (mute ({ Source::left }), a, b);
    const auto none = audition (mute ({ Source::left, Source::right }), a, b);
    const auto bothSoloed = audition (solo ({ Source::left, Source::right }), a, b);
    for (size_t i = 24000; i < a.size(); i += 997)
    {
        CHECK_NEAR (soloL.l[i], a[i], 1.0e-6); // a soloed channel is played on both sides
        CHECK_NEAR (soloL.r[i], a[i], 1.0e-6);
        CHECK_NEAR (soloR.l[i], b[i], 1.0e-6);
        CHECK_NEAR (soloR.r[i], b[i], 1.0e-6);
        CHECK_NEAR (muteL.l[i], 0.0, 1.0e-6); // a muted one is silent where it was
        CHECK_NEAR (muteL.r[i], b[i], 1.0e-6);
        CHECK_NEAR (bothSoloed.l[i], a[i], 1.0e-6);
        CHECK_NEAR (bothSoloed.r[i], b[i], 1.0e-6);
    }
    CHECK (tailDb (none.l) < -120.0 && tailDb (none.r) < -120.0);
    Switches soloAndMute = solo ({ Source::left });
    soloAndMute.mute = Switches::bit (Source::left);
    const auto silent = audition (soloAndMute, a, b);
    CHECK (tailDb (silent.l) < -120.0 && tailDb (silent.r) < -120.0);
}

TEST (audition_isolates_the_energy_ranges)
{
    const double fs = 48000.0;
    // A tone in the middle of each range, in octaves: 35 Hz, 122 Hz, 354 Hz, 1 kHz, 3.5 kHz, 11 kHz.
    double tones[kNumAuditionRanges];
    for (int b = 0; b < kNumAuditionRanges; ++b)
        tones[b] = std::sqrt (kAuditionRanges[b].loHz * kAuditionRanges[b].hiHz);
    for (int soloed = 0; soloed < kNumAuditionRanges; ++soloed)
        for (int t = 0; t < kNumAuditionRanges; ++t)
        {
            const auto x = sine (fs, tones[t], -12, 1.0);
            const auto out = audition (solo ({ static_cast<Source> (kFirstBandSource + soloed) }), x, x);
            const double dB = tailDb (out.l) - tailDb (x);
            if (t == soloed)
                CHECK_NEAR (dB, soloed == 2 ? -3.9 : -0.9, soloed == 2 ? 0.7 : 0.9); // the crossovers' skirts reach into each band (a 2-octave band's middle is about 1 dB down); LOW-MID is one octave wide, so its middle is 1.9 dB down at each crossover
            else
                CHECK (dB < (std::abs (t - soloed) == 1 ? -12.0 : -18.0)); // 4th-order crossovers: neighbours that are an octave apart are at least 12 dB down
        }
}

TEST (audition_muting_a_range_removes_only_that_range)
{
    const double fs = 48000.0;
    // Muting SUB and HIGH leaves the middle four ranges intact (flat magnitude through the crossovers and their all-passes).
    // (A 4th-order crossover is 0.5 dB down half an octave from its corner; the tones are at least that far in.)
    for (double hz : { 200.0, 300.0, 500.0, 2000.0, 3000.0 })
    {
        const auto x = sine (fs, hz, -12, 1.0);
        const auto out = audition (mute ({ Source::sub, Source::high }), x, x);
        CHECK_NEAR (tailDb (out.l) - tailDb (x), 0.0, 0.8);
    }
    // The six ranges add back up to a flat-magnitude signal: at each corner, where the neighbours overlap most.
    for (int corner = 0; corner < kNumAuditionRanges - 1; ++corner)
    {
        const double hz = Audition::crossoverHz (corner);
        const auto x = sine (fs, hz, -12, 1.0);
        std::vector<float> sum (x.size(), 0.0f);
        for (int r = 0; r < kNumAuditionRanges; ++r)
        {
            const auto part = audition (solo ({ static_cast<Source> (kFirstBandSource + r) }), x, x);
            for (size_t i = 0; i < sum.size(); ++i)
                sum[i] += part.l[i];
        }
        CHECK_NEAR (tailDb (sum) - tailDb (x), 0.0, 0.3);
    }
    // Muting one range leaves a noise signal's other ranges at the same level: the total loses just what that range held.
    const auto noise = whiteNoise (96000, 5);
    const auto out = audition (mute ({ Source::high }), noise, noise);
    // White noise is flat to 24 kHz, so what is left is the 4th-order low-pass at 6 kHz: 5 / 24 of the power (the integral of
    // 1 / (1 + x^4)^2 is 0.833 corner-frequencies wide), i.e. 6.8 dB down.
    const double lost = tailDb (noise) - tailDb (out.l);
    CHECK_NEAR (lost, 6.8, 0.4);
}

TEST (audition_fades_without_clicks)
{
    const double fs = 48000.0;
    const auto x = sine (fs, 100, -6, 1.0);
    for (const auto& sw : { mute ({ Source::mid, Source::side }), solo ({ Source::side }), mute ({ Source::bass }), mute ({ Source::left }) })
    {
        const auto out = audition (sw, x, x, fs, 480);
        double maxStep = 0.0;
        for (size_t i = 1; i < out.l.size(); ++i)
            maxStep = std::max (maxStep, static_cast<double> (std::abs (out.l[i] - out.l[i - 1])));
        // The input's own steepest step is 2 pi 100 / 48000 * 0.5 = 0.0065; the fade adds at most 1 / 480 of the level per sample.
        CHECK (maxStep < 0.012);
    }
}

TEST (audition_follows_the_switches_in_both_directions)
{
    const double fs = 48000.0;
    Audition a;
    a.prepare (fs);
    const auto x = sine (fs, 500, -12, 1.0);
    auto run = [&] (const Switches& sw) {
        a.setSwitches (sw);
        auto l = x, r = x;
        a.process (l.data(), r.data(), static_cast<int> (l.size()));
        return l;
    };
    CHECK (tailDb (run (solo ({ Source::side }))) < -120.0);
    CHECK_NEAR (tailDb (run ({})), tailDb (x), 1.0e-6);
    CHECK (tailDb (run (mute ({ Source::lowMid }))) < tailDb (x) - 0.5); // 500 Hz is the LOW-MID / MIDRANGE corner: half of it goes
    CHECK_NEAR (tailDb (run ({})), tailDb (x), 0.01);
    const auto k = sine (fs, 1000, -12, 1.0); // the middle of MIDRANGE
    a.setSwitches (mute ({ Source::midrange }));
    auto kl = k, kr = k;
    a.process (kl.data(), kr.data(), static_cast<int> (kl.size()));
    CHECK (tailDb (kl) < tailDb (k) - 18.0);
}

// ---- loudness monitor --------------------------------------------------------------------------------------------
TEST (loudness_monitor_reads_the_reference_sine_and_resets)
{
    const double fs = 48000.0;
    LoudnessMonitor m;
    m.prepare (fs);
    CHECK (!m.hasData());
    const auto s = sine (fs, 997, -20, 10.0);
    m.process (s.data(), s.data(), 48000);
    CHECK (!m.hasData()); // 1 s is not enough yet
    m.process (s.data(), s.data(), 48000 * 4);
    CHECK (m.hasData());
    CHECK_NEAR (m.integrated(), -20.0, 0.15);
    CHECK_NEAR (m.shortTerm(), -20.0, 0.15);
    CHECK_NEAR (m.maxShortTerm(), -20.0, 0.15);
    CHECK_NEAR (m.seconds(), 5.0, 1.0e-6);

    m.requestReset();
    CHECK (!m.hasData()); // a pending reset counts at once
    m.process (s.data(), s.data(), 480);
    CHECK_NEAR (m.seconds(), 0.01, 1.0e-6);
    CHECK (m.integrated() < -100.0f);
}

TEST (loudness_monitor_tracks_the_loudest_section)
{
    const double fs = 48000.0;
    LoudnessMonitor m;
    m.prepare (fs);
    const auto loud = sine (fs, 997, -12, 6.0), quiet = sine (fs, 997, -30, 6.0);
    m.process (loud.data(), loud.data(), static_cast<int> (loud.size()));
    m.process (quiet.data(), quiet.data(), static_cast<int> (quiet.size()));
    CHECK_NEAR (m.maxShortTerm(), -12.0, 0.2);
    CHECK (m.shortTerm() < -29.0f); // the last 3 s are the quiet part
    CHECK (m.integrated() > -14.0f); // the relative gate drops the quiet part from the integrated value
}

TEST (loudness_monitor_recovers_from_non_finite_samples)
{
    const double fs = 48000.0;
    LoudnessMonitor m;
    m.prepare (fs);
    const auto first = sine (fs, 997, -20, 5.0), second = sine (fs, 997, -10, 10.0);
    m.process (first.data(), first.data(), static_cast<int> (first.size()));
    const float before = m.integrated();
    CHECK_NEAR (before, -20.0, 0.2);

    // A burst of NaN and inf, as a host hands over on a glitch, must not freeze the meter: a NaN in the K-weighting
    // filters would stay there for good, leaving the short-term value NaN and the integrated one stuck.
    std::vector<float> bad (480, std::nanf (""));
    for (size_t i = 0; i < bad.size(); i += 2)
        bad[i] = std::numeric_limits<float>::infinity();
    m.process (bad.data(), bad.data(), static_cast<int> (bad.size()));
    m.process (second.data(), second.data(), static_cast<int> (second.size()));
    CHECK (m.hasData());
    CHECK (std::isfinite (m.shortTerm()));
    CHECK_NEAR (m.shortTerm(), -10.0, 0.3);
    CHECK (m.integrated() > before + 3.0f); // follows the louder passage that came after
}

TEST (loudness_monitor_reads_as_cleared_while_a_reset_is_pending)
{
    const double fs = 48000.0;
    LoudnessMonitor m;
    m.prepare (fs);
    const auto tone = sine (fs, 997, -14, 6.0);
    m.process (tone.data(), tone.data(), static_cast<int> (tone.size()));
    CHECK (m.hasData() && m.seconds() > 5.0 && m.maxShortTerm() > -20.0f);

    // No audio flows (a stopped host), yet every reader must already see the cleared meter, not the old programme: the
    // master plan counts these seconds, and a plan built on stale ones next to a cleared CLIPPING cell is the "stuck" UI.
    m.requestReset();
    CHECK (!m.hasData());
    CHECK (m.seconds() == 0.0);
    CHECK (m.integrated() <= LoudnessMeter::kSilence && m.shortTerm() <= LoudnessMeter::kSilence && m.maxShortTerm() <= LoudnessMeter::kSilence);

    m.process (tone.data(), tone.data(), 64);
    CHECK (m.seconds() > 0.0 && m.seconds() < 0.1);
}

// ---- mono sum and block dynamics ---------------------------------------------------------------------------------
TEST (mono_sum_of_identical_channels_reads_as_stereo)
{
    const double fs = 48000.0;
    const auto x = sine (fs, 997, -20.0, 8.0);
    std::vector<float> m (x.size());
    for (size_t i = 0; i < x.size(); ++i)
        m[i] = 0.5f * (x[i] + x[i]); // (L + R) / 2 with L = R
    LoudnessMonitor stereo, mono;
    stereo.prepare (fs);
    mono.prepare (fs);
    stereo.process (x.data(), x.data(), static_cast<int> (x.size()));
    mono.process (m.data(), m.data(), static_cast<int> (m.size()));
    const auto c = monoloud::compare (stereo.integrated(), stereo.hasData(), mono.integrated(), mono.hasData());
    CHECK (c.have && !c.monoSilent && !c.worthALook);
    CHECK_NEAR (c.deltaLu, 0.0, 1.0e-4);
}

TEST (mono_sum_of_uncorrelated_channels_reads_three_db_lower_which_is_not_a_fault)
{
    // Two different tones, equal level, uncorrelated: a mono sum keeps half their power, so it reads about 3 dB under the stereo
    // programme. That is the baseline every wide master has, so it is not worth a look.
    const double fs = 48000.0;
    const auto l = sine (fs, 997, -20.0, 8.0), r = sine (fs, 1543, -20.0, 8.0);
    std::vector<float> m (l.size());
    for (size_t i = 0; i < l.size(); ++i)
        m[i] = 0.5f * (l[i] + r[i]);
    LoudnessMonitor stereo, mono;
    stereo.prepare (fs);
    mono.prepare (fs);
    stereo.process (l.data(), r.data(), static_cast<int> (l.size()));
    mono.process (m.data(), m.data(), static_cast<int> (m.size()));
    const auto c = monoloud::compare (stereo.integrated(), stereo.hasData(), mono.integrated(), mono.hasData());
    CHECK (c.have && !c.worthALook);
    CHECK_NEAR (c.deltaLu, -monoloud::kUncorrelatedLossDb, 0.1);
}

TEST (mono_sum_of_one_sided_signal_reads_three_db_lower)
{
    // Left only: the stereo programme is the tone's power; the mono sum puts half of it on each side, so it reads 3 dB less,
    // the same baseline as uncorrelated channels: not worth a look by itself.
    const double fs = 48000.0;
    const auto l = sine (fs, 997, -20.0, 8.0);
    const std::vector<float> r (l.size(), 0.0f);
    std::vector<float> m (l.size());
    for (size_t i = 0; i < l.size(); ++i)
        m[i] = 0.5f * (l[i] + r[i]);
    LoudnessMonitor stereo, mono;
    stereo.prepare (fs);
    mono.prepare (fs);
    stereo.process (l.data(), r.data(), static_cast<int> (l.size()));
    mono.process (m.data(), m.data(), static_cast<int> (m.size()));
    const auto c = monoloud::compare (stereo.integrated(), stereo.hasData(), mono.integrated(), mono.hasData());
    CHECK (c.have && !c.monoSilent && !c.worthALook);
    CHECK_NEAR (c.deltaLu, -3.01, 0.1);
}

TEST (mono_sum_losing_more_than_uncorrelated_channels_is_worth_a_look)
{
    // L = s, R = -0.5 s: the stereo programme is 1.25 of the tone's power, the mono sum (0.25 s on both sides) 0.125: 10 dB less.
    const double fs = 48000.0;
    const auto l = sine (fs, 997, -20.0, 8.0);
    std::vector<float> r (l.size()), m (l.size());
    for (size_t i = 0; i < l.size(); ++i)
    {
        r[i] = -0.5f * l[i];
        m[i] = 0.5f * (l[i] + r[i]);
    }
    LoudnessMonitor stereo, mono;
    stereo.prepare (fs);
    mono.prepare (fs);
    stereo.process (l.data(), r.data(), static_cast<int> (l.size()));
    mono.process (m.data(), m.data(), static_cast<int> (m.size()));
    const auto c = monoloud::compare (stereo.integrated(), stereo.hasData(), mono.integrated(), mono.seconds() >= LoudnessMonitor::kMinSeconds);
    CHECK (c.have && !c.monoSilent && c.worthALook);
    CHECK_NEAR (c.deltaLu, -10.0, 0.1);
}

TEST (mono_sum_of_out_of_phase_channels_is_silent_and_worth_a_look)
{
    const double fs = 48000.0;
    const auto l = sine (fs, 997, -20.0, 8.0);
    std::vector<float> r (l.size()), m (l.size());
    for (size_t i = 0; i < l.size(); ++i)
    {
        r[i] = -l[i];
        m[i] = 0.5f * (l[i] + r[i]); // exactly zero
    }
    LoudnessMonitor stereo, mono;
    stereo.prepare (fs);
    mono.prepare (fs);
    stereo.process (l.data(), r.data(), static_cast<int> (l.size()));
    mono.process (m.data(), m.data(), static_cast<int> (m.size()));
    const auto c = monoloud::compare (stereo.integrated(), stereo.hasData(), mono.integrated(), mono.seconds() >= LoudnessMonitor::kMinSeconds);
    CHECK (c.have && c.monoSilent && c.worthALook);
    CHECK (monoloud::compare (-14.0f, true, -14.5f, true).have);
    CHECK (!monoloud::compare (-14.0f, true, -14.5f, true).worthALook);     // half an LU: not worth a look
    CHECK (!monoloud::compare (-14.0f, true, -17.5f, true).worthALook);     // 3.5 LU: the uncorrelated baseline, not worth a look
    CHECK (monoloud::compare (-14.0f, true, -18.2f, true).worthALook);      // 4.2 LU: 1.2 LU beyond the baseline, worth a look
    CHECK (!monoloud::compare (-14.0f, true, -15.2f, false).have);          // the mono sum not measured yet
    CHECK (!monoloud::compare (LoudnessMeter::kSilence, true, -14.0f, true).have); // silent stereo: nothing to compare

    // A reset clears the comparison: the stereo meter is cleared while the reset is pending.
    stereo.requestReset();
    CHECK (!monoloud::compare (stereo.integrated(), stereo.hasData(), mono.integrated(), mono.seconds() >= LoudnessMonitor::kMinSeconds).have);
}

TEST (block_dynamics_of_a_steady_sine_is_its_crest_factor)
{
    const double fs = 48000.0;
    const auto s = sine (fs, 997, -20.0, 30.0); // ten complete blocks
    LoudnessMonitor m;
    m.prepare (fs);
    m.process (s.data(), s.data(), static_cast<int> (s.size()));
    CHECK (m.hasBlockDynamics());
    CHECK_NEAR (m.blockDynamicsDb(), 3.01, 0.1); // a sine's peak over its RMS
}

TEST (block_dynamics_are_bigger_for_loud_peaky_blocks_than_for_a_steady_tone)
{
    const double fs = 48000.0;
    const size_t block = static_cast<size_t> (blockdynamics::kBlockSeconds * fs);
    const auto quiet = sine (fs, 997, -40.0, blockdynamics::kBlockSeconds);
    std::vector<float> s;
    for (int b = 0; b < 10; ++b)
    {
        if (b % 2 == 0) // loud and peaky: one impulse at 0.8 every 240 samples
            for (size_t i = 0; i < block; ++i)
                s.push_back (i % 240 == 0 ? 0.8f : 0.0f);
        else
            s.insert (s.end(), quiet.begin(), quiet.end());
    }
    LoudnessMonitor m;
    m.prepare (fs);
    m.process (s.data(), s.data(), static_cast<int> (s.size()));
    CHECK (m.hasBlockDynamics());
    CHECK (m.blockDynamicsDb() > blockdynamics::kDynamicDb); // the two loudest of ten blocks are the peaky ones
}

TEST (block_dynamics_needs_enough_non_silent_blocks_and_reset_clears_them)
{
    const double fs = 48000.0;
    const auto s = sine (fs, 997, -20.0, 12.0); // four blocks: too few
    LoudnessMonitor m;
    m.prepare (fs);
    m.process (s.data(), s.data(), static_cast<int> (s.size()));
    CHECK (!m.hasBlockDynamics());
    const auto more = sine (fs, 997, -20.0, 3.0); // the fifth
    m.process (more.data(), more.data(), static_cast<int> (more.size()));
    CHECK (m.hasBlockDynamics());

    m.requestReset();
    CHECK (!m.hasBlockDynamics()); // a pending reset reads as cleared at once
    m.process (s.data(), s.data(), static_cast<int> (s.size())); // four more blocks: the old five must be gone
    CHECK (!m.hasBlockDynamics());

    const std::vector<float> silence (static_cast<size_t> (fs * 30.0), 0.0f);
    m.requestReset();
    m.process (silence.data(), silence.data(), static_cast<int> (silence.size()));
    CHECK (!m.hasBlockDynamics()); // digital silence is not a block
}

TEST (block_dynamics_histogram_matches_a_sort_of_the_blocks)
{
    // Blocks whose RMS levels sit a whole bin apart (0.37 dB), so the histogram holds each one exactly and the sort is the
    // reference: sort by RMS, keep the loudest fraction (at least one), and take the mean peak minus the mean RMS.
    blockdynamics::Histogram h;
    std::vector<std::pair<float, float>> blocks; // RMS, peak
    for (int i = 0; i < 37; ++i)
    {
        const float rms = -40.0f + 0.37f * static_cast<float> (i);
        const float peak = rms + 3.0f + 0.5f * static_cast<float> (i % 7);
        blocks.emplace_back (rms, peak);
        h.add (rms, peak);
    }
    auto reference = [] (std::vector<std::pair<float, float>> b) {
        std::sort (b.begin(), b.end(), [] (const auto& a, const auto& c) { return a.first > c.first; });
        const int k = std::max (1, static_cast<int> (std::ceil (blockdynamics::kLoudestFraction * static_cast<double> (b.size()))));
        double p = 0.0, r = 0.0;
        for (int i = 0; i < k; ++i)
        {
            p += b[static_cast<size_t> (i)].second;
            r += b[static_cast<size_t> (i)].first;
        }
        return (p - r) / k;
    };
    float v = 0.0f;
    CHECK (h.count() == 37 && h.value (v));
    CHECK_NEAR (v, reference (blocks), 1.0e-3);

    blockdynamics::Histogram five;
    std::vector<std::pair<float, float>> few (blocks.begin(), blocks.begin() + 5);
    for (const auto& b : few)
        five.add (b.first, b.second);
    CHECK (five.value (v));
    CHECK_NEAR (v, reference (few), 1.0e-3); // one block: the loudest

    blockdynamics::Histogram four;
    for (size_t i = 0; i < 4; ++i)
        four.add (blocks[i].first, blocks[i].second);
    CHECK (!four.value (v));
}

// ---- master advisor ----------------------------------------------------------------------------------------------
namespace
{
// A programme that measures clean everywhere: mono-safe, no clips, at the delivery loudness.
MasterInputs cleanMaster()
{
    MasterInputs in;
    in.analysedSeconds = 120.0;
    in.haveLoudness = true;
    in.integratedLufs = -14.0f;
    in.clip.have = true;
    in.clip.truePeakDb = -1.5f;
    in.clip.samplePeakDb = -1.8f;
    in.translation.haveFold = true;
    in.haveCrest = true;
    in.lowCrestDb = 8.0f;
    return in;
}

const Advice* find (const MasterAdvice& a, Topic t)
{
    for (const auto& i : a.items)
        if (i.topic == t)
            return &i;
    return nullptr;
}

// The item about `t` for these inputs. Valid until the next call (the advice lives in a static).
const Advice* pick (const MasterInputs& in, Topic t)
{
    static MasterAdvice last;
    last = advise (in);
    return find (last, t);
}
} // namespace

TEST (advisor_has_nothing_to_say_about_a_clean_master)
{
    const auto a = advise (cleanMaster());
    CHECK (!a.measuring);
    CHECK (a.items.empty() && a.level() == Level::good);
    CHECK (a.checks >= 5 && a.passed == a.checks);
}

TEST (advisor_waits_for_enough_audio_but_still_reports_clipping)
{
    auto in = cleanMaster();
    in.analysedSeconds = 5.0;
    in.clip.clipEvents = 12;
    in.integratedLufs = -6.0f; // would be a loudness item
    in.lowCrestDb = 2.0f;
    const auto a = advise (in);
    CHECK (a.measuring);
    CHECK (a.items.size() == 1 && a.items[0].topic == Topic::clipping && a.items[0].level == Level::bad);
}

TEST (advisor_names_the_ceiling_move_for_clipping_and_hot_peaks)
{
    auto in = cleanMaster();
    in.clip.truePeakDb = 0.4f;
    in.clip.clipEvents = 30;
    auto* clip = pick (in, Topic::clipping);
    CHECK (clip != nullptr && clip->level == Level::bad && clip->headline.find ("lower the ceiling 1.4 dB") != std::string::npos);

    in.clip.clipEvents = 0;
    in.clip.truePeakDb = -0.4f; // 0.6 dB over the -1 dBTP ceiling
    clip = pick (in, Topic::clipping);
    CHECK (clip != nullptr && clip->level == Level::warn && clip->headline.find ("by 0.6 dB") != std::string::npos);

    in.clip.truePeakDb = -1.0f;
    CHECK (pick (in, Topic::clipping) == nullptr);

    in.clip.clipEvents = 5; // flat tops under the ceiling: nothing to lower, the clipper has to ease off
    in.clip.truePeakDb = -1.2f;
    clip = pick (in, Topic::clipping);
    CHECK (clip != nullptr && clip->level == Level::bad && clip->headline.find ("ease the clipper or limiter drive until") != std::string::npos);
}

TEST (advisor_compares_loudness_with_the_delivery_target)
{
    auto in = cleanMaster();
    in.integratedLufs = -8.0f; // 6 LU over a -14 LUFS target
    in.clip.truePeakDb = -1.0f;
    auto* l = pick (in, Topic::loudness);
    CHECK (l != nullptr && l->level == Level::bad);
    CHECK (l != nullptr && l->headline.rfind ("Take about 6.0 dB off", 0) == 0);
    CHECK (l != nullptr && l->why.find ("Streaming services") != std::string::npos);

    in.targetLufs = -9.0f; // a loud release: -8 LUFS is 1 LU over, fine
    in.deliveryName = "Loud";
    CHECK (pick (in, Topic::loudness) == nullptr);

    in.targetLufs = -14.0f;
    in.integratedLufs = -19.0f; // 5 LU under, with 5.5 dB of peak headroom... 4 dB of it is needed
    in.clip.truePeakDb = -7.0f;
    l = pick (in, Topic::loudness);
    CHECK (l != nullptr && l->level == Level::bad && l->headline.rfind ("Raise the level about 5.0 dB", 0) == 0);
    CHECK (l != nullptr && l->why.find ("plain gain") != std::string::npos);

    in.integratedLufs = -15.0f; // within 2 LU
    in.clip.truePeakDb = -1.5f;
    CHECK (pick (in, Topic::loudness) == nullptr);
}

TEST (advisor_hands_the_ceiling_and_the_gain_to_a_limiter)
{
    // Too loud: the gain to take off is the distance to the target, and no ceiling is named (the peaks are fine).
    auto in = cleanMaster();
    in.integratedLufs = -8.0f;
    in.clip.truePeakDb = -1.0f;
    auto* l = pick (in, Topic::loudness);
    CHECK (l != nullptr && l->canCopy() && l->limiter.changesGain && !l->limiter.setsCeiling && l->moves.empty());
    CHECK (l != nullptr && std::abs (l->limiter.gainChangeDb + 6.0f) < 1e-4f);

    // Too quiet: the same amount the headline says, upwards.
    in.integratedLufs = -19.0f;
    in.clip.truePeakDb = -7.0f;
    l = pick (in, Topic::loudness);
    CHECK (l != nullptr && l->limiter.changesGain && std::abs (l->limiter.gainChangeDb - 5.0f) < 1e-4f);

    // A peak over the ceiling, with or without flat tops: the ceiling is -1 dBTP, the limit the headline names, and no gain change.
    in = cleanMaster();
    in.clip.truePeakDb = -0.4f;
    auto* c = pick (in, Topic::clipping);
    CHECK (c != nullptr && c->limiter.setsCeiling && !c->limiter.changesGain && std::abs (c->limiter.ceilingDb - history::clip::kTruePeakWarnDb) < 1e-6f);
    in.clip.clipEvents = 30;
    in.clip.truePeakDb = 0.4f;
    c = pick (in, Topic::clipping);
    CHECK (c != nullptr && c->limiter.setsCeiling && std::abs (c->limiter.ceilingDb - history::clip::kTruePeakWarnDb) < 1e-6f);

    // Flat tops under the ceiling: there is no ceiling to lower, so nothing to copy.
    in.clip.truePeakDb = -1.2f;
    c = pick (in, Topic::clipping);
    CHECK (c != nullptr && !c->canCopy());

    // Items that are neither: nothing to copy to a limiter.
    in = cleanMaster();
    in.lowCrestDb = 2.0f;
    for (const auto& item : advise (in).items)
        CHECK (item.topic == Topic::clipping || item.topic == Topic::loudness || !item.limiter.active());
}

TEST (the_true_peak_ceiling_is_the_users)
{
    // The default is the old -1 dBTP: a peak at -2 is fine, one at -0.4 is a warning.
    auto in = cleanMaster();
    in.clip.truePeakDb = -2.0f;
    CHECK (pick (in, Topic::clipping) == nullptr);

    // A ceiling of -3: the same -2 dBTP is over it, the headline names the new ceiling and the limiter is handed it.
    in.truePeakCeilingDb = -3.0f;
    const auto* c = pick (in, Topic::clipping);
    CHECK (c != nullptr && c->level == Level::warn && c->headline.find ("-3.0 dBTP") != std::string::npos);
    CHECK (c != nullptr && c->limiter.setsCeiling && std::abs (c->limiter.ceilingDb + 3.0f) < 1e-6f);
    CHECK (history::clip::level (-2.0f, 0, 0, -3.0f) == Level::warn && history::clip::level (-2.0f, 0, 0) == Level::good);
    CHECK (history::clip::level (0.5f, 0, 0, -3.0f) == Level::bad); // over 0 dBTP is bad whatever the ceiling
    CHECK (history::clip::level (-0.5f, 0, 0, 0.0f) == Level::good && history::clip::level (0.2f, 0, 0, 0.0f) == Level::bad);

    // The peaks graph's verdict uses it too.
    std::vector<FrameStats> frames (static_cast<size_t> (history::kMinFrames + 2));
    for (auto& f : frames)
        f.truePeakDb = f.samplePeakDb = -2.0f;
    CHECK (history::analysePeaks (frames.data(), static_cast<int> (frames.size())).level == Level::good);
    CHECK (history::analysePeaks (frames.data(), static_cast<int> (frames.size()), -3.0f).level == Level::warn);

    // "Raise the level" counts its room against the user's ceiling.
    in = cleanMaster();
    in.integratedLufs = -19.0f;
    in.clip.truePeakDb = -7.0f;
    in.truePeakCeilingDb = -6.0f;
    const auto* q = pick (in, Topic::loudness);
    CHECK (q != nullptr && q->why.find ("Only 1.0 dB fits under -6.0 dBTP") != std::string::npos);
}

TEST (the_plan_is_copied_as_text)
{
    auto in = cleanMaster();
    in.clip.clipEvents = 30;
    in.clip.truePeakDb = -0.4f;
    in.integratedLufs = -8.0f;
    const auto advice = advise (in);
    const auto text = planAsText (in, advice);
    CHECK (text.rfind ("Themis master plan\n", 0) == 0);
    CHECK (text.find ("true-peak ceiling -1.0 dBTP") != std::string::npos && text.find ("-8.0 LUFS integrated") != std::string::npos);
    CHECK (text.find ("1. [FIX] " + advice.items.front().headline) != std::string::npos);
    CHECK (text.find ("2. [") != std::string::npos);
    CHECK (text.find (advice.items.front().why) != std::string::npos);
    auto quiet = cleanMaster();
    CHECK (planAsText (quiet, advise (quiet)).find ("Status: ready") != std::string::npos);
    quiet.analysedSeconds = 1.0;
    CHECK (planAsText (quiet, advise (quiet)).find ("still measuring") != std::string::npos);
}

using namespace events;

static Reading reading (double seconds, float truePeakDb = -20.0f, float shortTermLufs = -20.0f)
{
    Reading r;
    r.seconds = seconds;
    r.truePeakDb = truePeakDb;
    r.ceilingDb = -1.0f;
    r.haveLoudness = true;
    r.shortTermLufs = shortTermLufs;
    r.targetLufs = -14.0f;
    return r;
}

TEST (event_log_keeps_the_first_entries_and_counts_the_rest)
{
    EventLog log;
    for (size_t i = 0; i < kCapacity + 6; ++i)
        log.add ({ static_cast<double> (i), Kind::clip, 0.0f });
    CHECK (log.entries().size() == kCapacity);
    CHECK (log.overflowCount() == 6);
    CHECK (log.entries().front().seconds == 0.0 && log.entries().back().seconds == static_cast<double> (kCapacity - 1));
    log.clear();
    CHECK (log.entries().empty() && log.overflowCount() == 0);
}

TEST (event_log_logs_the_first_clip_once)
{
    EventLog log;
    Reading r = reading (1.0);
    log.observe (r);
    CHECK (log.entries().empty());
    r = reading (1.2);
    r.clipped = true;
    r.truePeakDb = -1.5f; // under the ceiling, so only the clip is logged
    log.observe (r);
    log.observe (r);
    r.seconds = 9.0;
    log.observe (r);
    CHECK (log.entries().size() == 1);
    CHECK (log.entries()[0].kind == Kind::clip && log.entries()[0].seconds == 1.2 && log.entries()[0].valueDb == -1.5f);
    log.clear();
    log.observe (r); // a reset re-arms the rule
    CHECK (log.entries().size() == 1);
}

TEST (event_log_logs_a_true_peak_above_the_ceiling_only_when_it_rises)
{
    EventLog log;
    log.observe (reading (2.0, -1.5f)); // under the ceiling (-1 dBTP)
    CHECK (log.entries().empty());
    log.observe (reading (3.0, -0.9f)); // the first one above it
    CHECK (log.entries().size() == 1 && log.entries()[0].kind == Kind::truePeak);
    log.observe (reading (4.0, -0.7f)); // rose only 0.2 dB
    CHECK (log.entries().size() == 1);
    const float third = -0.9f + kPeakStepDb; // exactly one step above the logged peak: logged
    log.observe (reading (5.0, third));
    CHECK (log.entries().size() == 2 && log.entries()[1].seconds == 5.0 && log.entries()[1].valueDb == third);
}

TEST (event_log_logs_a_loudness_excursion_once_it_has_held)
{
    EventLog log;
    const float above = excursionLevelLufs (-14.0f) + 0.5f; // 2 LU over the target, just past the zone's edge
    log.observe (reading (10.0, -20.0f, above));
    log.observe (reading (11.0, -20.0f, above));
    CHECK (log.entries().empty());
    log.observe (reading (10.0 + kExcursionHoldSeconds - 0.1, -20.0f, above));
    CHECK (log.entries().empty());
    log.observe (reading (10.0 + kExcursionHoldSeconds, -20.0f, above));
    CHECK (log.entries().size() == 1 && log.entries()[0].kind == Kind::loudness);
    CHECK (log.entries()[0].seconds == 10.0 && log.entries()[0].valueDb == above);
    log.observe (reading (20.0, -20.0f, above));
    log.observe (reading (21.0, -20.0f, -20.0f));
    log.observe (reading (22.0, -20.0f, above));
    log.observe (reading (23.0, -20.0f, above));
    CHECK (log.entries().size() == 1);
    Reading silent = reading (30.0, -20.0f, above);
    silent.haveLoudness = false;
    log.observe (silent);
    CHECK (log.entries().size() == 1);
}

TEST (event_log_reading_the_same_thing_twice_adds_nothing)
{
    EventLog log;
    Reading r = reading (4.0, -0.2f, excursionLevelLufs (-14.0f) + 1.0f);
    r.clipped = true;
    for (int i = 0; i < 5; ++i)
    {
        log.observe (r);
        r.seconds += 0.5;
    }
    // clip once, peak once, the excursion is pending until its hold passes (2.0 s of readings here: not yet)
    CHECK (log.entries().size() == 2);
}

TEST (the_report_adds_the_readings_and_the_event_log)
{
    auto in = cleanMaster();
    in.maxShortTermLufs = -10.5f;
    in.loudnessRangeLu = 6.25f;
    in.clip.clipEvents = 12;
    in.clip.clipSamples = 60;
    in.clip.overSamples = 3;
    in.clip.truePeakLeftDb = -1.6f;
    in.clip.truePeakRightDb = -2.1f;
    in.haveBlockDynamics = true;
    in.blockDynamicsDb = 9.5f;
    in.mono.have = true;
    in.mono.monoLufs = -15.0f;
    in.mono.deltaLu = -1.0f;
    in.havePhase = true;
    in.phase.have = true;
    in.phase.flaggedBands = 2;
    in.phase.worstBand = 30;
    in.phase.worstLossDb = 7.5f;
    in.translation.monoLossDb = 1.25f;
    in.translation.lowMonoLossDb = 2.0f;
    in.translation.worstBand = 40;
    in.translation.worstBandLossDb = 4.0f;
    const auto advice = advise (in);
    EventLog log;
    Reading clip = reading (12.5, -0.5f);
    clip.clipped = true;
    log.observe (clip);
    Reading loud = reading (40.0, -0.5f, excursionLevelLufs (-14.0f) + 1.0f);
    log.observe (loud);
    loud.seconds = 43.0;
    log.observe (loud);
    for (int i = 0; i < 70; ++i)
        log.add ({ 50.0 + i, Kind::truePeak, -0.3f });
    const auto text = reportAsText (in, advice, log);
    CHECK (text.rfind (planAsText (in, advice), 0) == 0);
    CHECK (text.find ("Integrated loudness -14.0 LUFS, +0.0 LU against Streaming (-14 LUFS); short-term maximum -10.5 LUFS") != std::string::npos);
    CHECK (text.find ("Loudness range (LRA) 6.2 LU") != std::string::npos);
    CHECK (text.find ("True peak -1.5 dBTP (left -1.6, right -2.1) against the ceiling -1.0 dBTP") != std::string::npos);
    CHECK (text.find ("Clips: 12 flat-topped clips (60 samples), 3 samples at 0 dBFS") != std::string::npos);
    CHECK (text.find ("Block dynamics 9.5 dB") != std::string::npos);
    CHECK (text.find ("Mono sum (L + R) / 2 integrated -15.0 LUFS, -1.0 LU") != std::string::npos);
    CHECK (text.find ("Phase check: 2 band(s) cancel in a mono sum") != std::string::npos);
    CHECK (text.find ("Mono fold worst band " + hzText (BandGrid::centreHz (40)) + ", -4.0 dB") != std::string::npos);
    CHECK (text.find ("  0:12.5  CLIP") != std::string::npos);
    CHECK (text.find ("  0:40.0  LOUD") != std::string::npos);
    CHECK (log.overflowCount() > 0 && text.find ("  and " + std::to_string (log.overflowCount()) + " more") != std::string::npos);
}

TEST (the_report_leaves_out_what_has_no_data)
{
    MasterInputs in;
    in.analysedSeconds = 1.0;
    const auto advice = advise (in);
    const auto text = reportAsText (in, advice, EventLog {});
    CHECK (text.find ("Integrated loudness") == std::string::npos);
    CHECK (text.find ("Mono sum") == std::string::npos);
    CHECK (text.find ("Phase check") == std::string::npos);
    CHECK (text.find ("Mono fold") == std::string::npos);
    CHECK (text.find ("Clips:") == std::string::npos);
    CHECK (text.find ("nothing measured yet") != std::string::npos);
    CHECK (text.find ("Event log") != std::string::npos && text.find ("  none") != std::string::npos);
}

TEST (advisor_speaks_for_each_stereo_problem)
{
    auto in = cleanMaster();
    in.translation.lowMonoLossDb = 2.0f;
    in.translation.lowMonoLevel = Level::bad;
    in.translation.monoLossDb = 3.0f;
    in.translation.monoLevel = Level::warn;
    in.translation.worstBand = 30;
    in.translation.worstBandLossDb = 8.0f;
    in.havePhase = true;
    in.phase.have = true;
    in.phase.level = Level::bad;
    in.phase.cause = PhaseCause::delay;
    in.phase.delayMs = 0.5f;
    in.phase.notchHz = 1000.0f;
    in.phase.worstLossDb = 19.0f;
    in.phase.loHz = 500.0;
    in.phase.hiHz = 1500.0;
    const auto a = advise (in);
    const auto* phase = find (a, Topic::phase);
    const auto* low = find (a, Topic::lowEndMono);
    const auto* fold = find (a, Topic::monoFold);
    CHECK (phase != nullptr && phase->headline.find ("0.50 ms") != std::string::npos && phase->why.find ("1.0 kHz") != std::string::npos);
    CHECK (low != nullptr && low->hear.solo == master::soloSideLow().solo);
    CHECK (fold != nullptr && fold->level == Level::warn && fold->hear.solo == Switches::bit (Source::side));
    // Worst first: both bad items come before the warning.
    CHECK (a.items.size() >= 3 && a.items[0].level == Level::bad && a.items[1].level == Level::bad && a.items[2].level == Level::warn);
    CHECK (a.items[0].topic == Topic::phase); // phase is ahead of the low end in priority

    in.phase.cause = PhaseCause::polarity;
    CHECK (pick (in, Topic::phase)->headline.rfind ("Flip the polarity", 0) == 0);
}

TEST (advisor_reads_the_low_end_dynamics_and_the_history)
{
    auto in = cleanMaster();
    in.lowCrestDb = 4.0f; // 2 dB under the typical zone
    auto* crest = pick (in, Topic::lowCrest);
    CHECK (crest != nullptr && crest->headline.rfind ("Open up the low end", 0) == 0);
    in.lowCrestDb = 13.0f;
    crest = pick (in, Topic::lowCrest);
    CHECK (crest != nullptr && crest->headline.rfind ("Tame the low-end peaks", 0) == 0 && crest->hear.solo == master::soloLow().solo);

    in = cleanMaster();
    std::vector<FrameStats> frames (100);
    for (size_t i = 0; i < frames.size(); ++i)
        for (int s = 0; s < kNumSignals; ++s)
            for (int c = 0; c < kNumEnergyColumns; ++c)
                frames[i].energy (static_cast<Signal> (s), c) = -30.0f;
    for (auto& f : frames)
        f.energy (Signal::left, kAllRanges) = -28.0f; // left 2 dB louder than right
    in.frames = frames;
    auto a = advise (in);
    const auto* bal = find (a, Topic::balance);
    CHECK (bal != nullptr && bal->level == Level::bad && bal->headline.find ("left channel down about 2.0 dB") != std::string::npos);
    CHECK (find (a, Topic::swing) == nullptr && find (a, Topic::bass) == nullptr); // flat levels, no bass tracked

    for (size_t i = 0; i < frames.size(); ++i)
        frames[i].energy (Signal::stereo, 0) = i % 2 ? -20.0f : -40.0f; // the low range jumps by 20 dB
    in.frames = frames;
    a = advise (in);
    const auto* swing = find (a, Topic::swing);
    CHECK (swing != nullptr && swing->level == Level::warn); // a hint, never an alarm

    for (auto& f : frames)
    {
        f.f0Hz = 35.0f; // a bass that lives under 40 Hz
        f.fundamentalDb = -30.0f;
        f.harmonicsDb = -32.0f;
    }
    in.frames = frames;
    a = advise (in);
    const auto* bass = find (a, Topic::bass);
    CHECK (bass != nullptr && bass->headline.find ("under 40 Hz") != std::string::npos && bass->hear.solo == master::soloLow().solo);
}

TEST (advisor_names_the_range_whose_side_signal_a_mono_sum_loses)
{
    auto in = cleanMaster();
    std::vector<FrameStats> frames (100);
    for (auto& f : frames)
        for (int s = 0; s < kNumSignals; ++s)
            for (int c = 0; c < kNumEnergyColumns; ++c)
                f.energy (static_cast<Signal> (s), c) = -30.0f;
    for (auto& f : frames)
        f.energy (Signal::side, 2) = -24.0f; // HIGH-MID: side 6 dB over mid, a mono sum loses 10 log10 (1 + 3.98) = 7 dB
    in.frames = frames;
    const auto a = advise (in);
    const auto* w = find (a, Topic::width);
    CHECK (w != nullptr && w->level == Level::bad);
    CHECK (w != nullptr && w->headline.find ("HIGH-MID") != std::string::npos);
    CHECK (w != nullptr && w->hear.solo == (Switches::bit (Source::side) | Switches::bit (Source::midrange) | Switches::bit (Source::upperMid))); // 1 - 6 kHz
    CHECK (std::count_if (a.items.begin(), a.items.end(), [] (const Advice& i) { return i.topic == Topic::width; }) == 1); // the other ranges are not wide

    // The asked-for cut is enough: taking it off the side puts the loss at the warning limit or under, and half a dB less would not.
    const auto report = history::analyseWidth (frames.data(), 100, 2);
    const float cut = history::sideCutToMonoOkDb (report, 2);
    CHECK (cut > 0.0f);
    const auto after = [&] (float db) {
        auto g = frames;
        for (auto& f : g)
            f.energy (Signal::side, 2) -= db;
        return history::analyseWidth (g.data(), 100, 2);
    };
    CHECK (after (cut).level == Level::good && after (cut - 0.5f).level != Level::good);
    CHECK_NEAR (after (cut).monoLossDb, translation::kBandMonoWarnDb, 0.01);

    // The band to hand to Iris: a side bell across the range, cutting by that amount rounded up to the half dB.
    CHECK (w != nullptr && w->moves.size() == 1);
    if (w != nullptr && w->moves.size() == 1)
    {
        const auto& m = w->moves[0];
        CHECK (m.kind == EqMove::Kind::bell && m.place == EqMove::Place::side);
        CHECK_NEAR (m.freqHz, std::sqrt (1000.0 * 6000.0), 1.0);
        CHECK (m.gainDb < 0.0f && -m.gainDb >= cut - 1.0e-4f && -m.gainDb < cut + 0.51f);
    }

    // The top range gets a shelf; the low end has its own item, so it is not named here; a window that is not wide has no item.
    for (auto& f : frames)
    {
        f.energy (Signal::side, 2) = -30.0f;
        f.energy (Signal::side, 3) = -24.0f;
        f.energy (Signal::side, 0) = -20.0f;
    }
    in.frames = frames;
    w = pick (in, Topic::width);
    CHECK (w != nullptr && w->moves.size() == 1 && w->moves[0].kind == EqMove::Kind::highShelf && w->moves[0].freqHz == 6000.0f);
    CHECK (w != nullptr && w->headline.find ("LOW") == std::string::npos);
    for (auto& f : frames)
        f.energy (Signal::side, 3) = -30.0f;
    in.frames = frames;
    CHECK (pick (in, Topic::width) == nullptr);
}

TEST (advisor_lists_faults_not_differences_from_the_reference_curve)
{
    // The device preview is measured against the reference curve, so even a bad DEVICE LOSS is not a to-do; the same goes
    // for the tonal curve (there are no inputs for it any more). The mono fold is a fault and is still listed.
    auto in = cleanMaster();
    in.translation.haveDevice = true;
    in.translation.extraLossDb = 6.0f;
    in.translation.deviceLevel = Level::bad;
    const auto a = advise (in);
    CHECK (a.items.empty() && a.level() == Level::good);

    in.translation.monoLevel = Level::bad;
    in.translation.monoLossDb = 5.0f;
    CHECK (pick (in, Topic::monoFold) != nullptr);
}

TEST (plan_snapshot_counts_what_a_change_fixed_and_broke)
{
    auto before = cleanMaster();
    before.integratedLufs = -8.0f;      // too loud: a loudness item
    before.clip.clipEvents = 12;        // clipping: a bad item
    auto after = cleanMaster();
    after.integratedLufs = -9.0f;       // still too loud, one LU less
    after.clip.truePeakDb = -0.5f;      // no clips now, but the true peak is over -1 dBTP
    const auto a = snapshotOf (before, advise (before)), b = snapshotOf (after, advise (after));
    CHECK (a.have && b.have);
    const auto c = compare (a, b);
    CHECK (c.haveLoudness && std::abs (c.loudnessDelta + 1.0f) < 1.0e-6f);
    CHECK (c.havePeak && std::abs (c.truePeakDelta - 1.0f) < 1.0e-6f);
    CHECK (c.better == 1);              // clipping: bad -> warn (the true-peak warning)
    CHECK (c.fixed == 0 && c.added == 0 && c.worse == 0);
    CHECK (describe (c) == "1 better, -1.0 LU, TP +1.0 dB");

    const auto clean = snapshotOf (cleanMaster(), advise (cleanMaster()));
    const auto fixedAll = compare (a, clean);
    CHECK (fixedAll.fixed == static_cast<int> (a.items.size()) && fixedAll.added == 0);
    CHECK (compare (clean, a).added == static_cast<int> (a.items.size()));

    // Two items on one topic (bass: under 40 Hz and the balance) are paired one to one: one gone is one fixed, not "same".
    PlanSnapshot two, one;
    two.have = one.have = true;
    two.items = { { Topic::bass, Level::warn }, { Topic::bass, Level::warn } };
    one.items = { { Topic::bass, Level::warn } };
    const auto gone = compare (two, one);
    CHECK (gone.fixed == 1 && gone.better == 0 && gone.worse == 0 && gone.added == 0);
    CHECK (compare (one, two).added == 1 && compare (one, two).fixed == 0);
    // Same topic, levels moved: an exact pair is kept, the other is compared with what is left.
    PlanSnapshot mixedBefore = one, mixedAfter = one;
    mixedBefore.items = { { Topic::clipping, Level::bad }, { Topic::clipping, Level::warn } };
    mixedAfter.items = { { Topic::clipping, Level::warn } };
    const auto m = compare (mixedBefore, mixedAfter);
    CHECK (m.fixed == 1 && m.better == 0 && m.worse == 0 && m.added == 0);
}

TEST (advisor_hands_over_the_bands_that_make_its_changes)
{
    // Low-end mono: a side low cut at the low-end edge.
    auto in = cleanMaster();
    in.translation.lowMonoLevel = Level::bad;
    in.translation.lowMonoLossDb = -4.0f;
    const auto* item = pick (in, Topic::lowEndMono);
    CHECK (item != nullptr && item->moves.size() == 1);
    if (item != nullptr && item->moves.size() == 1)
    {
        CHECK (item->moves[0].kind == EqMove::Kind::lowCut && item->moves[0].place == EqMove::Place::side);
        CHECK_NEAR (item->moves[0].freqHz, translation::kLowEndHz, 1e-6);
    }
    // Items that are not an EQ move (clipping, loudness) carry none.
    auto loud = cleanMaster();
    loud.integratedLufs = -8.0f;
    const auto* l = pick (loud, Topic::loudness);
    CHECK (l != nullptr && l->moves.empty());

    // Fill band around a bass note, kept inside the range the tracker looks at and wide enough for a fill band.
    const auto fill = master::fillAround (40.0f); // 40 / 1.5 is under the tracker's floor: clamped
    CHECK (fill.kind == EqMove::Kind::harmonicFill && fill.place == EqMove::Place::mid);
    CHECK_NEAR (fill.loHz, fundamental::kMinHz, 1e-6);
    CHECK_NEAR (fill.hiHz, 60.0, 1e-4);

    // A thin fundamental: a mid bell lifted by how far the median sits under the balanced zone.
    const auto bassFrames = [] (std::initializer_list<std::pair<int, float>> runs) {
        std::vector<FrameStats> frames;
        for (const auto& [count, tiltDb] : runs)
            for (int i = 0; i < count; ++i)
            {
                FrameStats f;
                for (int s = 0; s < kNumSignals; ++s)
                    for (int c = 0; c < kNumEnergyColumns; ++c)
                        f.energy (static_cast<Signal> (s), c) = -30.0f;
                f.f0Hz = 60.0f;
                f.harmonicsDb = -30.0f;
                f.fundamentalDb = -30.0f + tiltDb;
                frames.push_back (f);
            }
        return frames;
    };
    auto thin = cleanMaster();
    thin.frames = bassFrames ({ { 100, -10.0f } });
    const auto* t = pick (thin, Topic::bass);
    CHECK (t != nullptr && t->moves.size() == 1);
    if (t != nullptr && t->moves.size() == 1)
    {
        CHECK (t->moves[0].kind == EqMove::Kind::bell && t->moves[0].place == EqMove::Place::mid);
        CHECK_NEAR (t->moves[0].gainDb, fundamental::kHarmonicRichDb + 10.0f, 1e-4);
    }
    // Harmonic-rich most of the time, but the median sits in the balanced zone: no lift was measured, so no bell (never a cut).
    thin.frames = bassFrames ({ { 40, -10.0f }, { 30, 0.0f }, { 30, 20.0f } });
    t = pick (thin, Topic::bass);
    CHECK (t != nullptr && t->headline.rfind ("Strengthen", 0) == 0 && t->moves.empty());
}

TEST (tonal_moves_turn_the_curve_difference_into_bands)
{
    TargetCurve flat;
    BandArray measured {};
    for (int i = 0; i < BandGrid::kNum; ++i)
        measured[static_cast<size_t> (i)] = BandGrid::centreHz (i) < 60.0 ? 4.0f : 0.0f; // 4 dB too much sub
    const auto moves = tonalMoves (measured, flat, 48000.0);
    CHECK (!moves.empty());
    if (!moves.empty())
    {
        CHECK (moves[0].kind == EqMove::Kind::lowShelf && moves[0].gainDb < -1.0f);
    }
    CHECK (tonalMoves (BandArray {}, flat, 48000.0).empty()); // on target: nothing to do
}

TEST (a_short_low_end_adds_a_fill_band_after_the_equaliser_bands)
{
    TargetCurve flat;
    BandArray measured {};
    for (int i = 0; i < BandGrid::kNum; ++i)
        measured[static_cast<size_t> (i)] = BandGrid::centreHz (i) >= 40.0 && BandGrid::centreHz (i) <= 120.0 ? -6.0f : 0.0f; // 6 dB short from 40 to 120 Hz
    const auto moves = tonalMoves (measured, flat, 48000.0);
    const EqMove* fill = nullptr;
    for (const auto& m : moves)
        if (m.kind == EqMove::Kind::harmonicFill)
            fill = &m;
    CHECK (fill != nullptr && &moves.back() == fill); // the equaliser bands come first
    if (fill != nullptr)
    {
        CHECK (fill->loHz >= 30.0f && fill->loHz <= 40.0f && fill->hiHz >= 110.0f && fill->hiHz <= 135.0f);
        CHECK (fill->hiHz >= fill->loHz * 1.5f && fill->place == EqMove::Place::mid);
    }
    // A dip too narrow to be a shortfall of the whole bass, a shortfall under the limit, and a low end that is too loud: no fill.
    BandArray dip {}, mild {}, loud {};
    for (int i = 0; i < BandGrid::kNum; ++i)
    {
        const double f = BandGrid::centreHz (i);
        dip[static_cast<size_t> (i)] = f >= 60.0 && f <= 80.0 ? -8.0f : 0.0f;
        mild[static_cast<size_t> (i)] = f >= 40.0 && f <= 120.0 ? -2.0f : 0.0f;
        loud[static_cast<size_t> (i)] = f < 120.0 ? 6.0f : 0.0f;
    }
    for (const auto* curve : { &dip, &mild, &loud })
        CHECK (lowEndFill (*curve, flat).empty());
    // The tolerance counts: a curve inside the target's band is not short.
    TargetCurve wide;
    wide.halfWidthDb.fill (5.0f);
    CHECK (lowEndFill (measured, wide).empty());
}

TEST (mono_fold_report_needs_no_target_or_device)
{
    BandArray measured {}, fold {};
    for (int i = 0; i < BandGrid::kNum; ++i)
    {
        measured[static_cast<size_t> (i)] = -20.0f;
        fold[static_cast<size_t> (i)] = BandGrid::centreHz (i) < 100.0 ? -6.0f : 0.0f; // the low end cancels in mono
    }
    TranslationReport alone;
    addMonoFold (alone, measured, fold);
    const auto full = analyseTranslation (measured, &fold, TargetCurve::builtIns().front(), nullptr);
    CHECK (alone.haveFold && !alone.haveDevice);
    CHECK (alone.lowMonoLossDb > 3.0f && alone.lowMonoLevel != Level::good);
    CHECK (alone.monoLossDb == full.monoLossDb && alone.lowMonoLossDb == full.lowMonoLossDb && alone.worstBand == full.worstBand);
}

// ---- the usage notes and the first-run checklist (plugin/Source/UsageNotes.h, plain C++) ----

TEST (first_run_checklist_ticks_come_from_what_the_plugin_has_seen)
{
    usage::Input in;
    CHECK (usage::nextStep (in) == 0);
    CHECK (!usage::checklist (in)[0].done && !usage::checklist (in)[3].done);
    in.signal = true; // the first two steps are ticked by audio reaching the plugin
    CHECK (usage::checklist (in)[0].done && usage::checklist (in)[1].done && !usage::checklist (in)[2].done);
    CHECK (usage::nextStep (in) == 2);
    in.measurementStarted = true;
    CHECK (usage::nextStep (in) == 3);
    CHECK (usage::checklist (in)[3].label.find ("20 s") != std::string::npos);
    in.analysedSeconds = 19.9;
    CHECK (usage::nextStep (in) == 3);
    in.analysedSeconds = 20.0;
    CHECK (usage::nextStep (in) == -1); // all ticked: no next step
}

TEST (next_step_says_how_auto_reset_starts_the_measurement)
{
    usage::Input in;
    in.signal = true;
    in.resetOnPlay = false;
    CHECK (usage::checklist (in)[2].next.rfind ("press Reset", 0) == 0);
    in.resetOnPlay = true;
    CHECK (usage::checklist (in)[2].next.find ("Auto reset") != std::string::npos);
}

TEST (status_window_names_the_next_step)
{
    usage::Input in;
    CHECK (ui::hasNote (usage::notesFor (in), "Next: put Themis last in the chain", ui::Severity::info));
    in.signal = true;
    in.measurementStarted = true;
    in.analysedSeconds = 5.0;
    CHECK (ui::hasNote (usage::notesFor (in), "Next: keep playing: the plan needs 20 s", ui::Severity::info));
    in.analysedSeconds = 25.0;
    CHECK (usage::notesFor (in).empty()); // everything ticked: the tip shows instead
}

TEST (press_reset_to_start_when_signal_has_no_measurement)
{
    usage::Input in;
    in.signal = true;
    in.resetOnPlay = false;
    CHECK (ui::hasNote (usage::notesFor (in), "PRESS RESET TO START", ui::Severity::warning));
    CHECK (usage::notesFor (in).front().severity == ui::Severity::warning); // a warning comes first
    in.measurementStarted = true; // Reset was pressed
    CHECK (!ui::hasNote (usage::notesFor (in), "PRESS RESET", ui::Severity::warning));
    in.measurementStarted = false;
    in.resetOnPlay = true; // auto reset starts it by itself when the host plays
    CHECK (!ui::hasNote (usage::notesFor (in), "PRESS RESET", ui::Severity::warning));
    in.resetOnPlay = false;
    in.signal = false; // and nothing is said before any signal
    CHECK (!ui::hasNote (usage::notesFor (in), "PRESS RESET", ui::Severity::warning));
}

TEST (custom_target_without_a_curve_says_flat_is_shown)
{
    usage::Input in;
    in.customWithoutCurve = true;
    CHECK (ui::hasNote (usage::notesFor (in), "No learned curve yet: showing Flat. Use Learn from tracks...", ui::Severity::warning));
    in.customWithoutCurve = false;
    CHECK (!ui::hasNote (usage::notesFor (in), "No learned curve", ui::Severity::warning));
}

TEST (status_window_notes_fit_the_status_line_in_every_state)
{
    // Every combination of the flags at three lengths of measurement: no note is longer than the status line holds.
    size_t longest = 0;
    for (int bits = 0; bits < 64; ++bits)
        for (double seconds : { 0.0, 5.0, 25.0 })
        {
            usage::Input in;
            in.signal = (bits & 1) != 0;
            in.auditionActive = (bits & 2) != 0;
            in.comparing = (bits & 4) != 0;
            in.measurementStarted = (bits & 8) != 0;
            in.resetOnPlay = (bits & 16) != 0;
            in.customWithoutCurve = (bits & 32) != 0;
            in.analysedSeconds = seconds;
            for (const auto& n : usage::notesFor (in))
                longest = std::max (longest, n.text.size());
        }
    CHECK (static_cast<int> (longest) <= usage::kMaxChars);
}

TEST (guide_glossary_explains_the_jargon_in_lines_that_fit)
{
    const std::string text = usage::guideText();
    const auto at = text.find ("WORDS USED HERE:");
    CHECK (at != std::string::npos);
    if (at == std::string::npos)
        return;
    const std::string glossary = text.substr (at);
    bool fits = true;
    int lines = 0;
    for (size_t start = 0; start < glossary.size(); ++lines)
    {
        size_t end = glossary.find ('\n', start);
        if (end == std::string::npos)
            end = glossary.size();
        fits = fits && end - start <= static_cast<size_t> (usage::kMaxChars);
        start = end + 1;
    }
    CHECK (fits);
    CHECK (lines >= 10);
    for (const char* term : { "  LUFS ", "  LU ", "  dBTP ", "  PLR ", "  LRA ", "  Crest factor", "  Mid / side", "  Mono fold", "  Tolerance" })
        CHECK (glossary.find (term) != std::string::npos);
}

TEST (guide_says_how_much_room_an_encode_needs)
{
    const std::string text = usage::guideText();
    CHECK_NEAR (usage::kEncodeHeadroomDb, -history::clip::kTruePeakWarnDb, 1e-6f); // derived from the default ceiling, not typed
    CHECK (text.find ("leave 1 dB or more of room below 0 dBTP before delivery (a rule of thumb).") != std::string::npos);
    CHECK (text.find ("Themis encodes nothing.") != std::string::npos);
}

// ---- the plan's wording: a DAW suffix where COPY has no path, and plain openers for the jargon ----

TEST (plan_names_the_daw_only_where_copy_has_no_path)
{
    auto in = cleanMaster();
    in.clip.clipEvents = 5; // flat tops under the ceiling: no ceiling to hand a limiter
    in.clip.truePeakDb = -1.2f;
    auto* clip = pick (in, Topic::clipping);
    CHECK (clip != nullptr && !clip->canCopy() && clip->headline.find ("(any limiter or EQ in your DAW)") != std::string::npos);
    in.clip.clipEvents = 30; // over the ceiling: COPY hands it to Aegis, so the destination is named instead
    in.clip.truePeakDb = 0.4f;
    clip = pick (in, Topic::clipping);
    CHECK (clip != nullptr && clip->canCopy() && clip->headline.find ("DAW") == std::string::npos);

    auto fold = cleanMaster();
    fold.translation.lowMonoLevel = Level::good;
    fold.translation.monoLevel = Level::warn;
    fold.translation.monoLossDb = 3.0f;
    const auto* m = pick (fold, Topic::monoFold);
    CHECK (m != nullptr && !m->canCopy() && m->headline.find ("(any limiter or EQ in your DAW)") != std::string::npos);

    auto low = cleanMaster();
    low.translation.lowMonoLevel = Level::bad;
    low.translation.lowMonoLossDb = 2.0f;
    const auto* lm = pick (low, Topic::lowEndMono);
    CHECK (lm != nullptr && lm->canCopy() && lm->headline.find ("DAW") == std::string::npos); // COPY for Iris: the destination stays named

    auto loud = cleanMaster();
    loud.integratedLufs = -8.0f;
    const auto* l = pick (loud, Topic::loudness);
    CHECK (l != nullptr && l->canCopy() && l->headline.find ("DAW") == std::string::npos); // COPY for Aegis
}

TEST (plan_opens_its_why_in_plain_words)
{
    auto in = cleanMaster();
    in.havePhase = true;
    in.phase.have = true;
    in.phase.level = Level::bad;
    in.phase.cause = PhaseCause::delay;
    in.phase.delayMs = 0.5f;
    in.phase.notchHz = 1000.0f;
    in.phase.worstLossDb = 19.0f;
    in.phase.loHz = 500.0;
    in.phase.hiHz = 1500.0;
    const auto* phase = pick (in, Topic::phase);
    CHECK (phase != nullptr && phase->why.rfind ("One side arrives late, so mono sums cancel", 0) == 0);
    in.phase.cause = PhaseCause::polarity;
    phase = pick (in, Topic::phase);
    CHECK (phase != nullptr && phase->why.rfind ("One channel is upside down (antiphase)", 0) == 0);

    auto crest = cleanMaster();
    crest.lowCrestDb = 4.0f;
    const auto* squashed = pick (crest, Topic::lowCrest);
    CHECK (squashed != nullptr && squashed->why.rfind ("The bass is squashed", 0) == 0);
    crest.lowCrestDb = 13.0f;
    const auto* spiky = pick (crest, Topic::lowCrest);
    CHECK (spiky != nullptr && spiky->why.rfind ("The bass has isolated peaks", 0) == 0);
}

// ---- delivery targets, crest factor, loudest section, tilt, sound edges, squashed peaks -------------------------------
TEST (delivery_targets_are_one_list_with_the_offset_to_each)
{
    CHECK (delivery::kCount == 5 && delivery::kLufs[0] == -14.0f && delivery::kLufs[1] == -9.0f && delivery::kLufs[2] == -18.0f
           && delivery::kLufs[3] == -16.0f && delivery::kLufs[4] == -23.0f);
    CHECK (delivery::kStreamingLufs == -14.0f);
    const auto o = delivery::offsetsOf (-16.3f);
    CHECK (o[0].targetLufs == -14.0f && o[4].targetLufs == -23.0f);
    CHECK_NEAR (o[0].offsetDb, -2.3, 1e-4); // -14: the master plays 2.3 dB quieter
    CHECK_NEAR (o[1].offsetDb, -7.3, 1e-4); // -9
    CHECK_NEAR (o[2].offsetDb, 1.7, 1e-4);  // -18: louder
    CHECK_NEAR (o[3].offsetDb, -0.3, 1e-4); // -16
    CHECK_NEAR (o[4].offsetDb, 6.7, 1e-4);  // -23
}

TEST (clip_window_mean_square_covers_the_same_samples_as_its_peaks)
{
    // The frame's crest factor divides the peak of a window by the mean square of that same window, so the two must be drained
    // together: two blocks at different levels in one window average over both, and the next window starts from nothing.
    const int n = 1000;
    const auto block = [n] (float amplitude) {
        std::vector<float> b (static_cast<size_t> (n));
        for (int i = 0; i < n; ++i)
            b[static_cast<size_t> (i)] = amplitude * static_cast<float> (std::sin (2.0 * kPi * 997.0 * i / 48000.0));
        return b;
    };
    ClipMeter m;
    m.prepare();
    const auto loud = block (0.5f), quiet = block (0.25f);
    m.process (loud.data(), loud.data(), n);
    m.process (quiet.data(), quiet.data(), n);
    const auto w = m.take();
    CHECK_NEAR (w.samplePeak, 0.5, 0.01);
    CHECK_NEAR (w.meanSquare, (0.125 + 0.03125) / 2.0, 0.003); // a sine of amplitude A has a mean square of A^2 / 2
    const auto next = m.take();
    CHECK (next.meanSquare == 0.0f && next.samplePeak == 0.0f); // drained: the next window has nothing yet
}

TEST (clip_meter_crest_factor_is_peak_over_rms)
{
    const double fs = 48000;
    const int n = static_cast<int> (fs);
    // A sine at half of full scale: peak 0.5, RMS 0.5 / sqrt 2, so 3 dB of crest.
    auto tone = sine (fs, 997, 20.0 * std::log10 (0.5), 1.0);
    ClipMeter m;
    m.prepare();
    m.process (tone.data(), tone.data(), n);
    const auto t = m.totals();
    CHECK (t.haveCrest());
    CHECK_NEAR (t.crestDb(), 3.01, 0.05);

    // A square wave at +/-0.5 has no crest at all: its RMS is its peak.
    std::vector<float> square (static_cast<size_t> (n));
    for (size_t i = 0; i < square.size(); ++i)
        square[i] = (i / 100) % 2 ? 0.5f : -0.5f;
    m.requestReset();
    m.process (square.data(), square.data(), n);
    CHECK_NEAR (m.totals().crestDb(), 0.0, 0.05);

    // Silence has a mean square of zero: no crest to report.
    std::vector<float> zeros (static_cast<size_t> (n), 0.0f);
    m.requestReset();
    m.process (zeros.data(), zeros.data(), n);
    CHECK (!m.totals().haveCrest());
}

TEST (loudest_section_is_read_against_the_integrated_loudness)
{
    const auto a = loudestSection (-10.0f, -14.0f);
    CHECK (a.have && std::abs (a.aboveAverageLu - 4.0f) < 1.0e-5f);
    CHECK (!loudestSection (LoudnessMeter::kSilence, -14.0f).have);
    CHECK (!loudestSection (-14.0f, LoudnessMeter::kSilence).have);

    // A steady tone: its loudest 3 s is its average, so nothing sits above it.
    const double fs = 48000;
    auto tone = sine (fs, 1000, -20.0, 12.0);
    LoudnessMonitor mon;
    mon.prepare (fs);
    mon.process (tone.data(), tone.data(), static_cast<int> (tone.size()));
    const auto steady = loudestSection (mon.maxShortTerm(), mon.integrated());
    CHECK (steady.have && std::abs (steady.aboveAverageLu) < 0.3f);
    mon.requestReset();
    CHECK (!loudestSection (mon.maxShortTerm(), mon.integrated()).have);
}

TEST (tilt_is_the_least_squares_slope_and_names_the_difference_to_the_target)
{
    BandArray line {};
    for (int i = 0; i < BandGrid::kNum; ++i)
        line[static_cast<size_t> (i)] = static_cast<float> (-3.0 * i / BandGrid::kPerOctave); // -3 dB per octave
    CHECK_NEAR (tilt::slopeDbPerOctave (line), -3.0, 1.0e-5);
    BandArray lifted = line;
    for (auto& v : lifted)
        v += 7.0f; // a level offset is not a tilt
    CHECK_NEAR (tilt::slopeDbPerOctave (lifted), -3.0, 1.0e-5);
    CHECK_NEAR (tilt::slopeDbPerOctave (line, 30), -3.0, 1.0e-5); // over fewer bands, the same line

    BandArray flat {}, dark {};
    for (int i = 0; i < BandGrid::kNum; ++i)
        dark[static_cast<size_t> (i)] = static_cast<float> (-0.9 * i / BandGrid::kPerOctave);
    const auto r = tilt::compare (dark, flat, 48000.0);
    CHECK (r.have);
    CHECK_NEAR (r.measuredDbPerOct, -0.9, 1.0e-4);
    CHECK_NEAR (r.targetDbPerOct, 0.0, 1.0e-5);
    CHECK_NEAR (r.differenceDbPerOct, -0.9, 1.0e-4);
    CHECK (tilt::sideOf (r.differenceDbPerOct) == tilt::Side::darker);
    CHECK (tilt::sideOf (0.2f) == tilt::Side::same && tilt::sideOf (-0.2f) == tilt::Side::same);
    CHECK (tilt::sideOf (0.3f) == tilt::Side::brighter);
    CHECK (tilt::sideOf (-0.3f) == tilt::Side::darker);

    // The bands the sample rate carries: all of them at 48 kHz, fewer at 32 kHz (its analysis stops near 15 kHz).
    CHECK (BandGrid::bandsUpTo (BandGrid::usableMaxHz (48000.0)) == BandGrid::kNum);
    CHECK (BandGrid::bandsUpTo (BandGrid::usableMaxHz (32000.0)) < BandGrid::kNum);
    CHECK_NEAR (tilt::compare (line, flat, 32000.0).measuredDbPerOct, -3.0, 1.0e-4);
}

TEST (sound_edges_count_silence_to_the_sample)
{
    // 5000 samples of digital silence, 9000 of sound, 6000 of dither under -80 dBFS (silence), scanned in blocks of 512.
    std::vector<float> x (20000, 0.0f);
    for (size_t i = 5000; i < 14000; ++i)
        x[i] = 0.2f * static_cast<float> (std::sin (0.05 * static_cast<double> (i)));
    for (size_t i = 14000; i < x.size(); ++i)
        x[i] = 1.0e-5f;
    SoundEdges e;
    e.clear (0);
    CHECK (!e.heard() && e.leadingSamples() == 0 && e.trailingSamples (20000) == 0);
    for (size_t i = 0; i < x.size(); i += 512)
        e.scan (x.data() + i, x.data() + i, static_cast<int> (std::min<size_t> (512, x.size() - i)), i);
    CHECK (e.heard());
    CHECK (e.leadingSamples() == 5000);
    CHECK (e.trailingSamples (20000) == 6000);
    CHECK (e.trailingSamples (20000) == 6000 && e.trailingSamples (14000) == 0); // silence since the sound ended, growing with time

    // A clear counts from its own origin: silence before it does not count any more.
    e.clear (20000);
    CHECK (!e.heard());
    const std::vector<float> late (100, 0.5f);
    e.scan (late.data(), late.data(), 100, 20500);
    CHECK (e.leadingSamples() == 500 && e.trailingSamples (20100) == 0);
}

TEST (analyser_reports_leading_and_trailing_silence_in_seconds)
{
    const double fs = 48000;
    const auto tone = sine (fs, 440, -12.0, 2.0);
    std::vector<float> x (static_cast<size_t> (fs), 0.0f);
    x.insert (x.end(), tone.begin(), tone.end());
    x.insert (x.end(), static_cast<size_t> (fs * 0.5), 0.0f);
    TonalAnalyzer a;
    a.prepare (fs);
    for (size_t pos = 0; pos < x.size(); pos += 4096)
        a.process (x.data() + pos, x.data() + pos, static_cast<int> (std::min<size_t> (4096, x.size() - pos)));
    CHECK (a.soundHeard());
    CHECK_NEAR (a.leadingSilenceSeconds(), 1.0, 1.0e-3);
    CHECK_NEAR (a.trailingSilenceSeconds(), 0.5, 1.0e-3);
    a.requestReset();
    CHECK (!a.soundHeard());
}

TEST (advisor_flags_squashed_peaks_by_plr_as_a_rule_of_thumb)
{
    auto in = cleanMaster(); // -14 LUFS, true peak -1.5 dBTP: a 12.5 dB peak-to-loudness ratio
    CHECK (pick (in, Topic::squashed) == nullptr);
    in.integratedLufs = -8.0f; // 6.5 dB: still fine
    CHECK (pick (in, Topic::squashed) == nullptr);

    in.integratedLufs = -7.0f; // 5.5 dB: a warning, worded as a rule of thumb
    in.clip.meanSquare = 0.1f; // full band: sample peak -1.8 dBFS over an RMS of -10 dB, a crest of 8.2 dB
    const auto* warn = pick (in, Topic::squashed);
    CHECK (warn != nullptr && warn->level == Level::warn);
    CHECK (warn != nullptr && warn->headline == "Peaks sit only 5.5 dB above the average: squashed, ease the limiting");
    CHECK (warn != nullptr && warn->why.find ("crest factor 8.2 dB") != std::string::npos && warn->why.find ("Rule of thumb, not a fault in itself") != std::string::npos);
    CHECK (warn != nullptr && !warn->canCopy() && !warn->hear.active());

    in.integratedLufs = -5.0f; // 3.5 dB: bad
    const auto* bad = pick (in, Topic::squashed);
    CHECK (bad != nullptr && bad->level == Level::bad);

    // Nothing before the 20 s of the long-term checks, and the plan stays worst first.
    in.analysedSeconds = 5.0;
    CHECK (pick (in, Topic::squashed) == nullptr);
    in.analysedSeconds = 120.0;
    const auto plan = advise (in);
    for (size_t i = 1; i < plan.items.size(); ++i)
        CHECK (plan.items[i - 1].level >= plan.items[i].level);
    CHECK (planAsText (in, plan).find ("PLR 3.5 dB") != std::string::npos);
}

// ---- narrow rings in the long-term curve, and harshness in the band history ---------------------------------------
namespace
{
BandArray flatCurve (float db = 0.0f)
{
    BandArray a {};
    a.fill (db);
    return a;
}

// `frames` band histories of `f(frame, band)` (mean-square dB), oldest first.
template <typename F> std::vector<BandLevels> bandHistory (int frames, F&& f)
{
    std::vector<BandLevels> out (static_cast<size_t> (frames));
    for (int i = 0; i < frames; ++i)
        for (int b = 0; b < BandGrid::kNum; ++b)
            out[static_cast<size_t> (i)][static_cast<size_t> (b)] = f (i, b);
    return out;
}

// Bands 46 .. 53 are the region the harshness check reads (about 4.1 kHz to 9.1 kHz).
bool inHarshRegion (int b) { return b >= 46 && b <= 53; }
} // namespace

TEST (resonance_finds_a_narrow_ring_at_the_right_frequency_and_size)
{
    auto db = flatCurve();
    db[44] = 4.5f; // centre 3.2 kHz
    const auto rings = resonance::find (db, BandGrid::kNum);
    CHECK (rings.size() == 1);
    if (rings.size() == 1)
    {
        CHECK (rings[0].band == 44);
        CHECK_NEAR (rings[0].freqHz, BandGrid::centreHz (44), 1e-6);
        CHECK (hzText (rings[0].freqHz) == "3.2 kHz");
        CHECK_NEAR (rings[0].standOutDb, 4.5, 1e-4);
    }
    // Below 250 Hz a sustained bass note is not a ring: the same peak down there is not judged (the low end has its own checks).
    db = flatCurve();
    db[20] = 10.0f; // centre 202 Hz
    CHECK (resonance::find (db, BandGrid::kNum).empty());
    // A ring 3.5 dB high is under the limit; the same ring 4.5 dB high was found above.
    db[44] = resonance::kMinStandOutDb - 0.5f;
    CHECK (resonance::find (db, BandGrid::kNum).empty());
    // A two-band ring (a third of an octave wide) is one ring, reported once, at its first band; its partner is not compared.
    db = flatCurve();
    db[44] = 6.0f;
    db[45] = 6.0f;
    const auto pair = resonance::find (db, BandGrid::kNum);
    CHECK (pair.size() == 1 && pair[0].band == 44 && std::abs (pair[0].standOutDb - 6.0f) < 1e-4f);
}

TEST (resonance_ignores_flat_targets_smooth_shapes_and_broad_balance)
{
    CHECK (resonance::find (flatCurve(), BandGrid::kNum).empty());
    // A target-shaped curve: a -3 dB per octave tilt with a broad 3 dB bump two octaves wide.
    BandArray shape {};
    for (int i = 0; i < BandGrid::kNum; ++i)
    {
        const double oct = static_cast<double> (i) / BandGrid::kPerOctave;
        shape[static_cast<size_t> (i)] = static_cast<float> (-3.0 * oct + 3.0 * std::exp (-0.5 * (oct - 6.0) * (oct - 6.0)));
    }
    CHECK (resonance::find (shape, BandGrid::kNum).empty());
    // A broad tonal balance: a 6 dB hump two octaves wide, and a 10 dB step up at 2 kHz. Neither has a narrow ring.
    BandArray hump = flatCurve(), step = flatCurve();
    for (int i = 0; i < BandGrid::kNum; ++i)
    {
        const double oct = static_cast<double> (i) / BandGrid::kPerOctave;
        hump[static_cast<size_t> (i)] = static_cast<float> (6.0 * std::exp (-0.5 * (oct - 5.0) * (oct - 5.0)));
        step[static_cast<size_t> (i)] = BandGrid::centreHz (i) >= 2000.0 ? 10.0f : 0.0f;
    }
    CHECK (resonance::find (hump, BandGrid::kNum).empty());
    CHECK (resonance::find (step, BandGrid::kNum).empty());
    // The outermost bands have no full neighbourhood and are never reported; nor are bands above the usable top.
    auto edge = flatCurve();
    edge[0] = edge[1] = 20.0f;
    edge[BandGrid::kNum - 1] = 20.0f;
    CHECK (resonance::find (edge, BandGrid::kNum).empty());
    auto high = flatCurve();
    high[56] = 8.0f; // centre 11.5 kHz: above the usable top of a 20 kHz sample rate (9.4 kHz), so it is not judged there
    CHECK (resonance::find (high, BandGrid::bandsUpTo (BandGrid::usableMaxHz (20000.0))).empty());
    CHECK (resonance::find (high, BandGrid::kNum).size() == 1);
}

TEST (resonance_reports_the_worst_three_rings_worst_first)
{
    auto db = flatCurve();
    db[30] = 6.0f;
    db[36] = 4.5f;
    db[46] = 8.0f;
    db[52] = 5.0f;
    db[57] = 5.0f; // three bands above 52 would be inside its side (it would read as 2.5 dB); 57 stands alone
    const auto rings = resonance::find (db, BandGrid::kNum);
    CHECK (rings.size() == resonance::kMaxRings);
    if (rings.size() == 3)
    {
        CHECK (rings[0].band == 46 && rings[1].band == 30 && rings[2].band == 52); // equal ones keep their band order
    }
}

TEST (harshness_catches_a_region_that_keeps_jumping_and_not_a_steady_one)
{
    constexpr int n = 120;
    // A quarter of the frames carry a 12 dB burst in the region: the average sits 9 dB under the loud tenth.
    const auto bursts = bandHistory (n, [] (int i, int b) { return -40.0f + (i % 4 == 0 && inHarshRegion (b) ? 12.0f : 0.0f); });
    const auto r = harshness::analyse (bursts.data(), n, 20000.0);
    CHECK (r.have);
    CHECK_NEAR (r.jumpDb(), 9.0, 0.1);
    CHECK (r.jumpDb() >= harshness::kJumpDb);

    // Steady noise in the region (about 0.5 dB of frame-to-frame wobble): nothing.
    unsigned seed = 7;
    const auto noise = bandHistory (n, [&] (int, int b) {
        seed = seed * 1664525u + 1013904223u;
        const float wobble = (static_cast<float> (seed >> 8) / 16777216.0f - 0.5f); // -0.5 .. 0.5
        return -40.0f + (inHarshRegion (b) ? wobble : 0.0f);
    });
    const auto steady = harshness::analyse (noise.data(), n, 20000.0);
    CHECK (steady.have && steady.jumpDb() < 2.0f);

    // A section that is simply louder for its last 40 % is a step, not a jump: 8 dB up, but the average moves with it.
    const auto section = bandHistory (n, [] (int i, int b) { return -40.0f + (i >= 72 && inHarshRegion (b) ? 8.0f : 0.0f); });
    CHECK (harshness::analyse (section.data(), n, 20000.0).jumpDb() < harshness::kJumpDb);

    // Too few frames, or a region 60 dB or more under the loudest band (the spectrogram's span: noise floor), give no verdict.
    CHECK (!harshness::analyse (bursts.data(), spectro::kMinFrames - 1, 20000.0).have);
    const auto floor = bandHistory (n, [] (int i, int b) { return (inHarshRegion (b) ? -115.0f : -40.0f) + (i % 4 == 0 ? 12.0f : 0.0f); });
    CHECK (!harshness::analyse (floor.data(), n, 20000.0).have);
    // A sample rate that cannot carry the region (its top below 4 kHz) gives none either.
    CHECK (!harshness::analyse (bursts.data(), n, 3000.0).have);
}

TEST (advisor_names_narrow_rings_as_suggestions_with_a_bell_to_copy)
{
    auto in = cleanMaster();
    in.haveCurve = true;
    in.curveDb = flatCurve();
    in.curveDb[30] = 6.0f;
    in.curveDb[36] = 4.5f;
    in.curveDb[46] = 8.0f;
    in.curveDb[52] = 5.0f;
    const auto a = advise (in);
    int rings = 0;
    for (const auto& item : a.items)
        rings += item.topic == Topic::resonance ? 1 : 0;
    CHECK (rings == 3); // the worst three
    const auto* first = pick (in, Topic::resonance);
    CHECK (first != nullptr);
    if (first != nullptr)
    {
        CHECK (first->level == Level::warn);
        CHECK (first->headline == "Check the narrow ring at " + hzText (BandGrid::centreHz (46)) + ": a narrow cut of about 6.0 dB may tame it");
        CHECK (first->why.find ("8.0 dB above both of its sides") != std::string::npos);
        CHECK (first->why.find ("suggestion to check by ear, not a fault") != std::string::npos);
        CHECK (first->hear.active());
        // The COPY path: one narrow bell at the ring, cut by the headline's amount.
        CHECK (first->canCopy() && first->moves.size() == 1 && first->limiter.active() == false);
        if (first->moves.size() == 1)
        {
            const auto& m = first->moves[0];
            CHECK (m.kind == EqMove::Kind::bell && m.place == EqMove::Place::stereo);
            CHECK_NEAR (m.freqHz, BandGrid::centreHz (46), 0.01);
            CHECK_NEAR (m.gainDb, -6.0, 1e-6);
            CHECK_NEAR (m.q, resonance::kCutQ, 1e-6);
        }
    }
    CHECK (planAsText (in, a).find ("[CHECK] Check the narrow ring at") != std::string::npos);

    // Gated like the other long-term items: nothing before 20 s of audio, and nothing without a curve.
    auto early = in;
    early.analysedSeconds = master::kMinSeconds - 0.5;
    CHECK (!pick (early, Topic::resonance));
    auto none = cleanMaster();
    CHECK (!pick (none, Topic::resonance));
    // A flat curve is a clean check.
    auto flat = cleanMaster();
    flat.haveCurve = true;
    flat.curveDb = flatCurve();
    CHECK (!pick (flat, Topic::resonance) && advise (flat).passed == advise (flat).checks);
}

TEST (plan_verdict_is_one_word_from_the_counts_and_the_measuring_state)
{
    using namespace plan;
    // Faults beat checks, checks beat the measuring states, and CLEAR needs a finished measurement with nothing counted.
    CHECK (verdictOf ({ 1, 0 }, false, 60.0) == Verdict::faults);
    CHECK (verdictOf ({ 3, 5 }, false, 60.0) == Verdict::faults);
    CHECK (verdictOf ({ 0, 2 }, false, 60.0) == Verdict::check);
    CHECK (verdictOf ({ 0, 0 }, false, 60.0) == Verdict::clear);
    CHECK (verdictOf ({ 0, 0 }, true, 5.0) == Verdict::measuring);
    CHECK (verdictOf ({ 0, 0 }, true, 0.0) == Verdict::noSignal);
    CHECK (verdictOf ({ 0, 0 }, true, kNoSignalSeconds) == Verdict::measuring);
    // A clipping fault shows while the long-term checks are still measuring, as the plan lists it.
    CHECK (verdictOf ({ 1, 0 }, true, 5.0) == Verdict::faults);
    CHECK (verdictOf ({ 0, 1 }, true, 5.0) == Verdict::check);
    CHECK (std::string (verdictWord (Verdict::faults)) == "FAULTS");
    CHECK (std::string (verdictWord (Verdict::check)) == "CHECK");
    CHECK (std::string (verdictWord (Verdict::clear)) == "CLEAR");
    CHECK (std::string (verdictWord (Verdict::measuring)) == "MEASURING");
    CHECK (std::string (verdictWord (Verdict::noSignal)) == "NO SIGNAL");
    // The level word beside a colour (the plan text and the screen's level words): a colour alone is never the only coding.
    CHECK (std::string (plan::levelWord (Level::good)) == "OK" && std::string (plan::levelWord (Level::warn)) == "CHECK" && std::string (plan::levelWord (Level::bad)) == "FIX");
    CHECK (countText ({ 3, 5 }) == "3 TO FIX  -  5 TO CHECK");
    CHECK (countText ({ 2, 0 }) == "2 TO FIX");
    CHECK (countText ({ 0, 4 }) == "4 TO CHECK");
    CHECK (countText ({ 0, 0 }).empty());

    // The counts come from the plan's own items, so the plate and the plan's title cannot disagree.
    MasterAdvice advice;
    Advice bad;
    bad.level = Level::bad;
    Advice warn;
    warn.level = Level::warn;
    advice.items = { bad, warn, warn };
    advice.measuring = false;
    const auto counts = countsOf (advice);
    CHECK (counts.bad == 1 && counts.warn == 2);
    CHECK (countText (counts) == "1 TO FIX  -  2 TO CHECK");
    CHECK (verdictOf (counts, advice.measuring, 60.0) == Verdict::faults);
}

TEST (advisor_suggests_a_check_for_sibilance_without_a_copy_path)
{
    constexpr int n = 120;
    auto in = cleanMaster();
    in.spectrum = bandHistory (n, [] (int i, int b) { return -40.0f + (i % 4 == 0 && inHarshRegion (b) ? 12.0f : 0.0f); });
    const auto* item = pick (in, Topic::harshness);
    CHECK (item != nullptr);
    if (item != nullptr)
    {
        CHECK (item->level == Level::warn);
        CHECK (item->headline == "The 4.0 kHz - 10 kHz range keeps jumping 9.0 dB above its average: possible harsh sibilance (use a de-esser or dynamic EQ in your DAW)");
        CHECK (item->why.find ("suggestion to check by ear, not a fault") != std::string::npos);
        CHECK (!item->canCopy());
        CHECK (item->hear.active());
    }
    // Steady region: nothing. Too little audio: nothing.
    auto steady = in;
    steady.spectrum = bandHistory (n, [] (int, int) { return -40.0f; });
    CHECK (!pick (steady, Topic::harshness));
    auto early = in;
    early.analysedSeconds = 5.0;
    CHECK (!pick (early, Topic::harshness));
}

// ---- COPY ALL: the whole plan as one clipboard text (plugin/Source/PlanCopy.h, plain C++) ----

namespace
{
themis::Advice planItem (themis::Level level, themis::Topic topic, const char* headline)
{
    themis::Advice a;
    a.level = level;
    a.topic = topic;
    a.headline = headline;
    return a;
}

themis::EqMove bellAt (themis::EqMove::Place place, float hz, float gainDb)
{
    themis::EqMove m;
    m.kind = themis::EqMove::Kind::bell;
    m.place = place;
    m.freqHz = hz;
    m.gainDb = gainDb;
    m.q = 2.0f;
    return m;
}
} // namespace

TEST (copy_all_of_an_empty_plan_is_nothing)
{
    // An empty plan, a measuring plan and a plan whose items name only the DAW all give nothing to copy, and say why.
    themis::MasterAdvice none;
    const auto empty = themis::plancopy::copyAll (none);
    CHECK (empty.empty() && !empty.reason.empty());
    CHECK (themis::plancopy::statusText (empty).find ("Nothing to copy") == 0);
    themis::MasterAdvice measuring;
    measuring.measuring = true;
    CHECK (themis::plancopy::copyAll (measuring).reason.find ("still measuring") != std::string::npos);
    themis::MasterAdvice dawOnly;
    dawOnly.items.push_back (planItem (themis::Level::warn, themis::Topic::clipping, "Stop the clipping (any limiter or EQ in your DAW)"));
    CHECK (themis::plancopy::copyAll (dawOnly).empty());
    // A curve alone is not copied: the plan has nothing to fix with it.
    CHECK (themis::plancopy::copyAll (dawOnly, &themis::TargetCurve::builtIns()[1]).empty());
}

TEST (copy_all_writes_every_kind_the_plan_has_in_one_text)
{
    using L = themis::Level;
    using T = themis::Topic;
    themis::MasterAdvice plan;
    auto ring = planItem (L::warn, T::resonance, "Check the narrow ring");
    ring.moves = { bellAt (themis::EqMove::Place::mid, 400.0f, -3.0f) };
    auto fill = planItem (L::warn, T::bass, "Fill the bass");
    fill.moves = { themis::EqMove { themis::EqMove::Kind::harmonicFill, themis::EqMove::Place::mid, 60.0f, 0.0f, 0.7071f, 40.0f, 90.0f } };
    auto ceiling = planItem (L::bad, T::clipping, "Lower the limiter ceiling");
    ceiling.limiter = { true, false, -1.0f, 0.0f };
    auto loud = planItem (L::bad, T::loudness, "Take about 2.5 dB off the limiter's gain");
    loud.limiter = { false, true, 0.0f, -2.5f };
    auto width = planItem (L::warn, T::width, "Narrow LOW-MID");
    width.width = themis::master::widthOver (1, 9.0, 3.0); // bass 0, low-mid 60, mid 80 %: no band on the side, so it is written
    plan.items = std::vector<themis::Advice> { ceiling, loud, ring, fill, width };

    const auto& target = themis::TargetCurve::builtIns()[1];
    const auto copy = themis::plancopy::copyAll (plan, &target);
    CHECK (!copy.empty() && copy.items == 5);
    CHECK (copy.bands == 2 && copy.fillBands == 1); // two bands, one of them a fill
    CHECK (copy.curves == 1 && copy.limiters == 1 && copy.ceiling && copy.gain); // one curve, one limiter line with a ceiling and a gain change
    CHECK (copy.widthBands == 3 && copy.widthItemsLeftOut == 0); // the width line sets the three bands the range covers

    std::vector<pdsp::LinkBand> bands;
    pdsp::LinkCurve curve;
    CHECK (pdsp::link::decode (copy.text, bands, &curve) && bands.size() == 2);
    if (bands.size() == 2)
    {
        CHECK (bands[0].kind == pdsp::LinkBand::Kind::bell && bands[0].place == pdsp::LinkBand::Place::mid);
        CHECK_NEAR (bands[0].freq, 400.0, 0.5);
        CHECK_NEAR (bands[0].gainDb, -3.0, 0.05);
        CHECK (bands[1].kind == pdsp::LinkBand::Kind::fill && bands[1].place == pdsp::LinkBand::Place::mid);
        CHECK_NEAR (bands[1].loHz, 40.0, 0.5);
        CHECK_NEAR (bands[1].hiHz, 90.0, 0.5);
    }
    CHECK (curve.valid() && curve.name == target.name); // the curve line travels when a target is given
    pdsp::LinkLimiter limiter;
    CHECK (pdsp::link::decodeLimiter (copy.text, limiter) && limiter.hasCeiling && limiter.hasGainChange);
    CHECK_NEAR (limiter.ceilingDb, -1.0, 0.01);
    CHECK_NEAR (limiter.gainChangeDb, -2.5, 0.01);
    pdsp::LinkWidth wide;
    CHECK (pdsp::link::decodeWidth (copy.text, wide) && wide.percent[1].has_value() && *wide.percent[1] == 0.0
               && *wide.percent[2] == 60.0 && *wide.percent[3] == 80.0 && !wide.percent[0].has_value());
    CHECK (copy.text.find ("amount") == std::string::npos); // no amount key: every band and setting takes all of its change
    const auto status = themis::plancopy::statusText (copy);
    CHECK (status.find ("bands 2 (1 fill)") != std::string::npos && status.find ("curve 1") != std::string::npos
               && status.find ("limiter 1") != std::string::npos && status.find ("width 3 band(s)") != std::string::npos);
    CHECK (status.find ("Paste it once in each plugin") != std::string::npos);
}

TEST (copy_all_never_writes_a_width_line_with_a_band_on_the_side)
{
    using L = themis::Level;
    using T = themis::Topic;
    const auto width = themis::master::widthOver (1, 9.0, 3.0);
    pdsp::LinkWidth none;

    // A width item carries its side bell too: the bell is the change the headline states, so the width line is left out.
    themis::MasterAdvice own;
    auto item = planItem (L::warn, T::width, "Narrow LOW-MID: take about 3.0 dB off its side signal");
    item.moves = { themis::master::sideCutOver (1, 3.0f) };
    item.width = width;
    own.items.push_back (item);
    const auto a = themis::plancopy::copyAll (own);
    CHECK (!a.empty() && a.bands == 1 && a.widthBands == 0 && a.widthItemsLeftOut == 1);
    CHECK (!pdsp::link::decodeWidth (a.text, none)); // no width line next to the side bell
    CHECK (themis::plancopy::statusText (a).find ("left out") != std::string::npos);

    // A width-only item must not join a band that touches the side (a stereo bell here): one of the two cuts is kept.
    themis::MasterAdvice stereo;
    auto ring = planItem (L::warn, T::resonance, "Check the narrow ring");
    ring.moves = { bellAt (themis::EqMove::Place::stereo, 3200.0f, -4.0f) };
    auto widthOnly = planItem (L::warn, T::width, "Narrow LOW-MID");
    widthOnly.width = width;
    stereo.items = std::vector<themis::Advice> { ring, widthOnly };
    const auto b = themis::plancopy::copyAll (stereo);
    CHECK (b.widthBands == 0 && b.widthItemsLeftOut == 1 && !pdsp::link::decodeWidth (b.text, none));

    // With no band on the side the width line is written: a mid bell does not cut the side.
    themis::MasterAdvice mid;
    auto midRing = planItem (L::warn, T::resonance, "Check the narrow ring");
    midRing.moves = { bellAt (themis::EqMove::Place::mid, 3200.0f, -4.0f) };
    mid.items = std::vector<themis::Advice> { midRing, widthOnly };
    const auto c = themis::plancopy::copyAll (mid);
    CHECK (c.widthBands == 3 && c.widthItemsLeftOut == 0 && pdsp::link::decodeWidth (c.text, none));
    CHECK (c.bands == 1);
}

TEST (copy_all_takes_the_ceiling_alone_when_the_plan_has_only_one)
{
    using L = themis::Level;
    using T = themis::Topic;
    themis::MasterAdvice plan;
    auto ceiling = planItem (L::bad, T::clipping, "Lower the limiter ceiling by 0.6 dB");
    ceiling.limiter = { true, false, -1.0f, 0.0f };
    plan.items.push_back (ceiling);
    const auto c = themis::plancopy::copyAll (plan);
    pdsp::LinkLimiter got;
    CHECK (c.limiters == 1 && c.ceiling && !c.gain && pdsp::link::decodeLimiter (c.text, got) && got.hasCeiling && !got.hasGainChange);
    CHECK (c.text.find ("gainchange") == std::string::npos); // a ceiling alone writes no gain change
    CHECK (c.curves == 0); // no target given: no curve line, as the per-item COPY
    std::vector<pdsp::LinkBand> bands;
    pdsp::LinkCurve curve;
    CHECK (pdsp::link::decode (c.text, bands, &curve) && bands.empty() && !curve.valid());
}

TEST (copy_all_takes_the_first_gain_change_and_never_sums_them)
{
    using L = themis::Level;
    using T = themis::Topic;
    themis::MasterAdvice plan;
    auto first = planItem (L::bad, T::loudness, "Take about 2.5 dB off the limiter's gain");
    first.limiter = { false, true, 0.0f, -2.5f };
    auto second = planItem (L::bad, T::loudness, "Take about 1.0 dB off the limiter's gain");
    second.limiter = { false, true, 0.0f, -1.0f };
    plan.items = std::vector<themis::Advice> { first, second };
    const auto c = themis::plancopy::copyAll (plan);
    pdsp::LinkLimiter got;
    CHECK (c.limiters == 1 && c.gain && !c.ceiling && pdsp::link::decodeLimiter (c.text, got) && got.hasGainChange);
    CHECK_NEAR (got.gainChangeDb, -2.5, 0.01); // the first item's change only: -3.5 would be the sum
    CHECK_NEAR (c.gainDb, -2.5, 0.01);
}

int main()
{
    for (const auto& t : tests())
    {
        const int before = g_failures;
        std::printf ("[ RUN  ] %s\n", t.name);
        t.fn();
        std::printf ("[ %s ] %s\n", g_failures == before ? " OK " : "FAIL", t.name);
    }
    std::printf ("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
