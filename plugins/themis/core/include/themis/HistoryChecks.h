// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Common.h"
#include "FrameHistory.h"
#include "Fundamental.h"
#include "TonalAnalyzer.h"
#include "Translation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace themis
{
// Verdicts for the time graphs: each reads a window of FrameHistory frames (oldest first) and answers the question the
// graph is there for. Pure functions on the frames, so they are tested without a UI. Every limit is a hand-authored
// rule of thumb, not measured data, unless it says what it was measured on.
namespace history
{
inline constexpr int kMinFrames = 12; // ~1 s of frames: less than this is not worth a verdict

// Left/right level difference.
inline constexpr float kBalanceWarnDb = 0.5f, kBalanceBadDb = 1.5f;

// Bass fundamentals under this are beyond what phones, laptops and small monitors reproduce; a master whose bass
// lives there for more than kSubFloorWarnShare of the time depends on systems that can.
inline constexpr double kSubFloorHz = 40.0;
inline constexpr float kSubFloorWarnShare = 0.25f;

// Values of one series over a window, frames without a level left out.
struct Stats
{
    int n = 0;
    float mean = kHistoryFloorDb; // mean of the dB values
    float lo = kHistoryFloorDb, hi = kHistoryFloorDb;
    float p10 = kHistoryFloorDb, p90 = kHistoryFloorDb;
    float swingDb() const { return p90 - p10; }
};

template <typename Value> // Value: float (const FrameStats&)
Stats summarise (const FrameStats* frames, int n, Value&& value)
{
    std::vector<float> v;
    v.reserve (static_cast<size_t> (std::max (n, 0)));
    for (int i = 0; i < n; ++i)
        if (const float x = value (frames[i]); hasLevel (x))
            v.push_back (x);
    Stats s;
    s.n = static_cast<int> (v.size());
    if (v.empty())
        return s;
    std::sort (v.begin(), v.end());
    double sum = 0.0;
    for (const float x : v)
        sum += x;
    const auto at = [&] (double q) { return v[static_cast<size_t> (std::lround (q * static_cast<double> (v.size() - 1)))]; };
    s.mean = static_cast<float> (sum / static_cast<double> (v.size()));
    s.lo = v.front();
    s.hi = v.back();
    s.p10 = at (0.1);
    s.p90 = at (0.9);
    return s;
}

// Mean power of a series over the window, as dB (loud passages count for more than quiet ones, like a meter's
// long-term average). kHistoryFloorDb when no frame has a level.
template <typename Value>
float meanPowerDb (const FrameStats* frames, int n, Value&& value)
{
    double sum = 0.0;
    int count = 0;
    for (int i = 0; i < n; ++i)
        if (const float x = value (frames[i]); hasLevel (x))
        {
            sum += dbToPower (x);
            ++count;
        }
    return count > 0 ? static_cast<float> (powerToDb (sum / count, 1.0e-12)) : kHistoryFloorDb;
}

// ---- level between sections (the BANDS tab, and the plan's item for the low end) ------------------
// The level of each range over stretches of about 4 s: long enough that the notes and the kick in them average out, which a single frame does
// not do. Only the low end is judged, because the other ranges follow the arrangement (by 6 to 9 dB in three of ten finished recordings).
// Its limit was measured on those ten and on copies with the bass 8 dB up every other 12 s: where there is real bass the sound ones move by up
// to 4.8 dB, and four of the five faulty ones by 5.6 dB or more. Without real bass any piece moves far more, so there is no verdict.
inline constexpr int kSectionFrames = 47, kMinSections = 6;
inline constexpr float kSectionWarnDb = 5.5f;
inline constexpr float kRealPartDb = -7.0f;      // a range's mean power against the whole spectrum's: under this it is no real part of the sound
inline constexpr float kSoundingRangeDb = 50.0f; // a frame this far under the loudest one is a gap
inline constexpr float kSectionRangeDb = 10.0f;  // a stretch this far under the loudest one is a fade or a quiet opening, not a section to match

struct SwingReport
{
    bool have = false;
    bool heardEnough = false; // without `have`: there was sound for long enough, but too little of it near the loudest stretch
    // Of the ranges that are a real part of the sound (there is always one); a swing is the 90th minus the 10th percentile of the stretches.
    int widest = 0;
    float swingDb = 0.0f;
    int steadiest = 0;
    float steadiestDb = 0.0f;
    // The low range, when it is one of them: the only one with a verdict.
    bool haveLow = false;
    float lowDb = 0.0f;
    Level level = Level::good;
};

inline SwingReport analyseSwing (const FrameStats* frames, int n)
{
    const auto whole = [] (const FrameStats& f) { return f.energy (Signal::stereo, kAllRanges); };
    float loudest = kHistoryFloorDb;
    for (int i = 0; i < n; ++i)
        loudest = std::max (loudest, whole (frames[i]));

    using Powers = std::array<double, kNumEnergyColumns>;
    std::vector<Powers> stretches;
    Powers now {};
    double top = 0.0;
    int count = 0;
    for (int i = 0; i < n; ++i)
    {
        if (!hasLevel (whole (frames[i])) || whole (frames[i]) < loudest - kSoundingRangeDb)
            continue;
        for (int c = 0; c < kNumEnergyColumns; ++c)
            now[static_cast<size_t> (c)] += dbToPower (frames[i].energy (Signal::stereo, c));
        if (++count == kSectionFrames)
        {
            stretches.push_back (now);
            top = std::max (top, now[kAllRanges]);
            now = {};
            count = 0;
        }
    }
    SwingReport r;
    r.heardEnough = static_cast<int> (stretches.size()) >= kMinSections;
    stretches.erase (std::remove_if (stretches.begin(), stretches.end(), [top] (const Powers& p) { return p[kAllRanges] < top * dbToPower (-kSectionRangeDb); }),
                     stretches.end());

    if (static_cast<int> (stretches.size()) < kMinSections)
        return r;
    for (int c = 0; c < kNumEnergyRanges; ++c)
    {
        double sum = 0.0, all = 0.0;
        std::vector<double> levels;
        for (const auto& p : stretches)
        {
            const double x = p[static_cast<size_t> (c)];
            sum += x;
            all += p[kAllRanges];
            levels.push_back (powerToDb (x / kSectionFrames, 1.0e-12));
        }
        if (sum < all * dbToPower (kRealPartDb))
            continue;
        std::sort (levels.begin(), levels.end());
        // Between the two nearest values: with so few of them, the nearest one alone would weigh the loud end and the quiet end differently.
        const auto at = [&] (double q) {
            const double x = q * static_cast<double> (levels.size() - 1);
            const auto k = std::min (static_cast<size_t> (x), levels.size() - 2);
            return levels[k] + (x - static_cast<double> (k)) * (levels[k + 1] - levels[k]);
        };
        const auto swing = static_cast<float> (at (0.9) - at (0.1));
        if (c == 0)
        {
            r.haveLow = true;
            r.lowDb = swing;
            r.level = swing > kSectionWarnDb ? Level::warn : Level::good;
        }
        if (!r.have || swing > r.swingDb)
        {
            r.widest = c;
            r.swingDb = swing;
        }
        if (!r.have || swing < r.steadiestDb)
        {
            r.steadiest = c;
            r.steadiestDb = swing;
        }
        r.have = true;
    }
    return r;
}

// What the BANDS tab says of it.
inline std::string swingText (const SwingReport& r)
{
    if (!r.have)
        return r.heardEnough ? "Too few stretches are near the loudest one in level to compare sections." : "Comparing sections takes about 25 s of sound.";
    if (r.level != Level::good)
        return format ("LOW moves %.1f dB between sections: match the bass level if that is not meant.", static_cast<double> (r.lowDb));
    if (r.widest == r.steadiest)
        return format ("%s moves %.1f dB between sections.", kEnergyRanges[r.widest].name, static_cast<double> (r.swingDb));
    return format ("%s moves most: %.1f dB between sections; %s is steadiest at %.1f dB.", kEnergyRanges[r.widest].name, static_cast<double> (r.swingDb),
                   kEnergyRanges[r.steadiest].name, static_cast<double> (r.steadiestDb));
}

// ---- mid / side (width) ----------------------------------------------------------------------
struct WidthReport
{
    bool have = false;
    float sideMinusMidDb = 0.0f; // mean side level against mean mid level: very negative is narrow, 0 dB is as wide as it is centred
    float monoLossDb = 0.0f;     // what a sum to mono loses of the signal's power: 10 log10 (1 + S / M)
    Level level = Level::good;
};

// The mono-loss limits are the ones the mono-fold readouts use: the low range is held to the tighter low-end limits, the
// whole spectrum to the overall ones, and the other ranges to the single-band ones.
inline float monoWarnDb (int column)
{
    return column == 0 ? translation::kLowMonoWarnDb : column == kAllRanges ? translation::kMonoWarnDb : translation::kBandMonoWarnDb;
}
inline float monoBadDb (int column)
{
    return column == 0 ? translation::kLowMonoBadDb : column == kAllRanges ? translation::kMonoBadDb : translation::kBandMonoBadDb;
}
inline Level monoLossLevel (int column, float lossDb) { return translation::classify (lossDb, monoWarnDb (column), monoBadDb (column)); }

inline WidthReport analyseWidth (const FrameStats* frames, int n, int column)
{
    WidthReport r;
    const float mid = meanPowerDb (frames, n, [column] (const FrameStats& f) { return f.energy (Signal::mid, column); });
    const float side = meanPowerDb (frames, n, [column] (const FrameStats& f) { return f.energy (Signal::side, column); });
    if (n < kMinFrames || !hasLevel (mid) || !hasLevel (side))
        return r;
    r.have = true;
    r.sideMinusMidDb = side - mid;
    r.monoLossDb = static_cast<float> (10.0 * std::log10 (1.0 + dbToPower (r.sideMinusMidDb)));
    r.level = monoLossLevel (column, r.monoLossDb);
    return r;
}

// How far the side signal of this column has to come down for a sum to mono to lose no more than the warning limit: the
// amount a width item asks for, computed from the measurement (0 when it is already inside the limit).
inline float sideCutToMonoOkDb (const WidthReport& r, int column)
{
    if (!r.have)
        return 0.0f;
    const double okRatio = std::pow (10.0, static_cast<double> (monoWarnDb (column)) / 10.0) - 1.0; // the side-to-mid power ratio at the limit
    return std::max (0.0f, r.sideMinusMidDb - static_cast<float> (10.0 * std::log10 (okRatio)));
}

// ---- left / right (balance) ------------------------------------------------------------------
struct BalanceReport
{
    bool have = false;
    float leftMinusRightDb = 0.0f;
    Level level = Level::good;
};

inline BalanceReport analyseBalance (const FrameStats* frames, int n, int column)
{
    BalanceReport r;
    const float left = meanPowerDb (frames, n, [column] (const FrameStats& f) { return f.energy (Signal::left, column); });
    const float right = meanPowerDb (frames, n, [column] (const FrameStats& f) { return f.energy (Signal::right, column); });
    if (n < kMinFrames || !hasLevel (left) || !hasLevel (right))
        return r;
    r.have = true;
    r.leftMinusRightDb = left - right;
    r.level = translation::classify (std::abs (r.leftMinusRightDb), kBalanceWarnDb, kBalanceBadDb);
    return r;
}

// ---- peaks and clipping ----------------------------------------------------------------------
namespace clip
{
inline constexpr float kTruePeakWarnDb = -1.0f; // the usual streaming-delivery ceiling: above it lossy encoding can clip; the default of the user's ceiling
inline constexpr float kTruePeakBadDb = 0.0f;
inline constexpr float kMinCeilingDb = -6.0f; // the range the user can set the ceiling in (the plugin's parameter takes it from here)

// A master with flat-topped clips, samples at 0 dBFS or inter-sample peaks over 0 dBTP is bad; one that is merely above the
// ceiling (-1 dBTP unless the user set another) is a warning.
inline Level level (float truePeakDb, uint64_t clipEvents, uint64_t overSamples, float ceilingDb = kTruePeakWarnDb)
{
    if (clipEvents > 0 || overSamples > 0)
        return Level::bad;
    return translation::classify (truePeakDb, std::min (ceilingDb, kTruePeakBadDb), kTruePeakBadDb);
}
} // namespace clip

// ---- DC offset (ClipTotals::dcOffsetDb: the mean of the samples since the reset) ------------------
// Rules of thumb: at kWarnDb the offset is worth removing (it costs headroom on one side and clicks at the track's start and
// end), at kBadDb those clicks are audible and every dynamics processor after it works unevenly.
namespace dc
{
inline constexpr float kWarnDb = -60.0f, kBadDb = -40.0f;
// A mean is only an offset once it has been averaged over many cycles of the lowest note: a full-scale 20 Hz tone averaged
// over this long reads under kWarnDb by itself (test dc_offset_is_measured_and_advised).
inline constexpr double kMinSeconds = 20.0;
inline Level level (float offsetDb) { return offsetDb >= kBadDb ? Level::bad : offsetDb >= kWarnDb ? Level::warn : Level::good; }
} // namespace dc

struct PeakReport
{
    bool have = false;
    float samplePeakDb = kHistoryFloorDb, truePeakDb = kHistoryFloorDb;
    uint64_t clipEvents = 0, clipSamples = 0, overSamples = 0;
    int clippedFrames = 0;
    Level level = Level::good;
};

inline PeakReport analysePeaks (const FrameStats* frames, int n, float ceilingDb = clip::kTruePeakWarnDb)
{
    PeakReport r;
    for (int i = 0; i < n; ++i)
    {
        const auto& f = frames[i];
        r.samplePeakDb = std::max (r.samplePeakDb, f.samplePeakDb);
        r.truePeakDb = std::max (r.truePeakDb, f.truePeakDb);
        r.clipEvents += static_cast<uint64_t> (f.clipEvents);
        r.clipSamples += static_cast<uint64_t> (f.clipSamples);
        r.overSamples += static_cast<uint64_t> (f.overSamples);
        r.clippedFrames += f.clipped() ? 1 : 0;
    }
    r.have = n >= kMinFrames && hasLevel (r.truePeakDb);
    r.level = clip::level (r.truePeakDb, r.clipEvents, r.overSamples, ceilingDb);
    return r;
}

// ---- crest factor over time (CREST) ----------------------------------------------------------
// Rules of thumb, not measured data: a master whose median crest sits under kCrestLowDb has its peaks barely above its
// average (squashed by a limiter or compressor); one over kCrestHighDb is dynamic. Suggested starting values; a master can be
// either on purpose. A sine reads about 3 dB, a square wave 0 dB.
inline constexpr float kCrestLowDb = 8.0f, kCrestHighDb = 12.0f;

enum class Crest { low, typical, high };

// Crest factor of one frame in dB: its sample peak over the RMS of both channels, both read over the same samples (the peak
// and the RMS of the clip window; the spectrum's whole-band level spans the analyser's longer FFT window, so it is not used
// here). kHistoryFloorDb when the frame has no level to measure, so silence is never a crest.
inline float crestDb (const FrameStats& f)
{
    const float rms = f.peakWindowRmsDb;
    if (!hasLevel (rms) || !hasLevel (f.samplePeakDb))
        return kHistoryFloorDb;
    return f.samplePeakDb - rms;
}

struct CrestReport
{
    bool have = false;
    float medianDb = 0.0f; // median of the frames with a crest
    Crest crest = Crest::typical;
    Level level = Level::good; // squashed is a warning; typical and dynamic are readings, not faults
};

inline CrestReport analyseCrest (const FrameStats* frames, int n)
{
    CrestReport r;
    std::vector<float> v;
    v.reserve (static_cast<size_t> (std::max (n, 0)));
    for (int i = 0; i < n; ++i)
        if (const float c = crestDb (frames[i]); hasLevel (c))
            v.push_back (c);
    if (n < kMinFrames || static_cast<int> (v.size()) < kMinFrames)
        return r;
    std::sort (v.begin(), v.end());
    r.have = true;
    r.medianDb = v[static_cast<size_t> (std::lround (0.5 * static_cast<double> (v.size() - 1)))];
    r.crest = r.medianDb < kCrestLowDb ? Crest::low : r.medianDb > kCrestHighDb ? Crest::high : Crest::typical;
    r.level = r.crest == Crest::low ? Level::warn : Level::good;
    return r;
}

// ---- loudness over time (LOUDNESS) -----------------------------------------------------------
// Rules of thumb. The zone is a band of +/- kLoudnessZoneLu around the delivery target: 1 LU is a suggested width for "on
// target", not a standard. A master spends time outside it on purpose sometimes, so the verdict only warns when most of the
// window is outside, or when the sections spread widely.
inline constexpr float kLoudnessZoneLu = 1.0f;
inline constexpr float kLoudnessOutsideWarnShare = 0.5f; // warn when more than this share of the time is outside the zone
inline constexpr float kLoudnessSpreadWarnLu = 6.0f;

struct LoudnessReport
{
    bool have = false;
    float withinShare = 0.0f, aboveShare = 0.0f, belowShare = 0.0f; // shares of the measured frames; they sum to 1
    float spreadLu = 0.0f;                                          // 90th minus 10th percentile of the short-term values
    Level level = Level::good;
};

// The share of the window that the short-term loudness spends within the zone around targetLufs, above it and below it.
// Frames with no short-term value (the first 3 s, digital silence) are left out.
inline LoudnessReport analyseLoudness (const FrameStats* frames, int n, float targetLufs)
{
    LoudnessReport r;
    if (n < kMinFrames)
        return r;
    int within = 0, above = 0, below = 0;
    for (int i = 0; i < n; ++i)
    {
        const float v = frames[i].shortTermLufs;
        if (!hasLevel (v))
            continue;
        if (v > targetLufs + kLoudnessZoneLu)
            ++above;
        else if (v < targetLufs - kLoudnessZoneLu)
            ++below;
        else
            ++within;
    }
    const int measured = within + above + below;
    if (measured < kMinFrames)
        return r;
    const auto spread = summarise (frames, n, [] (const FrameStats& f) { return f.shortTermLufs; });
    r.have = true;
    r.withinShare = static_cast<float> (within) / static_cast<float> (measured);
    r.aboveShare = static_cast<float> (above) / static_cast<float> (measured);
    r.belowShare = static_cast<float> (below) / static_cast<float> (measured);
    r.spreadLu = spread.swingDb();
    const bool mostlyOutside = r.aboveShare + r.belowShare > kLoudnessOutsideWarnShare;
    r.level = mostlyOutside || r.spreadLu > kLoudnessSpreadWarnLu ? Level::warn : Level::good;
    return r;
}

// ---- bass fundamental ------------------------------------------------------------------------
struct BassReport
{
    bool have = false;
    int tracked = 0;                     // frames with a tonal bass
    double lowHz = 0.0, medianHz = 0.0, highHz = 0.0; // 5th, 50th and 95th percentile of the fundamental (note onsets mis-track now and then, so not min / max)
    std::array<float, 3> share {};       // share of tracked frames per fundamental::Balance
    fundamental::Balance dominant = fundamental::Balance::balanced;
    float medianTiltDb = 0.0f;
    float belowFloorShare = 0.0f;        // share of tracked frames with a fundamental under kSubFloorHz
    Level balanceLevel = Level::good;    // balanced is good, anything else is worth a look
    Level floorLevel = Level::good;
};

inline BassReport analyseBass (const FrameStats* frames, int n)
{
    BassReport r;
    std::vector<double> hz;
    std::vector<float> tilt;
    for (int i = 0; i < n; ++i)
    {
        if (!frames[i].hasFundamental())
            continue;
        hz.push_back (frames[i].f0Hz);
        const float t = fundamental::tiltDb (frames[i]);
        tilt.push_back (t);
        ++r.share[static_cast<size_t> (fundamental::balanceOf (t))];
    }
    r.tracked = static_cast<int> (hz.size());
    if (n < kMinFrames || r.tracked < kMinFrames / 2)
        return r;
    r.have = true;
    std::sort (hz.begin(), hz.end());
    std::sort (tilt.begin(), tilt.end());
    const auto percentile = [&] (double q) { return hz[static_cast<size_t> (std::lround (q * static_cast<double> (hz.size() - 1)))]; };
    r.lowHz = percentile (0.05);
    r.medianHz = percentile (0.5);
    r.highHz = percentile (0.95);
    r.medianTiltDb = tilt[tilt.size() / 2];
    for (auto& s : r.share)
        s /= static_cast<float> (r.tracked);
    r.dominant = static_cast<fundamental::Balance> (std::max_element (r.share.begin(), r.share.end()) - r.share.begin());
    r.belowFloorShare = static_cast<float> (std::count_if (hz.begin(), hz.end(), [] (double f) { return f < kSubFloorHz; })) / static_cast<float> (hz.size());
    r.balanceLevel = r.dominant == fundamental::Balance::balanced ? Level::good : Level::warn;
    r.floorLevel = r.belowFloorShare > kSubFloorWarnShare ? Level::warn : Level::good;
    return r;
}
} // namespace history
} // namespace themis
