// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The plugin windows and the audio callback.

#include "MainComponentShared.h"

namespace olympus::gui
{
// ---- PluginWindow ------------------------------------------------------------------------------------------------------------
struct PluginWindow::FrameConstrainer : public juce::ComponentBoundsConstrainer
{
    FrameConstrainer (PluginWindow& o, juce::ComponentBoundsConstrainer* i) : owner (o), inner (i)
    {
        syncLimits (0, 0);
    }

    void syncLimits (int extraW, int extraH)
    {
        if (inner == nullptr)
            return;
        constexpr int kInfiniteLimit = 0x3fffffff;
        const int minW = inner->getMinimumWidth() < kInfiniteLimit ? inner->getMinimumWidth() + extraW : inner->getMinimumWidth();
        const int minH = inner->getMinimumHeight() < kInfiniteLimit ? inner->getMinimumHeight() + extraH : inner->getMinimumHeight();
        const int maxW = inner->getMaximumWidth() < kInfiniteLimit ? inner->getMaximumWidth() + extraW : inner->getMaximumWidth();
        const int maxH = inner->getMaximumHeight() < kInfiniteLimit ? inner->getMaximumHeight() + extraH : inner->getMaximumHeight();
        setSizeLimits (minW, minH, maxW, maxH);
    }

    void checkBounds (juce::Rectangle<int>& bounds,
                      const juce::Rectangle<int>& previousBounds,
                      const juce::Rectangle<int>& limits,
                      bool isStretchingTop,
                      bool isStretchingLeft,
                      bool isStretchingBottom,
                      bool isStretchingRight) override
    {
        if (inner == nullptr)
            return;

        int extraW = 0, extraH = 0;
        if (auto* peer = owner.getPeer())
        {
            const auto f = peer->getFrameSize();
            extraW = f.getLeftAndRight();
            extraH = f.getTopAndBottom();
        }
        else
        {
            const auto b = owner.getBorderThickness();
            extraW = b.getLeftAndRight();
            extraH = b.getTopAndBottom() + (owner.isUsingNativeTitleBar() ? 0 : owner.getTitleBarHeight());
        }

        syncLimits (extraW, extraH);

        juce::Rectangle<int> contentBounds (0, 0,
                                            juce::jmax (1, bounds.getWidth() - extraW),
                                            juce::jmax (1, bounds.getHeight() - extraH));
        const juce::Rectangle<int> prevContent (0, 0,
                                                juce::jmax (1, previousBounds.getWidth() - extraW),
                                                juce::jmax (1, previousBounds.getHeight() - extraH));
        const juce::Rectangle<int> contentLimits (0, 0,
                                                  juce::jmax (1, limits.getWidth() - extraW),
                                                  juce::jmax (1, limits.getHeight() - extraH));

        inner->checkBounds (contentBounds, prevContent, contentLimits,
                            isStretchingTop, isStretchingLeft, isStretchingBottom, isStretchingRight);

        const int newW = contentBounds.getWidth() + extraW;
        const int newH = contentBounds.getHeight() + extraH;
        if (isStretchingLeft)
            bounds.setX (previousBounds.getRight() - newW);
        if (isStretchingTop)
            bounds.setY (previousBounds.getBottom() - newH);
        bounds.setSize (newW, newH);
    }

    void resizeStart() override
    {
        owner.clearPendingInitialCenter();
        if (inner != nullptr)
            inner->resizeStart();
    }
    void resizeEnd() override { if (inner != nullptr) inner->resizeEnd(); }

    PluginWindow& owner;
    juce::ComponentBoundsConstrainer* inner = nullptr;
};

PluginWindow::PluginWindow (const juce::String& title, juce::AudioProcessorEditor* editor, std::function<void()> closed,
                            bool addToDesktop, juce::Component* centreAround)
    : juce::DocumentWindow (title, colours::background, juce::DocumentWindow::closeButton, addToDesktop),
      onClosed (std::move (closed)),
      centerTarget (centreAround),
      pendingInitialCenter (addToDesktop)
{
    setUsingNativeTitleBar (true);
    setContentOwned (editor, true);
    if (editor != nullptr && editor->getConstrainer() != nullptr)
    {
        frameConstrainer = std::make_unique<FrameConstrainer> (*this, editor->getConstrainer());
        setConstrainer (frameConstrainer.get());
    }
    setResizable (editor != nullptr && editor->isResizable(), false);
    setAlwaysOnTop (false);
    // Only a window put on the desktop is placed and shown. Centring asks the displays for the primary one, which a bare X server
    // (CI) does not have: getPrimaryDisplay() is null there and the checks, which build windows with addToDesktop = false, crashed.
    if (addToDesktop)
    {
        centreNow();
        {
            const juce::ScopedValueSetter<bool> guard (centeringNow, true);
            setVisible (true);
        }
        juce::Component::SafePointer<PluginWindow> safeThis (this);
        juce::Timer::callAfterDelay (400, [safeThis]
        {
            if (safeThis != nullptr)
                safeThis->pendingInitialCenter = false;
        });
    }
}

PluginWindow::~PluginWindow()
{
    setConstrainer (nullptr);
}

void PluginWindow::centreNow()
{
    const juce::ScopedValueSetter<bool> guard (centeringNow, true);
    centreAroundComponent (centerTarget.getComponent(), getWidth(), getHeight());
}

void PluginWindow::childBoundsChanged (juce::Component* child)
{
    juce::DocumentWindow::childBoundsChanged (child);
    if (pendingInitialCenter && child == getContentComponent() && getWidth() > 0 && getHeight() > 0)
        centreNow();
}

void PluginWindow::moved()
{
    juce::DocumentWindow::moved();
    if (! centeringNow)
        pendingInitialCenter = false;
}

// ---- audio -------------------------------------------------------------------------------------------------------------------
// The callback plays the session block by block. A block never crosses the loop's end: it is cut there, and the rest comes from the
// loop's start. Without a loop the playback stops at the end of the audio (the longest track, and the latency of its chains). While a take
// runs, neither happens: the loop does not wrap and the playhead goes on past the end of the audio. The click with no audio has no end to
// stop at either: it runs free until the click goes off.
// Software input monitoring (F6), with the transport not rolling: writes [from, numSamples) of the block with what the monitoring tracks hear.
// The playhead does not move and no click is played. Each chunk runs the stopped pass and then the headphones' chain, as playback does.
void MainComponent::Source::monitorFrom (const juce::AudioSourceChannelInfo& info, int from, juce::int64 held)
{
    for (int at = from; at < info.numSamples; at += kBlockSize)
    {
        const int n = juce::jmin (kBlockSize, info.numSamples - at);
        chunk.setSize (2, n, false, false, true);
        owner.session.liveInputOffset = info.startSample + at;
        owner.session.processMonitoringOnly (chunk, held);
        owner.session.processMonitor (chunk);
        copyStereoToOutput (info, info.startSample + at, chunk, n);
    }
}

// A linear fade out over `count` output frames from `from` (every channel): it falls from (count - 1) / count to exactly 0 on its last frame,
// so a stop's tail ends on silence. Audio thread.
void MainComponent::Source::rampOutput (const juce::AudioSourceChannelInfo& info, int from, int count) const
{
    if (info.buffer == nullptr || count <= 0)
        return;
    const float size = (float) count;
    for (int ch = 0; ch < info.buffer->getNumChannels(); ++ch)
    {
        auto* d = info.buffer->getWritePointer (ch);
        if (d == nullptr)
            continue;
        d += info.startSample + from;
        for (int j = 0; j < count; ++j)
            d[j] *= (float) (count - 1 - j) / size;
    }
}

// Audio thread. A start or a locate begins a fade in. The latency is read now, from the copy syncTransport keeps (0 when there is none).
void MainComponent::Source::beginFade()
{
    fadeDelay = juce::jmax (0, joinDelay.load() + monitorDelay.load());
    fadeAge = 0;
    fading = true;
    owner.session.settleMonitor();   // a switch of CORRECTION made while stopped is not crossed over here
}

// Audio thread. The lines' clear did not happen in this block (the lock was missed, so the delayed audio is not the cleared lines'): the frames
// are muted and the fade in counts from the frame after them, so it starts from the block that clears the lines.
void MainComponent::Source::restartFade (const juce::AudioSourceChannelInfo& info, int from, int count)
{
    if (info.buffer != nullptr && count > 0)
        clearOutputRange (*info.buffer, info.startSample + from, count);
    fadeAge = 0;
    fading = true;
}

// Audio thread. Applies the pending fade in to `count` frames from `from`, and counts them. The counter persists across blocks, so a latency
// longer than a block is held in every block it covers.
void MainComponent::Source::fadeInFrames (const juce::AudioSourceChannelInfo& info, int from, int count)
{
    if (! fading || info.buffer == nullptr || count <= 0)
        return;
    const int end = fadeDelay + transport::kDeclickSamples;
    for (int ch = 0; ch < info.buffer->getNumChannels(); ++ch)
    {
        auto* d = info.buffer->getWritePointer (ch);
        if (d == nullptr)
            continue;
        d += info.startSample + from;
        for (int j = 0; j < count; ++j)
            d[j] *= fadeInGain (fadeAge + j, fadeDelay);
    }
    fadeAge = juce::jmin (end, fadeAge + count);
    fading = fadeAge < end;
}

// Audio thread. Renders `count` frames of the rolling transport into the output from block index `at`, from the playhead `pos`, which moves on
// past them. The take's loop and the loop's wrap run as in playback, and the end of the audio ends it (ended set; the caller decides what that means for playing).
int MainComponent::Source::renderRolling (const juce::AudioSourceChannelInfo& info, int at, int count, juce::int64& pos, const Span& span, bool& ended)
{
    int done = 0;
    while (done < count)
    {
        if (span.wrap && pos >= span.end)
        {
            pos = span.start;
            joins.expect (at + done + joinDelay.load() + monitorDelay.load());
        }
        else if (! span.wrap && ! span.recording && ! span.clickOnly && pos >= span.audioEnd)
        {
            ended = true;   // the caller stops the transport: a tail must not stop it (a Play pressed meanwhile stands)
            break;
        }
        const juce::int64 room = span.wrap ? span.end - pos : (span.recording || span.clickOnly) ? (juce::int64) count : span.audioEnd - pos;
        const int n = (int) juce::jmin ((juce::int64) juce::jmin (kBlockSize, count - done), room);
        chunk.setSize (2, n, false, false, true);
        owner.session.liveInputOffset = info.startSample + at + done;   // where this chunk's inputs start in the device block (Session::setLiveInputs)
        owner.session.processBlock (chunk, pos);
        owner.session.processMonitor (chunk); // the headphones' chain: playback only (Session::processMonitor)
        copyStereoToOutput (info, info.startSample + at + done, chunk, n);
        // the fade in is applied to what the transport renders, chunk by chunk, so it counts the frames the lines hold; a chunk that missed the
        // clear of the lines is muted and the fade starts again after it (with no latency the lines hold nothing, so nothing is muted)
        if (fadeDelay > 0 && owner.session.delayClearPending())
            restartFade (info, at + done, n);
        else
            fadeInFrames (info, at + done, n);
        pos += n;
        done += n;
    }
    return done;
}

// Audio thread. The rest of the count-in's clicks over `count` rolled frames from `from`: they come out late (countInDelay), so the last one may
// still sound, or only begin, when the take has begun. They go on top of what is rendered, after its fade in.
void MainComponent::Source::addCountInTail (const juce::AudioSourceChannelInfo& info, int from, int count)
{
    if (countInTail.load() <= 0 || info.buffer == nullptr)
        return;
    countInReading.store (true);
    // Both again, inside countInReading: a stop may have ended the tail, and a REC pressed while this block rolls may have just begun its count-in
    // (countInLeft is stored before countInTail), whose tail is not due before its clicks are.
    juce::int64 left = countInTail.load();
    if (countInLeft.load() > 0)
        left = 0;
    const int due = (int) juce::jmin (left, (juce::int64) count);
    for (int at = 0; at < due; at += kBlockSize)
    {
        const int m = juce::jmin (kBlockSize, due - at);
        chunk.setSize (2, m, false, false, true);
        chunk.clear();
        Session::addMetronomeWith (chunk, countInTotal - left + at, countInMap, true);
        const int channels = juce::jmin (2, info.buffer->getNumChannels());
        for (int ch = 0; ch < channels; ++ch)   // the click is the same in both channels, so a mono output takes it as it is
            if (info.buffer->getWritePointer (ch) != nullptr)
                info.buffer->addFrom (ch, info.startSample + from + at, chunk, ch, 0, m);
    }
    if (due > 0)
        countInTail.compare_exchange_strong (left, left - due);   // a stop that set it to 0 meanwhile stands
    countInReading.store (false);
}

// Audio thread. The transport's state machine (Transport.h) decides this block: a tail that fades out the last rendered frames (a stop, or the
// start of a locate), the clicks of a count-in, a start with a fade in or a locate's rest with one, and what is left is the monitoring tracks
// or silence. The playhead moves only when the transport renders, and then with the compare-exchange (a seek that landed meanwhile stands).
void MainComponent::Source::getNextAudioBlock (const juce::AudioSourceChannelInfo& info)
{
    using transport::Action;
    using transport::Event;
    const int n = info.numSamples;
    // A device restart (resetRun) makes the transport start again from Stopped, so this block fades in and the lines are cleared.
    if (resetRequested.exchange (false))
        state = transport::State::Stopped;
    // The event of this block. A halt (no tail), or a render that holds the session, ends it at once; a stop, or a count-in (which holds the
    // position), is a stop; a playhead that a seek moved since the last block is a jump; otherwise the transport plays on.
    const bool rendering = owner.session.renderRunning();
    const bool halted = haltRequested.exchange (false);
    Event event = Event::Play;
    if (halted || rendering)
        event = Event::Halt;
    else if (! playing.load() || countInLeft.load() > 0)
        event = Event::Stop;
    else if (state == transport::State::Rolling && position.load() != rolledTo)
        event = Event::Jump;
    const transport::Step step = transport::step (state, event);
    state = step.next;
    if (step.action == Action::Cut)
    {
        fading = false;   // a halt has no tail, and nothing it cut off fades in
        joins.reset();
    }

    // the loop, the end of the audio and the take's wrap, as this block sees them
    const bool recording = owner.recorder.isRecording();
    const bool takeLoop = recording && loopRecording.load();
    Span span;
    span.start = takeLoop ? takeLoopStart.load() : loopStart.load();
    span.end = takeLoop ? takeLoopEnd.load() : loopEnd.load();
    span.audioEnd = endOfAudio.load();
    span.clickOnly = metronomeOn.load() && span.audioEnd <= 0;
    span.recording = recording;
    // during a take only the REC-time flag wraps it: turning the LOOP off mid-take does not cut the take's passes short
    span.wrap = recording ? (loopRecording.load() && span.end > span.start) : (loopOn.load() && span.end > span.start);

    const juce::int64 loaded = position.load();
    juce::int64 pos = loaded;
    int done = 0;             // frames of the block that are written (the tail, the clicks, the transport)
    bool ended = false;       // the transport reached the end of the audio in this block
    bool rolls = false;       // the transport renders the block from `done` on

    bool tailEnded = false;   // the audio ended inside the tail: the tail does not stop the transport, but nothing follows it
    if (step.action == Action::FadeOut || step.action == Action::Locate)
    {
        // the tail: the last rendered frames, continued from rolledTo and faded out over L frames; the playhead does not move here
        const int L = juce::jmin (transport::kDeclickSamples, n);
        juce::int64 tailPos = rolledTo;
        // a fade in still pending (a start whose latency is not yet out) is in the rendered frames, so the tail keeps its gain (renderRolling)
        const int got = renderRolling (info, 0, L, tailPos, span, tailEnded);
        rampOutput (info, 0, L);
        fading = false;
        if (got < L && info.buffer != nullptr)
            clearOutputRange (*info.buffer, info.startSample + got, L - got);
        rolledTo = tailPos;
        done = L;
        joins.forgetFrom (L);   // the tail ends on silence, so a wrap that would come out after it is not heard
    }
    if (step.action == Action::Locate)
    {
        // the rest starts at the target: the delay lines and the synths are cleared first, then it fades in. The tail's end of the audio does not
        // cut the rest (it is at another place). With no frames left the machine waits in Stopped and the next block starts it.
        if (done < n)
        {
            owner.session.requestDelayClear (true);
            rolls = true;
            beginFade();
        }
        else
            state = transport::State::Stopped;
    }
    else if (step.action == Action::Start)
    {
        owner.session.requestDelayClear (position.load() != rolledTo);   // the lines hold an earlier run's audio; a moved playhead also resets the synths
        owner.session.liveLoudness.requestReset();
        rolls = true;
        beginFade();
    }
    else if (step.action == Action::Continue)
        rolls = true;

    // The count-in (F5): the click comes first in the block (after a tail). The clicks are not played: the position stays, and countInLeft
    // counts them down (a compare-exchange, so a stop that set it to 0 meanwhile stands). countInReading covers the read of countInMap,
    // which startRecording waits for. No allocation: the chunk is the preallocated one, cut at kBlockSize.
    bool clicked = false;
    if (playing.load() && done < n)
    {
        countInReading.store (true);
        const juce::int64 clickLeft = countInLeft.load();
        if (clickLeft > 0)
        {
            const int k = (int) juce::jmin (clickLeft, (juce::int64) (n - done));
            for (int at = 0; at < k; at += kBlockSize)
            {
                const int m = juce::jmin (kBlockSize, k - at);
                chunk.setSize (2, m, false, false, true);
                chunk.clear();
                // the monitored inputs come first, through the chain as playback runs it; the click goes on top of them, as before
                if (owner.session.anyMonitoring.load())
                {
                    owner.session.liveInputOffset = info.startSample + done + at;
                    owner.session.processMonitoringOnly (chunk, loaded);
                    owner.session.processMonitor (chunk);
                }
                Session::addMetronomeWith (chunk, countInTotal - clickLeft + at - countInDelay, countInMap, true);
                copyStereoToOutput (info, info.startSample + done + at, chunk, m);
            }
            clicked = true;
            done += k;
            juce::int64 expected = clickLeft;
            countInLeft.compare_exchange_strong (expected, clickLeft - k);
        }
        countInReading.store (false);
    }
    // the count-in ended in this block: the transport starts after its clicks, with a fade in
    if (! rolls && clicked && done < n && ! rendering && playing.load() && countInLeft.load() == 0)
    {
        owner.session.requestDelayClear (position.load() != rolledTo);   // a moved playhead also resets the synths
        owner.session.liveLoudness.requestReset();
        state = transport::State::Rolling;
        rolls = true;
        beginFade();
    }

    if (rolls && done < n)
    {
        const int got = renderRolling (info, done, n - done, pos, span, ended);   // the fade in is applied to the frames it renders
        addCountInTail (info, done, got);
        done += got;
        rolledTo = pos;   // what was rendered: a seek that lands from here on is a jump for the next block
        if (ended)
        {
            playing.store (false);   // the end of the audio stops the transport (what it ends on fades out: joins)
            state = transport::State::Stopped;
            fading = false;
            joins.expect (done);
        }
    }
    if (rolls)
    {
        // The playhead moves on from where this block started, and only from there: a seek or a rate's scaled write that landed while the block
        // was being built is the newer decision, so it stands and this one is dropped (a plain store here would swallow it).
        juce::int64 expected = loaded;
        position.compare_exchange_strong (expected, pos);
    }
    if (done < n)
    {
        // the transport is not rolling in the rest of this block: the monitoring tracks, or silence (the playhead stays where it is)
        if (owner.session.anyMonitoring.load())
            monitorFrom (info, done, pos);
        else
        {
            // nothing plays the notes while no track monitors or is an armed MIDI track: they are dropped now, not kept for a track armed later
            if (done == 0 && ! playing.load())
                owner.session.dropLiveMidi (n);
            if (info.buffer != nullptr)
                clearOutputRange (*info.buffer, info.startSample + done, n - done);
        }
    }
    if (info.buffer != nullptr)
        joins.process (info.buffer->getArrayOfWritePointers(), info.buffer->getNumChannels(), info.startSample, n);
}

// Audio thread. The device has no scratch to run the transport into, so this block's frames moved the playhead without a render (see
// deviceBlock). The state follows the move: a transport that starts this way starts with clean lines, and rolledTo is where it now is.
void MainComponent::Source::movedUnrendered()
{
    if (! playing.load())
        state = transport::State::Stopped;
    else if (state == transport::State::Stopped)
    {
        owner.session.requestDelayClear (false);
        state = transport::State::Rolling;
    }
    rolledTo = position.load();
}

// Audio thread. One device block: the inputs to the recorder, then the transport into the outputs. The take's first sample is the playhead
// of its first block, so the position is read here, before the block plays.
void MainComponent::DeviceCallback::deviceBlock (const float* const* in, int numIn, float* const* out, int numOut, int n)
{
    juce::ScopedNoDenormals noDenormals;   // the device's block: no subnormal slowdown in the plugins' or the mix's maths
    if (owner.deviceStarting.load())
    {
        // a take still runs (or its files are still opening) until the message thread ends it (applyDeviceStart): these frames are not
        // written, so they are counted as skipped, like the ones that arrive while the take's files open, and the stop reports them with
        // the rest of the missing head
        if (owner.recorder.isRecording() || owner.recordStarting.load())
            owner.recorder.countSkippedWhileOpening (n);
        if (out != nullptr && numOut > 0)
            for (int ch = 0; ch < numOut; ++ch)
                if (out[ch] != nullptr)
                    juce::FloatVectorOperations::clear (out[ch], n);
        return;
    }
    const AudioDiagnostics::Scope timing (owner.diag, n, owner.session.atomicSampleRate.load (std::memory_order_relaxed), out, numOut,
                                           owner.source.playing.load());
    // the take's first sample and its first write are one event: push() is given this block's playhead (read here, before the block plays)
    // and latches it itself, inside the busy scope Recorder::stop() waits for, so a stop cannot come between the write and its start.
    // The blocks that arrive while the take's files open are not written at all; they are counted, so the stop says how much of the head
    // is missing (Recorder::start makes the folder and the headers on this thread's caller, the message thread).
    // The count-in (F5) is read before the transport runs. Its clicks are not the take's: the meters get them (meterOnly), and what the take
    // gets is the input after the click, from the block the count-in ends in (the input pointers moved past it; the position is held, so
    // it is the take's first sample).
    const juce::int64 left = owner.source.countInLeft.load();
    if (owner.recordStarting.load())
        owner.recorder.countSkippedWhileOpening (n);
    else if (left >= n)
        owner.recorder.meterOnly (in, numIn, n);
    else if (left > 0)
    {
        owner.recorder.meterOnly (in, numIn, n);
        const float* shifted[Recorder::kMaxInputs];
        const int count = juce::jmin (numIn, Recorder::kMaxInputs);
        for (int i = 0; i < count; ++i)
            shifted[i] = in != nullptr && in[i] != nullptr ? in[i] + left : nullptr;
        owner.recorder.push (shifted, count, (int) (n - left), owner.source.position.load());
    }
    else
        owner.recorder.push (in, numIn, n, owner.source.position.load());
    if (! hasValidOutputChannel (out, numOut))
    {
        // no valid output channels at all: the transport still advances into the scratch, so a take on an input-only device runs
        // and the playhead advances with it.
        owner.diag.noOutput.fetch_add (1, std::memory_order_relaxed);
        for (int offset = 0; offset < n;)
        {
            const juce::SpinLock::ScopedTryLockType sl (scratchLock);
            const int cap = sl.isLocked() ? scratch.getNumSamples() : 0;
            if (cap > 0)
            {
                const int chunk = juce::jmin (n - offset, cap);
                juce::AudioSourceChannelInfo info (&scratch, 0, chunk);
                owner.source.getNextAudioBlock (info);   // advances the position itself
                offset += chunk;
            }
            else
            {
                const int chunk = juce::jmin (n - offset, kBlockSize);
                if (owner.source.playing.load())   // a stopped transport does not advance, as in the hit branch's getNextAudioBlock
                {
                    // a count-in's samples are not played, so the position stays for them (as getNextAudioBlock does)
                    juce::int64 left = owner.source.countInLeft.load();
                    const int held = (int) juce::jmin ((juce::int64) chunk, left);
                    if (held > 0)
                        owner.source.countInLeft.compare_exchange_strong (left, left - held);
                    juce::int64 expected = owner.source.position.load();
                    owner.source.position.compare_exchange_strong (expected, expected + chunk - held);
                }
                owner.source.movedUnrendered();   // nothing was rendered: the transport's state follows the move
                offset += chunk;
            }
        }
        return;
    }
    juce::AudioBuffer<float> buffer (out, numOut, n);
    juce::AudioSourceChannelInfo info (&buffer, 0, n);
    // Software input monitoring (F6): the device's inputs of this block by absolute number, for the transport's monitoring tracks. A stack
    // array, valid for this block and ended below; nothing is built while no track monitors. The scratch path above writes no output, so it
    // hands nothing over.
    if (owner.session.anyMonitoring.load())
    {
        const float* byInput[Recorder::kMaxInputs];
        for (int a = 0; a < Recorder::kMaxInputs; ++a)
            byInput[a] = owner.recorder.inputFor (in, numIn, a);
        owner.session.setLiveInputs (byInput, Recorder::kMaxInputs, n);
        owner.source.getNextAudioBlock (info);
        owner.session.setLiveInputs (nullptr, 0, 0);
    }
    else
        owner.source.getNextAudioBlock (info);
    // the device's output ceiling: no sample leaves above full scale (the mix is over 1.0 when the master is raised). Only this path is held:
    // the stems and mix.wav are rendered by Session::renderStems and stay float. The master's peak was read before this (Session::processBlock).
    // FloatVectorOperations::clip does not define NaN (SSE turns it into +1.0, full-scale DC), so each sample is limited here: NaN becomes 0,
    // an infinity the rail. No allocation, no lock.
    for (int ch = 0; ch < numOut; ++ch)
    {
        if (out[ch] == nullptr)
            continue;
        for (int i = 0; i < n; ++i)
        {
            const float x = out[ch][i];
            out[ch][i] = juce::jlimit (-1.0f, 1.0f, x == x ? x : 0.0f);
        }
    }
}

// Before the device's callbacks start (also when the device changes). A take cannot go on across a change of rate or block size, so it
// ends and the audio buffers (scratch, recorder) are prepared on the message thread (marshalled with callAsync if called from another thread).
void MainComponent::DeviceCallback::audioDeviceAboutToStart (juce::AudioIODevice* started)
{
    auto* mm = juce::MessageManager::getInstanceWithoutCreating();
    const bool onMessageThread = mm == nullptr || mm->isThisTheMessageThread();
    const bool hasDevice = started != nullptr;
    MainComponent::DeviceStart start;
    start.seq = ++owner.deviceStartSeq;
    start.hasDevice = hasDevice;
    start.refresh = ! onMessageThread;
    if (hasDevice)
    {
        start.rate = started->getCurrentSampleRate();
        start.bufSize = started->getCurrentBufferSizeSamples();
        start.activeInputs = started->getActiveInputChannels();
    }
    if (onMessageThread)
    {
        owner.applyDeviceStart (start);
        return;
    }
    owner.deviceStarting = true;   // silent outputs until the new device is prepared (applyDeviceStart lets go of it, or keeps it while it waits)
    const auto safe = juce::Component::SafePointer<MainComponent> (&owner);
    juce::MessageManager::callAsync ([safe, start]
    {
        if (safe != nullptr)
            safe->applyDeviceStart (start);
    });
}

// The message thread's part of a device start (see audioDeviceAboutToStart). Nothing here waits for the session's lock while a render holds
// it for its whole run: the start is kept and the timer tries again once the render is over, because the render's progress window needs this
// thread to paint and to answer Cancel. A take cannot be running during a render (a render refuses while REC runs, and this ends a take that
// a device change caught), so waiting costs nothing but the moment the new rate is adopted.
void MainComponent::applyDeviceStart (const DeviceStart& start)
{
    struct ClearStarting
    {
        MainComponent* s;
        std::uint64_t seq;
        bool keep = false;   // the start waits for a render: the silent-output guard stays set across the deferrals
        ~ClearStarting() { if (! keep && seq == s->deviceStartSeq.load()) s->deviceStarting = false; }
    } clear { this, start.seq };
    if (start.seq != deviceStartSeq.load())
    {
        // A newer start (or a device that stopped) took over: this one is stale, and only what it deferred itself is thrown away. The kept
        // start can be newer than this call (its lambda was queued before it and ran after), and nothing else would apply it: the timer
        // would find nothing to retry and the silent-output guard would stay set until the next device event.
        if (pendingDeviceStart.has_value() && pendingDeviceStart->seq == start.seq)
            pendingDeviceStart.reset();
        return;
    }
    if (session.renderRunning() || closingTake)
    {
        // a take's close holds the start like a render does: the new device's scratch and recorder wait until the close is over
        pendingDeviceStart = start;
        deviceStarting = true;   // the device is already the new one and its scratch and recorder are not: hold its blocks silent, and keep
                                 // the flag set across the deferrals (the timer's apply is what lets go of it)
        clear.keep = true;
        return;
    }
    pendingDeviceStart.reset();
    source.resetRun();   // the plugins are set up again below: the transport goes on with a fade in, as a restart would
    if (recorder.isRecording())
        stopRecording ("The audio device changed while recording: the take was kept up to where it changed.");
    readDevice();
    // the scheduler's workers join the device's workgroup (macOS), so their share of a block is scheduled with the device's callback; a device
    // that stopped leaves them none. The pool is made again after the rate is adopted (its real-time period is the device's), and before the
    // callbacks run. It is made again with no device too, so the old workers leave the old workgroup.
    if (! start.hasDevice)
    {
        session.setDeviceWorkgroup (juce::AudioWorkgroup {});
        return;
    }
    deviceRate = start.rate;
    io.prepareScratch (start.bufSize);
    recorder.prepare (start.rate, start.bufSize, start.activeInputs);
    adoptDeviceRate();
    session.setDeviceWorkgroup (deviceManager.getCurrentAudioDevice() != nullptr
                                    ? deviceManager.getCurrentAudioDevice()->getWorkgroup()
                                    : juce::AudioWorkgroup {});
    if (start.refresh)
        refreshNow();
}

// Device thread. Only a flag: the timer ends a take that the device stopped under (on the message thread).
void MainComponent::DeviceCallback::audioDeviceStopped()
{
    ++owner.deviceStartSeq;
    owner.deviceStarting = false;
    owner.deviceStopped = true;
}
} // namespace olympus::gui
