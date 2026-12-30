// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Analyze.h"

#include <pantheon/dsp/KWeighting.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace olympus
{

// The master's live loudness (BS.1770-4): momentary (400 ms), short-term (3 s) and integrated since the last reset, gated.
// push runs on the audio thread, inside Session::lock, with the master output before the device clamp. prepare runs on the
// message thread under the same lock, so the filters are never changed while push runs. A block that missed the lock is kept by pushLater
// (audio thread, no lock) and measured by the next push. Nothing in push allocates or locks:
// the energies sit in fixed arrays, and the integrated value is read from a fixed histogram of the 400 ms blocks (one every 100 ms).
class LiveLoudness
{
public:
    static constexpr int kBlockMs = 100;          // one step; momentary and short-term are whole numbers of them
    static constexpr int kMomentaryBlocks = 4;    // 400 ms
    static constexpr int kShortTermBlocks = 30;   // 3 s
    static constexpr int kRingBlocks = 32;        // holds the short-term window
    static constexpr double kAbsoluteGateLufs = -70.0;
    static constexpr double kRelativeGateLu = -10.0;
    static constexpr double kBinLu = 0.1;         // histogram resolution
    static constexpr int kBins = 760;             // -70 .. +6 LUFS
    static constexpr double kSilenceLufs = -120.0;

    static constexpr int kLaterFrames = 65536;    // the missed blocks kept for the next push: over a second at 48 kHz

    LiveLoudness()
    {
        laterL.resize (kLaterFrames);
        laterR.resize (kLaterFrames);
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
        {
            clearState();
            later = 0;
        }
        else if (clearBeforeLater)
            clearState();
        clearBeforeLater = false;
        const int kept = std::exchange (later, 0);
        measure (laterL.data(), laterR.data(), kept);
        measure (l, r, n);
    }

    // Audio thread, without the lock: a block that push cannot measure now. What does not fit is left out.
    void pushLater (const float* l, const float* r, int n) noexcept
    {
        if (l == nullptr || r == nullptr)
            return;
        if (resetRequested.exchange (false, std::memory_order_acq_rel))
        {
            clearBeforeLater = true;
            later = 0;
        }
        n = std::min (n, kLaterFrames - later);
        if (n <= 0)
            return;
        std::copy (l, l + n, laterL.begin() + later);
        std::copy (r, r + n, laterR.begin() + later);
        later += n;
    }

    // Any thread (relaxed reads of the atomics; -120 when nothing has been measured).
    double momentaryLufs() const noexcept { return momentary.load (std::memory_order_relaxed); }
    double shortTermLufs() const noexcept { return shortTerm.load (std::memory_order_relaxed); }
    double integratedLufs() const noexcept { return integrated.load (std::memory_order_relaxed); }

private:
    void measure (const float* l, const float* r, int n) noexcept
    {
        for (int i = 0; i < n; ++i)
        {
            const double kl = filterL.process (analyze::detail::sanitize (l[i]));
            const double kr = filterR.process (analyze::detail::sanitize (r[i]));
            blockEnergy += kl * kl + kr * kr;
            if (++blockFill >= blockSamples)
                finishBlock();
        }
    }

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

        // the gating block of BS.1770-4: the last 400 ms, a new one every 100 ms, none before the first 400 ms are full. The absolute gate: one at
        // or below -70 LUFS is not in the histogram at all
        const double gated = blocksSeen >= kMomentaryBlocks ? meanOfNewest (kMomentaryBlocks) : 0.0;
        const double blockLufs = toLufs (gated);
        if (gated > 1e-12 && blockLufs > kAbsoluteGateLufs)
        {
            const int bin = std::min (kBins - 1, static_cast<int> ((blockLufs - kAbsoluteGateLufs) / kBinLu));
            binEnergy[static_cast<size_t> (bin)] += gated;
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

    std::vector<float> laterL, laterR;   // pushLater's, audio thread only
    int later = 0;
    bool clearBeforeLater = false;       // a reset came before what is kept there
    bool prepared = false;
    int blockSamples = 1;
    pdsp::KWeighting filterL, filterR;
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
