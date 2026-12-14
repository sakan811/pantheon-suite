// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Analyze.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace olympus
{

// The master's live loudness (BS.1770-4): momentary (400 ms), short-term (3 s) and integrated since the last reset, gated.
// push runs on the audio thread, inside Session::lock, with the master output before the device clamp. prepare runs on the
// message thread under the same lock, so the filters are never changed while push runs. Nothing in push allocates or locks:
// the energies sit in fixed arrays, and the integrated value is read from a fixed histogram of the 100 ms blocks.
class LiveLoudness
{
public:
    static constexpr int kBlockMs = 100;          // one energy block; momentary and short-term are whole numbers of them
    static constexpr int kMomentaryBlocks = 4;    // 400 ms
    static constexpr int kShortTermBlocks = 30;   // 3 s
    static constexpr int kRingBlocks = 32;        // holds the short-term window
    static constexpr double kAbsoluteGateLufs = -70.0;
    static constexpr double kRelativeGateLu = -10.0;
    static constexpr double kBinLu = 0.1;         // histogram resolution
    static constexpr int kBins = 760;             // -70 .. +6 LUFS
    static constexpr double kSilenceLufs = -120.0;

    LiveLoudness()
    {
        clearState();
    }

    // Message thread (under Session::lock): the K-weighting for the session's rate; a rate of 0 turns the meter off.
    void prepare (double rate)
    {
        prepared = rate > 0.0 && std::isfinite (rate);
        blockSamples = prepared ? std::max (1, static_cast<int> (std::llround (0.001 * kBlockMs * rate))) : 1;
        filterL.prepare (prepared ? rate : 44100.0);
        filterR.prepare (prepared ? rate : 44100.0);
        clearState();
    }

    // Any thread: the state is cleared by the next push, on the audio thread.
    void requestReset() noexcept
    {
        resetRequested.store (true, std::memory_order_release);
    }

    // Audio thread. Non-finite samples count as 0.
    void push (const float* l, const float* r, int n) noexcept
    {
        if (! prepared || n <= 0 || l == nullptr || r == nullptr)
            return;
        if (resetRequested.exchange (false, std::memory_order_acq_rel))
            clearState();

        for (int i = 0; i < n; ++i)
        {
            const double kl = filterL.process (analyze::detail::sanitize (l[i]));
            const double kr = filterR.process (analyze::detail::sanitize (r[i]));
            blockEnergy += kl * kl + kr * kr;
            if (++blockFill >= blockSamples)
                finishBlock();
        }
    }

    // Any thread (relaxed reads of the atomics; -120 when nothing has been measured).
    double momentaryLufs() const noexcept { return momentary.load (std::memory_order_relaxed); }
    double shortTermLufs() const noexcept { return shortTerm.load (std::memory_order_relaxed); }
    double integratedLufs() const noexcept { return integrated.load (std::memory_order_relaxed); }

private:
    static double toLufs (double meanPower) noexcept
    {
        return meanPower > 1e-12 ? -0.691 + 10.0 * std::log10 (meanPower) : kSilenceLufs;
    }

    void clearState() noexcept
    {
        ring.fill (0.0);
        binEnergy.fill (0.0);
        binCount.fill (0);
        blockEnergy = 0.0;
        blockFill = 0;
        ringPos = 0;
        blocksSeen = 0;
        filterL.reset();
        filterR.reset();
        momentary.store (kSilenceLufs, std::memory_order_relaxed);
        shortTerm.store (kSilenceLufs, std::memory_order_relaxed);
        integrated.store (kSilenceLufs, std::memory_order_relaxed);
    }

    // The mean power of the newest `count` blocks (fewer while the meter is young).
    double meanOfNewest (int count) const noexcept
    {
        const int have = std::min (blocksSeen, count);
        if (have <= 0)
            return 0.0;
        double sum = 0.0;
        for (int k = 0; k < have; ++k)
            sum += ring[static_cast<size_t> ((ringPos - 1 - k + kRingBlocks) % kRingBlocks)];
        return sum / static_cast<double> (have);
    }

    void finishBlock() noexcept
    {
        const double z = blockEnergy / static_cast<double> (blockSamples);
        blockEnergy = 0.0;
        blockFill = 0;

        ring[static_cast<size_t> (ringPos)] = z;
        ringPos = (ringPos + 1) % kRingBlocks;
        blocksSeen = std::min (blocksSeen + 1, kRingBlocks);

        momentary.store (toLufs (meanOfNewest (kMomentaryBlocks)), std::memory_order_relaxed);
        shortTerm.store (toLufs (meanOfNewest (kShortTermBlocks)), std::memory_order_relaxed);

        // the absolute gate: a block at or below -70 LUFS is not in the histogram at all
        const double blockLufs = toLufs (z);
        if (z > 1e-12 && blockLufs > kAbsoluteGateLufs)
        {
            const int bin = std::min (kBins - 1, static_cast<int> ((blockLufs - kAbsoluteGateLufs) / kBinLu));
            binEnergy[static_cast<size_t> (bin)] += z;
            binCount[static_cast<size_t> (bin)] += 1;
        }

        // the relative gate: 10 LU under the mean of the blocks that passed the absolute one (BS.1770-4); a bin is judged at its centre
        double gate1Sum = 0.0;
        int64_t gate1Count = 0;
        for (int b = 0; b < kBins; ++b)
        {
            gate1Sum += binEnergy[static_cast<size_t> (b)];
            gate1Count += binCount[static_cast<size_t> (b)];
        }
        if (gate1Count <= 0)
        {
            integrated.store (kSilenceLufs, std::memory_order_relaxed);
            return;
        }
        const double relativeGate = toLufs (gate1Sum / static_cast<double> (gate1Count)) + kRelativeGateLu;
        double gate2Sum = 0.0;
        int64_t gate2Count = 0;
        for (int b = 0; b < kBins; ++b)
        {
            const double centre = kAbsoluteGateLufs + (b + 0.5) * kBinLu;
            if (centre >= relativeGate)
            {
                gate2Sum += binEnergy[static_cast<size_t> (b)];
                gate2Count += binCount[static_cast<size_t> (b)];
            }
        }
        integrated.store (gate2Count > 0 ? toLufs (gate2Sum / static_cast<double> (gate2Count)) : kSilenceLufs,
                          std::memory_order_relaxed);
    }

    bool prepared = false;
    int blockSamples = 1;
    analyze::detail::KWeightingFilter filterL, filterR;
    double blockEnergy = 0.0;
    int blockFill = 0;
    std::array<double, kRingBlocks> ring {};
    int ringPos = 0;
    int blocksSeen = 0;
    std::array<double, kBins> binEnergy {};
    std::array<int64_t, kBins> binCount {};
    std::atomic<bool> resetRequested { false };
    std::atomic<double> momentary { kSilenceLufs }, shortTerm { kSilenceLufs }, integrated { kSilenceLufs };
};

static_assert (std::atomic<double>::is_always_lock_free, "the live loudness is read from the timer without a lock");

} // namespace olympus
